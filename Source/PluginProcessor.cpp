#include "PluginProcessor.h"
#include "PluginEditor.h"

using namespace woller;

MixCommandProcessor::MixCommandProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      Thread ("MIX Command brain"),
      apvts (*this, nullptr, "MixCommand",
             { std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "abRef", 1 }, "Reference A/B", false),
               std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "monoListen", 2 }, "Mono Listen", false) })
{
    pAB = apvts.getRawParameterValue ("abRef");
    pMono = apvts.getRawParameterValue ("monoListen");
    analyzer.prepare (48000.0);
    pushTarget();
    startThread (juce::Thread::Priority::low);
}

MixCommandProcessor::~MixCommandProcessor()
{
    stopThread (2000);
    loaderPool.removeAllJobs (true, 5000);
    ref.store (nullptr);
}

bool MixCommandProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    const auto in = l.getMainInputChannelSet(), out = l.getMainOutputChannelSet();
    return in == out && (out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono());
}

void MixCommandProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    fs = sampleRate;
    analyzer.prepare (sampleRate);
    inCopy.setSize (2, std::max (512, samplesPerBlock));
    refMix.reset (sampleRate, 0.03);
    refGain.reset (sampleRate, 0.2);
    refMix.setCurrentAndTargetValue (0.0f);
    refGain.setCurrentAndTargetValue (1.0f);
}

void MixCommandProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals nd;
    const int numCh = std::min (2, buffer.getNumChannels());
    const int total = buffer.getNumSamples();
    if (numCh == 0 || total == 0) return;

    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            if (auto b = pos->getBpm()) hostBpm = *b;
            hostPlaying = pos->getIsPlaying();
            if (auto ts = pos->getTimeSignature()) { hostNum = ts->numerator; hostDen = ts->denominator; }
            if (auto p = pos->getPpqPosition()) hostPpq = *p;
        }

    float* L = buffer.getWritePointer (0);
    float* R = numCh > 1 ? buffer.getWritePointer (1) : nullptr;
    analyzer.push (L, R ? R : L, nullptr, nullptr, total);   // always analyse the real master

    // Reference A/B: swap the output for the loudness-matched reference
    audioUsingRef = true;
    ReferenceData* rd = ref.load();
    const bool wantRef = pAB->load() > 0.5f && rd != nullptr && rd->audio.getNumSamples() > 0;
    refMix.setTargetValue (wantRef ? 1.0f : 0.0f);
    if (rd != nullptr)
        refGain.setTargetValue (juce::Decibels::decibelsToGain (juce::jlimit (-24.0f, 12.0f, masterLufs.load() - rd->lufs)));
    if (rd != nullptr && (wantRef || refMix.isSmoothing() || refMix.getCurrentValue() > 0.0f))
    {
        const auto& a = rd->audio;
        const int n = a.getNumSamples();
        const double ratio = rd->sampleRate / fs;
        const int rc = a.getNumChannels();
        for (int i = 0; i < total; ++i)
        {
            const int i0 = (int) refPos;
            const float t = (float) (refPos - i0);
            const int i1 = i0 + 1 < n ? i0 + 1 : 0;
            const float l = a.getSample (0, i0) + t * (a.getSample (0, i1) - a.getSample (0, i0));
            const float r = rc > 1 ? a.getSample (1, i0) + t * (a.getSample (1, i1) - a.getSample (1, i0)) : l;
            const float g = refGain.getNextValue(), m = refMix.getNextValue();
            L[i] += m * (l * g - L[i]);
            if (R) R[i] += m * (r * g - R[i]);
            refPos += ratio;
            if (refPos >= n - 1) refPos = rd->loudStart;
        }
    }
    else refMix.skip (total);
    audioUsingRef = false;

    // MONO listen: check the master folded to mono
    if (R && pMono->load() > 0.5f)
        for (int i = 0; i < total; ++i) { const float m = 0.5f * (L[i] + R[i]); L[i] = R[i] = m; }
}

// ---------------------------------------------------------------------------
void MixCommandProcessor::step (double dt)
{
    AnalysisSnapshot s;
    if (analyzer.process (s))
    {
        std::lock_guard<std::mutex> lk (snapMutex);
        masterSnap = s;
        masterLufs = s.lufsPost;
    }
    AnalysisSnapshot cur;
    { std::lock_guard<std::mutex> lk (snapMutex); cur = masterSnap; }
    link.commandHeartbeat (commandId);
    HostInfo h;
    h.bpm = hostBpm.load(); h.playing = hostPlaying.load(); h.num = hostNum.load(); h.den = hostDen.load(); h.ppq = hostPpq.load();
    brain.tick (cur.pre, cur.preSide, cur.lufsPost, h, dt);
}

void MixCommandProcessor::run()
{
    auto last = juce::Time::getMillisecondCounterHiRes();
    while (! threadShouldExit())
    {
        const auto now = juce::Time::getMillisecondCounterHiRes();
        step (std::clamp ((now - last) * 0.001, 0.001, 0.5));
        last = now;
        wait (33);
    }
}

void MixCommandProcessor::brainTickForTest (double dt) { step (dt); }

// ---------------------------------------------------------------------------
// Target + reference
// ---------------------------------------------------------------------------
void MixCommandProcessor::pushTarget()
{
    TargetSpec t;
    t.genre = genreIndex.load();
    t.useReference = useReference.load();
    {
        const juce::ScopedLock sl (refLock);
        if (auto* rd = ref.load())
        {
            t.refReady = true;
            std::copy (rd->curve, rd->curve + kNumBands, t.refCurve);
            t.refName = rd->name;
        }
    }
    brain.setTarget (t);
}

