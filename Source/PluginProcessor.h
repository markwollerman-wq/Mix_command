#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "../Common/WollerLink.h"
#include "../Common/WollerAnalyzer.h"
#include "MixBrain.h"

struct ReferenceData
{
    juce::AudioBuffer<float> audio;
    double sampleRate = 44100.0;
    float lufs = -100.0f;
    float curve[woller::kNumBands] {};
    juce::String name, path;
    int loudStart = 0, loudLength = 0;
};

class MixCommandProcessor : public juce::AudioProcessor, private juce::Thread
{
public:
    static constexpr int kBuild = 150;

    MixCommandProcessor();
    ~MixCommandProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "MIX Command"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // ---- editor / tests ----
    juce::AudioProcessorValueTreeState apvts;
    woller::MixBrain& getBrain() { return brain; }
    woller::Link& getLink() { return link; }

    void setGenre (int g);
    void setUseReference (bool);
    int  getGenre() const { return genreIndex.load(); }
    bool getUseReference() const { return useReference.load(); }
    void loadReference (const juce::File&);
    void clearReference();
    juce::String getReferenceStatus() const;
    bool referenceReady() const;

    int viewMode = 1;          // 0 pre, 1 post, 2 both
    int captureBars = 8;
    bool keepLoudness = true;

    void brainTickForTest (double dt);   // run one brain step synchronously

private:
    void run() override;
    void pushTarget();
    void step (double dt);

    woller::Link link;
    uint64_t commandId = woller::Link::randomId();
    woller::MixBrain brain { link };
    woller::BusAnalyzer analyzer { false };
    woller::AnalysisSnapshot masterSnap;
    std::mutex snapMutex;
    std::atomic<float> masterLufs { -100.0f };

    std::atomic<double> hostBpm { 120.0 };
    std::atomic<bool> hostPlaying { false };
    std::atomic<int> hostNum { 4 }, hostDen { 4 };
    std::atomic<double> hostPpq { 0 };

    std::atomic<int> genreIndex { 1 };
    std::atomic<bool> useReference { false };

    // reference track
    std::atomic<ReferenceData*> ref { nullptr };
    std::unique_ptr<ReferenceData> refOwner;
    std::atomic<bool> audioUsingRef { false };
    std::atomic<int> refState { 0 };       // 0 none, 1 loading, 2 ready, 3 error
    juce::String refError;
    mutable juce::CriticalSection refLock;
    juce::ThreadPool loaderPool { 1 };
    double refPos = 0.0;
    juce::SmoothedValue<float> refMix, refGain;
    double fs = 48000.0;
    juce::AudioBuffer<float> inCopy;

    std::atomic<float>* pAB = nullptr;
    std::atomic<float>* pMono = nullptr;
    void installReference (std::unique_ptr<ReferenceData>);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MixCommandProcessor)
};