void MixCommandProcessor::setGenre (int g) { genreIndex = juce::jlimit (0, kNumGenres - 1, g); pushTarget(); }
void MixCommandProcessor::setUseReference (bool u) { useReference = u; pushTarget(); }

bool MixCommandProcessor::referenceReady() const { return refState.load() == 2; }

juce::String MixCommandProcessor::getReferenceStatus() const
{
    switch (refState.load())
    {
        case 1: return "Analysing reference...";
        case 2: { const juce::ScopedLock sl (refLock); auto* rd = ref.load(); return rd ? rd->name : juce::String(); }
        case 3: { const juce::ScopedLock sl (refLock); return refError; }
        default: return "No reference loaded";
    }
}

void MixCommandProcessor::installReference (std::unique_ptr<ReferenceData> nd)
{
    std::unique_ptr<ReferenceData> old;
    {
        const juce::ScopedLock sl (refLock);
        ref.store (nd.get());
        old = std::move (refOwner);
        refOwner = std::move (nd);
    }
    // wait until the audio thread is not reading the old one before freeing it
    for (int i = 0; i < 200 && audioUsingRef.load(); ++i) juce::Thread::sleep (1);
    old.reset();
    refPos = refOwner ? refOwner->loudStart : 0;
    refState = refOwner ? 2 : 0;
    pushTarget();
}

void MixCommandProcessor::clearReference()
{
    installReference (nullptr);
}

void MixCommandProcessor::loadReference (const juce::File& file)
{
    refState = 1;
    loaderPool.addJob ([this, file]
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
        if (! reader)
        {
            const juce::ScopedLock sl (refLock);
            refError = "Couldn't read " + file.getFileName();
            refState = 3;
            return;
        }
        auto nd = std::make_unique<ReferenceData>();
        const auto len = (int) std::min<juce::int64> (reader->lengthInSamples, (juce::int64) (reader->sampleRate * 60 * 12));
        nd->audio.setSize ((int) std::min (2u, reader->numChannels), len);
        reader->read (&nd->audio, 0, len, 0, true, nd->audio.getNumChannels() > 1);
        nd->sampleRate = reader->sampleRate;
        nd->name = file.getFileNameWithoutExtension();
        nd->path = file.getFullPathName();

        // loudest 30 s (1 s blocks)
        const int block = (int) nd->sampleRate;
        const int nb = std::max (1, len / block);
        std::vector<double> ms ((size_t) nb, 0.0);
        for (int b = 0; b < nb; ++b)
            for (int c = 0; c < nd->audio.getNumChannels(); ++c)
            {
                const float r = nd->audio.getRMSLevel (c, b * block, std::min (block, len - b * block));
                ms[(size_t) b] += r * r;
            }
        const int win = std::min (30, nb);
        double best = -1; int bestStart = 0;
        for (int s = 0; s + win <= nb; ++s)
        {
            double sum = 0;
            for (int k = 0; k < win; ++k) sum += ms[(size_t) (s + k)];
            if (sum > best) { best = sum; bestStart = s; }
        }
        nd->loudStart = bestStart * block;
        nd->loudLength = std::min (win * block, len - nd->loudStart);
        offlineSpectrum (nd->audio, nd->loudStart, nd->loudLength, nd->sampleRate, nd->curve);
        nd->lufs = offlineLoudness (nd->audio, nd->loudStart, nd->loudLength, nd->sampleRate);
        installReference (std::move (nd));
    });
}

// ---------------------------------------------------------------------------
void MixCommandProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = apvts.copyState();
    state.setProperty ("genre", genreIndex.load(), nullptr);
    state.setProperty ("useRef", useReference.load(), nullptr);
    state.setProperty ("view", viewMode, nullptr);
    state.setProperty ("bars", captureBars, nullptr);
    state.setProperty ("keepLoud", keepLoudness, nullptr);
    {
        const juce::ScopedLock sl (refLock);
        state.setProperty ("refPath", refOwner ? refOwner->path : juce::String(), nullptr);
    }
    if (auto xml = state.createXml()) copyXmlToBinary (*xml, dest);
}

void MixCommandProcessor::setStateInformation (const void* data, int size)
{
    auto xml = getXmlFromBinary (data, size);
    if (! xml || ! xml->hasTagName (apvts.state.getType())) return;
    auto state = juce::ValueTree::fromXml (*xml);
    apvts.replaceState (state);
    genreIndex = juce::jlimit (0, kNumGenres - 1, (int) state.getProperty ("genre", 1));
    useReference = (bool) state.getProperty ("useRef", false);
    viewMode = juce::jlimit (0, 2, (int) state.getProperty ("view", 1));
    captureBars = juce::jlimit (1, 64, (int) state.getProperty ("bars", 8));
    keepLoudness = (bool) state.getProperty ("keepLoud", true);
    brain.setKeepLoudness (keepLoudness);
    const juce::File f (state.getProperty ("refPath").toString());
    if (f.existsAsFile()) loadReference (f);
    pushTarget();
}

juce::AudioProcessorEditor* MixCommandProcessor::createEditor() { return new MixCommandEditor (*this); }

#if ! WOLLER_TEST
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MixCommandProcessor(); }
#endif
