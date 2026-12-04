#include "MixBrain.h"
#include <array>
#include <numeric>
#include <set>
#include <tuple>

namespace woller
{
static const float* fc() { return bandCentres(); }

juce::String MixBrain::fmtHz (float f)
{
    if (f >= 9950.0f) return juce::String (juce::roundToInt (f / 1000.0f)) + " kHz";
    if (f >= 999.5f)  return juce::String (f / 1000.0f, 1) + " kHz";
    return juce::String (juce::roundToInt (f)) + " Hz";
}

static juce::String fmtDb (float d, bool sign = false)
{
    return (sign && d > 0 ? "+" : "") + juce::String (d, 1) + " dB";
}

juce::String MixBrain::targetName (const TargetSpec& t)
{
    if (t.useReference && t.refReady) return "Ref: " + t.refName.substring (0, 26);
    return genre (t.genre).name;
}

static void targetShape (const TargetSpec& t, float* out)
{
    float raw[kNumBands];
    if (t.useReference && t.refReady) std::copy (t.refCurve, t.refCurve + kNumBands, raw);
    else targetCurve (genre (t.genre), raw);
    normaliseCurve (raw, out);
}

static bool isKickRole (int r)  { return r == RoleKick || r == RoleKickTail; }
static bool isBassRole (int r)  { return roleInfo (r).family == FamLowEnd && r != RoleKick && r != RoleKickTop && r != RoleKickTail; }

// K-weighting (loudness) response at a frequency, dB
static float kWeightDb (float f)
{
    KWeighting k; k.prepare (48000.0);
    return (float) (20.0 * std::log10 (std::max (1e-9, k.shelf.magnitudeAt (f, 48000.0) * k.hp.magnitudeAt (f, 48000.0))));
}
static const float* kWeights()
{
    static float w[kNumBands]; static bool init = false;
    if (! init) { for (int b = 0; b < kNumBands; ++b) w[b] = dbToPow (kWeightDb (bandCentres()[b])); init = true; }
    return w;
}

static float qForOctaves (float oct)
{
    const float r = std::pow (2.0f, oct);
    return std::clamp (std::sqrt (r) / (r - 1.0f), 0.6f, 4.0f);
}

// How much two buses play at the same time in one zone, from their 1/16-step fingerprints (dB).
// 1 = always together (sustained), ~0.2 = taking turns. No data -> 1 (assume together).
static float timeOverlap (const float (&a)[kZones][kSteps], const float (&b)[kZones][kSteps], int z0, int z1)
{
    float pa[kSteps] {}, pb[kSteps] {};
    float ma = 0, mb = 0;
    for (int s = 0; s < kSteps; ++s)
    {
        for (int z = z0; z <= z1; ++z) { pa[s] += dbToPow (a[z][s]); pb[s] += dbToPow (b[z][s]); }
        ma = std::max (ma, pa[s]); mb = std::max (mb, pb[s]);
    }
    if (ma < 1e-9f || mb < 1e-9f) return 1.0f;
    float sa = 0, sb = 0, smin = 0;
    for (int s = 0; s < kSteps; ++s)
    {
        pa[s] /= ma; pb[s] /= mb;
        sa += pa[s]; sb += pb[s]; smin += std::min (pa[s], pb[s]);
    }
    return std::clamp (smin / std::max (1e-6f, std::min (sa, sb)), 0.0f, 1.0f);
}
static float ovFactor (float ov) { return std::clamp ((ov - 0.2f) / 0.5f, 0.0f, 1.0f); }

// mono loss of a zone (dB): how much quieter it gets folded to mono. 0 = mono-safe, -3 = uncorrelated, lower = phase trouble
static float monoLoss (const float* midDb, const float* sideDb, int z, float* levelOut = nullptr)
{
    double M = 0, S = 0;
    for (int b = 1; b <= 29; ++b) if (zoneOfBand (b) == z) { M += dbToPow (midDb[b]); S += dbToPow (sideDb[b]); }
    if (levelOut) *levelOut = powToDb (M + S);
    if (M + S < 1e-12) return 0.0f;
    return powToDb (M / (M + S));
}

// ---------------------------------------------------------------------------
// Live
// ---------------------------------------------------------------------------
void MixBrain::tick (const float* masterMid, const float* masterSide, float masterLufs, const HostInfo& host, double dt)
{
    std::lock_guard<std::mutex> lk (mtx);
    const uint64_t now = nowMs();
    const double a = 1.0 - std::exp (-dt / 1.2);

    std::vector<ModuleView> mods;
    if (link.isOpen())
    {
        for (int i = 0; i < kMaxSlots; ++i)
        {
            uint64_t owner = 0;
            if (! link.slotAlive (i, owner)) continue;
            Report r;
            if (! readReport (link.get()->slots[i], r) || r.scoutId != owner) continue;
            auto& L = live[owner];
            if (! L.init)
            {
                L.init = true;
                L.colourIndex = nextColour++;
                for (int b = 0; b < kNumBands; ++b) { L.pre[b] = dbToPow (r.preBands[b]); L.post[b] = dbToPow (r.postBands[b]); }
                L.lastCounter = r.audioCounter;
                L.lastAudioMs = 0;
            }
            if (r.audioCounter != L.lastCounter) { L.lastCounter = r.audioCounter; L.lastAudioMs = now; }
            L.lastSeenMs = now;
            for (int b = 0; b < kNumBands; ++b)
            {
                L.pre[b]  += a * (dbToPow (r.preBands[b])  - L.pre[b]);
                L.post[b] += a * (dbToPow (r.postBands[b]) - L.post[b]);
            }
            ModuleView mv;
            mv.slot = i; mv.id = owner; mv.r = r;
            mv.audio = L.lastAudioMs != 0 && now - L.lastAudioMs < 1000;
            mv.silent = ! mv.audio || r.lufsPost < -70.0f;
            mv.basic = r.size < sizeof (Report);
            mv.newer = r.size > sizeof (Report) || r.version > kProtocolVersion;
            for (int b = 0; b < kNumBands; ++b) { mv.pre[b] = powToDb (L.pre[b]); mv.post[b] = powToDb (L.post[b]); }
            mv.colourIndex = L.colourIndex;
            auto u = undoMsgs.find (owner);
            mv.undoDepth = u == undoMsgs.end() ? 0 : (int) u->second.size();
            mods.push_back (mv);
        }
    }
    for (auto it = live.begin(); it != live.end();)
        it = (now - it->second.lastSeenMs > 5000) ? live.erase (it) : std::next (it);
    std::sort (mods.begin(), mods.end(), [] (auto& x, auto& y) { return x.colourIndex < y.colourIndex; });

    for (int b = 0; b < kNumBands; ++b)
    {
        masterSm[b] += a * (dbToPow (masterMid[b]) - masterSm[b]);
        masterSideSm[b] += a * (dbToPow (masterSide[b]) - masterSideSm[b]);
    }

    ui.modules = std::move (mods);
    for (int b = 0; b < kNumBands; ++b) ui.master[b] = powToDb (masterSm[b]);
    ui.masterLufs = masterLufs;
    ui.bpm = (float) host.bpm;
    ui.hostBeat = host.ppq;
    ui.hostPlaying = host.playing;
    ui.beatsPerBar = (float) host.num * 4.0f / (float) std::max (1, host.den);
    ui.targetName = targetName (target);
    computeLive (ui);

    // ---- learning, bar by bar from Ableton's song position ----
    if (ui.learning)
    {
        if (host.playing)
        {
            notPlayingFor = 0;
            const int bar = (int) std::floor (host.ppq / std::max (0.25f, ui.beatsPerBar));
            if (ui.learnMaxBars > 0 && ! bars.empty() && bar >= bars.begin()->first + ui.learnMaxBars)
            {
                finishLearn();
                return;
            }
            auto& bd = bars[bar];
            for (auto& m : ui.modules)
            {
                if (m.silent) continue;
                auto& info = modInfo[m.id];
                info.role = m.r.roleId; info.name = juce::String (juce::CharPointer_UTF8 (m.r.name), 32); info.colourIndex = m.colourIndex;
                auto& bm = bd.mods[m.id];
                bm.v2 = ! m.basic;
                for (int b = 0; b < kNumBands; ++b)
                {
                    bm.mid[b] += dbToPow (m.r.preBands[b]);
                    bm.post[b] += dbToPow (m.r.postBands[b]);
                    bm.side[b] += bm.v2 ? dbToPow (m.r.preSide[b]) : 0.0;
                    bm.L[b] += dbToPow (bm.v2 ? m.r.preL[b] : m.r.preBands[b]);
                    bm.R[b] += dbToPow (bm.v2 ? m.r.preR[b] : m.r.preBands[b]);
                }
                for (int z = 0; z < kZones; ++z)
                    for (int s = 0; s < kSteps; ++s) bm.step[z][s] += bm.v2 ? dbToPow (m.r.zoneStep[z][s]) : 1.0;
                bm.lufsPre += dbToPow (m.r.lufsPre); bm.lufsPost += dbToPow (m.r.lufsPost); bm.wsub += m.r.widthSub;
                ++bm.n;
            }
            for (int b = 0; b < kNumBands; ++b) { bd.mMid[b] += dbToPow (masterMid[b]); bd.mSide[b] += dbToPow (masterSide[b]); }
            bd.mLufs += dbToPow (masterLufs);
            ++bd.n;
            ui.learnBars = (int) bars.size();
        }
        else
        {
            notPlayingFor += dt;
            if (notPlayingFor > 1.5 && bars.size() >= 2) finishLearn();
        }
    }
}

void MixBrain::computeLive (UiState& u) const
{
    const auto& gp = genre (target.genre);
    std::vector<int> act;
    for (int i = 0; i < (int) u.modules.size(); ++i) if (! u.modules[(size_t) i].silent) act.push_back (i);

    std::fill (std::begin (u.bandClash), std::end (u.bandClash), 0.0f);
    std::fill (std::begin (u.clashA), std::end (u.clashA), -1);
    std::fill (std::begin (u.clashB), std::end (u.clashB), -1);

    double T[kNumBands] {}; float maxT = -200;
    for (int b = 1; b <= 29; ++b)
    {
        for (int i : act) T[b] += dbToPow (u.modules[(size_t) i].post[b]);
        maxT = std::max (maxT, powToDb (T[b]));
    }
    double clashSum = 0; int sigBands = 0;
    for (int b = 1; b <= 29; ++b)
    {
        const float tdb = powToDb (T[b]);
        if (act.size() < 2 || tdb < maxT - 35.0f || tdb < -80.0f) continue;
        ++sigBands;
        const int z = zoneOfBand (b);
        const float sep = gp.sep[z];
        for (size_t x = 0; x < act.size(); ++x)
            for (size_t y = x + 1; y < act.size(); ++y)
            {
                const auto& A = u.modules[(size_t) act[x]];
                const auto& B = u.modules[(size_t) act[y]];
                const float wm = A.post[b], wn = B.post[b];
                if (wm < tdb - 9.0f || wn < tdb - 9.0f) continue;
                float sev = std::clamp ((sep - std::abs (wm - wn)) / sep, 0.0f, 1.0f);
                if (! A.basic && ! B.basic)
                {
                    sev *= ovFactor (timeOverlap (A.r.zoneStep, B.r.zoneStep, z, z));
                    const bool kb = (isKickRole (A.r.roleId) && isBassRole (B.r.roleId) && B.r.duckOn)
                                 || (isKickRole (B.r.roleId) && isBassRole (A.r.roleId) && A.r.duckOn);
                    if (kb && z <= 1) sev *= 0.3f;
                }
                if (sev > u.bandClash[b]) { u.bandClash[b] = sev; u.clashA[b] = act[x]; u.clashB[b] = act[y]; }
            }
        clashSum += u.bandClash[b];
    }

    float tgt[kNumBands], mnorm[kNumBands], side[kNumBands];
    targetShape (target, tgt);
    normaliseCurve (u.master, mnorm);
    for (int b = 0; b < kNumBands; ++b) side[b] = powToDb (masterSideSm[b]);
    double mmean = 0; for (int b = 3; b <= 27; ++b) mmean += u.master[b]; mmean /= 25.0;
    for (int b = 0; b < kNumBands; ++b) u.target[b] = tgt[b] + (float) mmean;
    u.hasSignal = u.masterLufs > -60.0f;

    double devAbs = 0;
    for (int z = 0; z < kNumZones; ++z) { u.zoneDev[z] = 0; u.zoneClash[z] = 0; u.zoneMono[z] = 0; }
    int zn[kNumZones] {};
    for (int b = 1; b <= 29; ++b)
    {
        const int z = zoneOfBand (b);
        const float d = u.hasSignal ? mnorm[b] - tgt[b] : 0.0f;
        u.zoneDev[z] += d; ++zn[z];
        u.zoneClash[z] = std::max (u.zoneClash[z], u.bandClash[b]);
        if (b >= 2 && b <= 28) devAbs += std::abs (d);
    }
    float zl[kNumZones], maxZl = -200;
    for (int z = 0; z < kNumZones; ++z) { u.zoneMono[z] = monoLoss (u.master, side, z, &zl[z]); maxZl = std::max (maxZl, zl[z]); }
    double monoPen = 0; int monoN = 0;
    for (int z = 0; z < kNumZones; ++z)
    {
        if (zl[z] < maxZl - 30.0f) u.zoneMono[z] = 0;
        if (z >= 1 && zl[z] >= maxZl - 30.0f) { monoPen += std::clamp ((-u.zoneMono[z] - 1.0f) / 5.0f, 0.0f, 1.0f); ++monoN; }
        u.zoneDev[z] /= std::max (1, zn[z]);
        const float c = u.zoneClash[z], d = std::abs (u.zoneDev[z]), m = u.zoneMono[z];
        u.zoneStatus[z] = ! u.hasSignal ? -1 : (c >= 0.5f || d >= 4.5f || m < -6.0f) ? 2 : (c >= 0.2f || d >= 2.5f || m < -3.5f) ? 1 : 0;
    }

    u.scoreMask = sigBands ? (float) (100.0 * (1.0 - clashSum / sigBands)) : 100.0f;
    u.scoreTone = u.hasSignal ? (float) (100.0 * std::clamp (1.0 - (devAbs / 27.0) / 8.0, 0.0, 1.0)) : 100.0f;
    u.scoreMono = (u.hasSignal && monoN) ? (float) (100.0 * (1.0 - monoPen / monoN)) : 100.0f;

    int anchor = -1;
    for (int i : act) if (u.modules[(size_t) i].r.roleId == RoleKick) { anchor = i; break; }
    if (anchor < 0) for (int i : act) if (u.modules[(size_t) i].r.roleId == RoleDrumBus) { anchor = i; break; }
    if (anchor < 0) for (int i : act) if (anchor < 0 || u.modules[(size_t) i].r.lufsPost > u.modules[(size_t) anchor].r.lufsPost) anchor = i;
    double lv = 0; int ln = 0;
    if (anchor >= 0)
    {
        const auto& A = u.modules[(size_t) anchor].r;
        for (int i : act)
        {
            if (i == anchor) continue;
            const auto& M = u.modules[(size_t) i].r;
            const float d = (M.lufsPost - A.lufsPost) - (roleLevel (gp, M.roleId) - roleLevel (gp, A.roleId));
            lv += std::clamp (std::abs (d) / 8.0f, 0.0f, 1.0f); ++ln;
        }
    }
    u.scoreLevel = ln ? (float) (100.0 * (1.0 - lv / ln)) : 100.0f;
    u.score = 0.40f * u.scoreMask + 0.25f * u.scoreTone + 0.20f * u.scoreMono + 0.15f * u.scoreLevel;
}

// ---------------------------------------------------------------------------
// Learning + sections
// ---------------------------------------------------------------------------
void MixBrain::startLearn (int maxBars)
{
    std::lock_guard<std::mutex> lk (mtx);
    bars.clear();
    modInfo.clear();
    notPlayingFor = 0;
    ui.learning = true;
    ui.learnBars = 0;
    ui.learnMaxBars = std::max (0, maxBars);
    ui.quickCapture = maxBars > 0;
}

void MixBrain::stopLearn()
{
    std::lock_guard<std::mutex> lk (mtx);
    if (! ui.learning) return;
    if (bars.empty()) { ui.learning = false; return; }
    finishLearn();
}

void MixBrain::finishLearn()
{
    ui.learning = false;
    // drop bars that only got a tick or two (transport jumps)
    for (auto it = bars.begin(); it != bars.end();)
        it = it->second.n < 3 ? bars.erase (it) : std::next (it);
    if (bars.empty()) return;
    ui.hasLearn = true;
    ui.firstBar = bars.begin()->first;
    if (ui.quickCapture)
    {
        ui.sections.clear();
        SectionInfo s; s.start = bars.begin()->first; s.end = bars.rbegin()->first + 1; s.label = "Capture";
        ui.sections.push_back (s);
    }
    else
    {
        autoSections();
        labelSections();
    }
    ui.learnInfo = (ui.quickCapture ? "Captured " : "Learned ") + juce::String ((int) bars.size()) + " bars - "
                 + juce::String ((int) modInfo.size()) + " buses - " + juce::String ((int) ui.sections.size()) + " sections";
    regenerate();
}

// Activity level of a bus in a bar from its spectrum (reacts in ~0.5 s, unlike 3 s loudness)
static float barLevel (const MixBrain::BarMod& m)
{
    if (m.n == 0) return -200.0f;
    double s = 0; for (int b = 0; b < kNumBands; ++b) s += m.mid[b];
    return powToDb (s / m.n);
}
static constexpr float kActiveDb = -50.0f;

namespace
{
struct BarFeat { std::set<uint64_t> act; float en = -100, lo = -100; bool kick = false; std::set<int> roles; };
}

static BarFeat featuresOf (const MixBrain::BarData& bd, const std::map<uint64_t, MixBrain::ModInfo>& info)
{
    BarFeat f;
    float loud = -200;
    std::map<uint64_t, float> lvl;
    for (auto& [id, m] : bd.mods)
    {
        if (m.n == 0) continue;
        const float l = barLevel (m);
        lvl[id] = l; loud = std::max (loud, l);
    }
    for (auto& [id, l] : lvl)
        if (l > kActiveDb && l > loud - 30.0f)
        {
            f.act.insert (id);
            auto it = info.find (id);
            if (it != info.end()) { f.roles.insert (it->second.role); f.kick |= isKickRole (it->second.role); }
        }
    if (bd.n > 0)
    {
        double e = 0; for (int b = 0; b < kNumBands; ++b) e += bd.mMid[b] / bd.n;
        f.en = powToDb (e);
        double lo = 0; for (int b = 0; b <= 11; ++b) lo += bd.mMid[b] / bd.n;
        f.lo = powToDb (lo);
    }
    return f;
}

void MixBrain::autoSections()
{
    std::vector<int> keys; std::vector<BarFeat> F;
    for (auto& [bar, bd] : bars) { keys.push_back (bar); F.push_back (featuresOf (bd, modInfo)); }
    const int n = (int) keys.size();
    auto changed = [&] (int a, int b)
    {
        std::set<uint64_t> uni = F[(size_t) a].act; uni.insert (F[(size_t) b].act.begin(), F[(size_t) b].act.end());
        int inter = 0; for (auto id : F[(size_t) a].act) inter += (int) F[(size_t) b].act.count (id);
        const float jac = uni.empty() ? 1.0f : (float) inter / (float) uni.size();
        return jac < 0.75f || std::abs (F[(size_t) a].en - F[(size_t) b].en) > 4.0f || std::abs (F[(size_t) a].lo - F[(size_t) b].lo) > 8.0f;
    };
    std::vector<int> starts { 0 };
    for (int i = 1; i < n; ++i)
    {
        if (keys[(size_t) i] != keys[(size_t) i - 1] + 1) { starts.push_back (i); continue; }   // gap in the song
        if (changed (i, i - 1) && (i + 1 >= n || changed (i + 1, i - 1)))
        {
            // EDM phrases sit on 4-bar lines (and the analysis lags a little): snap if within one bar
            int at = i;
            const int rel = keys[(size_t) i] - keys[0], r4 = rel % 4;
            if (r4 == 1 && at - 1 > starts.back()) at = i - 1;
            else if (r4 == 3 && at + 1 < n) at = i + 1;
            if (at > starts.back()) starts.push_back (at);
        }
    }
    // merge sections shorter than 4 bars into the more similar neighbour
    for (bool merged = true; merged && starts.size() > 1;)
    {
        merged = false;
        for (size_t s = 0; s < starts.size(); ++s)
        {
            const int a = starts[s], b = s + 1 < starts.size() ? starts[s + 1] : n;
            if (b - a >= 4) continue;
            auto meanEn = [&] (int x, int y) { float e = 0; for (int i = x; i < y; ++i) e += F[(size_t) i].en; return e / std::max (1, y - x); };
            const float me = meanEn (a, b);
            float dPrev = 1e9f, dNext = 1e9f;
            if (s > 0) dPrev = std::abs (me - meanEn (starts[s - 1], a));
            if (s + 1 < starts.size()) dNext = std::abs (me - meanEn (b, s + 2 < starts.size() ? starts[s + 2] : n));
            if (dPrev <= dNext && s > 0) starts.erase (starts.begin() + (long) s);
            else if (s + 1 < starts.size()) starts.erase (starts.begin() + (long) s + 1);
            else continue;
            merged = true; break;
        }
    }
    ui.sections.clear();
    for (size_t s = 0; s < starts.size(); ++s)
    {
        SectionInfo si;
        si.start = keys[(size_t) starts[s]];
        si.end = (s + 1 < starts.size() ? keys[(size_t) starts[s + 1] - 1] : keys.back()) + 1;
        ui.sections.push_back (si);
    }
}

void MixBrain::labelSections()
{
    const int N = (int) ui.sections.size();
    std::vector<float> en ((size_t) N, -100.0f); std::vector<bool> kick ((size_t) N, false), riser ((size_t) N, false);
    float maxE = -200;
    for (int s = 0; s < N; ++s)
    {
        double e = 0; int cnt = 0, kc = 0, rc = 0;
        for (int b = ui.sections[(size_t) s].start; b < ui.sections[(size_t) s].end; ++b)
        {
            auto it = bars.find (b);
            if (it == bars.end()) continue;
            auto f = featuresOf (it->second, modInfo);
            e += dbToPow (f.en); ++cnt; kc += f.kick;
            rc += (int) (f.roles.count ((int) RoleRiser) + f.roles.count ((int) RoleImpact));
        }
        en[(size_t) s] = powToDb (e / std::max (1, cnt));
        kick[(size_t) s] = kc * 2 > cnt;
        riser[(size_t) s] = rc * 2 > cnt;
        maxE = std::max (maxE, en[(size_t) s]);
    }
    std::map<juce::String, int> counts;
    std::vector<juce::String> base ((size_t) N);
    bool seenDrop = false;
    for (int s = 0; s < N; ++s)
    {
        const bool drop = kick[(size_t) s] && en[(size_t) s] >= maxE - 3.0f;
        const bool nextDrop = s + 1 < N && kick[(size_t) s + 1] && en[(size_t) s + 1] >= maxE - 3.0f;
        juce::String l;
        if (drop) l = "Drop";
        else if (s == 0) l = "Intro";
        else if (s == N - 1) l = "Outro";
        else if (! kick[(size_t) s] && seenDrop && (ui.sections[(size_t) s].end - ui.sections[(size_t) s].start >= 6 || ! nextDrop)) l = "Breakdown";
        else if (nextDrop && (riser[(size_t) s] || ! kick[(size_t) s] || en[(size_t) s + 1] > en[(size_t) s] + 2.0f)) l = "Build";
        else if (kick[(size_t) s]) l = "Groove";
        else l = "Break";
        seenDrop |= drop;
        base[(size_t) s] = l;
        counts[l]++;
    }
    std::map<juce::String, int> idx;
    for (int s = 0; s < N; ++s)
    {
        auto& sec = ui.sections[(size_t) s];
        if (sec.userLabel) continue;
        const auto& l = base[(size_t) s];
        sec.label = counts[l] > 1 && (l == "Drop" || l == "Breakdown" || l == "Build" || l == "Groove" || l == "Break")
                        ? l + " " + juce::String (++idx[l]) : l;
    }
}

void MixBrain::renameSection (int i, const juce::String& name)
{
    std::lock_guard<std::mutex> lk (mtx);
    if (i < 0 || i >= (int) ui.sections.size() || name.trim().isEmpty()) return;
    ui.sections[(size_t) i].label = name.trim().substring (0, 24);
    ui.sections[(size_t) i].userLabel = true;
}

void MixBrain::splitSection (int i, int atBar)
{
    std::lock_guard<std::mutex> lk (mtx);
    if (i < 0 || i >= (int) ui.sections.size()) return;
    auto s = ui.sections[(size_t) i];
    if (atBar <= s.start || atBar >= s.end) return;
    SectionInfo t = s; t.start = atBar; t.label = s.label + " b"; t.userLabel = true;
    ui.sections[(size_t) i].end = atBar;
    ui.sections.insert (ui.sections.begin() + i + 1, t);
    regenerate();
}

void MixBrain::mergeWithNext (int i)
{
    std::lock_guard<std::mutex> lk (mtx);
    if (i < 0 || i + 1 >= (int) ui.sections.size()) return;
    ui.sections[(size_t) i].end = ui.sections[(size_t) i + 1].end;
    ui.sections[(size_t) i].locked = ui.sections[(size_t) i].locked && ui.sections[(size_t) i + 1].locked;
    ui.sections.erase (ui.sections.begin() + i + 1);
    regenerate();
}

void MixBrain::moveBoundary (int i, int newStart)
{
    std::lock_guard<std::mutex> lk (mtx);
    if (i <= 0 || i >= (int) ui.sections.size()) return;
    newStart = std::clamp (newStart, ui.sections[(size_t) i - 1].start + 1, ui.sections[(size_t) i].end - 1);
    ui.sections[(size_t) i].start = newStart;
    ui.sections[(size_t) i - 1].end = newStart;
    regenerate();
}

void MixBrain::toggleLock (int i)
{
    std::lock_guard<std::mutex> lk (mtx);
    if (i < 0 || i >= (int) ui.sections.size()) return;
    ui.sections[(size_t) i].locked = ! ui.sections[(size_t) i].locked;
    regenerate();
}

void MixBrain::setKeepLoudness (bool on)
{
    std::lock_guard<std::mutex> lk (mtx);
    ui.keepLoudness = on;
    regenerate();
}

void MixBrain::setTarget (const TargetSpec& t)
{
    std::lock_guard<std::mutex> lk (mtx);
    target = t;
    ui.targetName = targetName (target);
    regenerate();
}

TargetSpec MixBrain::getTarget() const
{
    std::lock_guard<std::mutex> lk (mtx);
    return target;
}

// ---------------------------------------------------------------------------
// Analysis of one section
// ---------------------------------------------------------------------------
namespace
{
struct SecMod
{
    uint64_t id = 0; int role = RoleCustom; juce::String name; bool v2 = false;
    float mid[kNumBands] {}, side[kNumBands] {}, L[kNumBands] {}, R[kNumBands] {};
    float lufsPre = -100, wsub = 0;
    float step[kZones][kSteps] {};
};
struct SecData { std::vector<SecMod> mods; float mMid[kNumBands] {}, mSide[kNumBands] {}; float weight = 0; juce::String label; };

struct Clash { uint64_t loser, winner; float f, cut, q, sev, flo, fhi, refDb; int zone; bool monoOnly; };
struct ToneF { uint64_t id; int zone; float f, gain, q, dev; };
struct Tandem { uint64_t kick, bass; float ov; bool together; uint8_t steps[kSteps]; float depth, rel; };
struct SecFind
{
    std::vector<Clash> clashes;
    std::vector<ToneF> tones;
    std::map<uint64_t, float> levelDev; uint64_t anchor = 0;
    std::map<uint64_t, std::pair<float, float>> width;   // target width, worst loss
    std::map<uint64_t, std::pair<float, int>> flip;      // worst loss, zone (out of phase)
    std::map<uint64_t, int> widthZone;
    std::map<uint64_t, float> monoBelow;                 // wsub
    std::map<uint64_t, std::pair<float, float>> cleanup; // Hz, how much over
    std::vector<Tandem> tandems;
};

float levelOf (const float* bandsDb)
{
    double s = 0;
    for (int b = 0; b < kNumBands; ++b) s += dbToPow (bandsDb[b]);
    return powToDb (s);
}

SecFind analyseSection (const SecData& sd, const GenreProfile& gp, const float* tgt, double bpm)
{
    SecFind out;
    const int M = (int) sd.mods.size();
    if (M == 0) return out;
    const auto& mods = sd.mods;
    std::vector<std::vector<float>> W ((size_t) M), WL ((size_t) M), WR ((size_t) M);
    std::vector<float> lmax ((size_t) M, -200.0f);
    for (int m = 0; m < M; ++m)
    {
        W[(size_t) m].assign (mods[(size_t) m].mid, mods[(size_t) m].mid + kNumBands);
        WL[(size_t) m].assign (mods[(size_t) m].L, mods[(size_t) m].L + kNumBands);
        WR[(size_t) m].assign (mods[(size_t) m].R, mods[(size_t) m].R + kNumBands);
        for (int b = 1; b <= 29; ++b) lmax[(size_t) m] = std::max (lmax[(size_t) m], mods[(size_t) m].mid[b]);
    }
    auto applyBand = [&] (int m, const EqBand& eb)
    {
        for (int b = 0; b < kNumBands; ++b)
        {
            const float r = bandResponseDb (eb, fc()[b]);
            W[(size_t) m][(size_t) b] += r; WL[(size_t) m][(size_t) b] += r; WR[(size_t) m][(size_t) b] += r;
        }
    };
    auto addAll = [&] (int m, float db) { for (int b = 0; b < kNumBands; ++b) { W[(size_t) m][(size_t) b] += db; WL[(size_t) m][(size_t) b] += db; WR[(size_t) m][(size_t) b] += db; } };

    // A. clean-up low cuts
    for (int m = 0; m < M; ++m)
    {
        const float H = roleInfo (mods[(size_t) m].role).lowCutHz;
        if (H <= 0) continue;
        float lowE = -200;
        for (int b = 0; b < kNumBands && fc()[b] < H * 0.8f; ++b) lowE = std::max (lowE, mods[(size_t) m].mid[b]);
        if (lowE <= lmax[(size_t) m] - 30.0f) continue;
        out.cleanup[mods[(size_t) m].id] = { H, lowE - (lmax[(size_t) m] - 30.0f) };
        EqBand eb; eb.type = EqLowCut; eb.on = 1; eb.freqHz = H;
        applyBand (m, eb);
    }

    // A2. layered bass: with a Sub Bass / 808 present, the other basses leave the lowest octave to it
    bool hasSub = false;
    for (auto& md : mods) hasSub |= md.role == RoleSubBass || md.role == Role808;
    if (hasSub)
        for (int m = 0; m < M; ++m)
        {
            const int r = mods[(size_t) m].role;
            if (! (r == RoleMidBass || r == RoleReese || r == RoleGrowl || r == RoleRiddimBass || r == RoleRollingBass)) continue;
            if (out.cleanup.count (mods[(size_t) m].id)) continue;
            float lowE = -200;
            for (int b = 0; b <= 4; ++b) lowE = std::max (lowE, W[(size_t) m][(size_t) b]);
            if (lowE <= lmax[(size_t) m] - 30.0f) continue;
            out.cleanup[mods[(size_t) m].id] = { 70.0f, lowE - (lmax[(size_t) m] - 30.0f) };
            EqBand eb; eb.type = EqLowCut; eb.on = 1; eb.freqHz = 70.0f;
            applyBand (m, eb);
        }

    // B. mono: wide low end, and buses that fall apart in mono
    for (int m = 0; m < M; ++m)
    {
        const auto& md = mods[(size_t) m];
        float lowMax = -200;
        for (int b = 0; b <= 8; ++b) lowMax = std::max (lowMax, W[(size_t) m][(size_t) b]);
        if (lowMax >= lmax[(size_t) m] - 20.0f && md.wsub > 0.12f) out.monoBelow[md.id] = md.wsub;
        if (! md.v2) continue;
        float worst = 0; int wz = -1; double Mw = 0, Sw = 0;
        for (int z = 2; z < kZones; ++z)
        {
            float lvl = -200;
            const float loss = monoLoss (md.mid, md.side, z, &lvl);
            if (lvl < lmax[(size_t) m] - 12.0f) continue;
            if (loss < worst) { worst = loss; wz = z; Mw = 0; Sw = 0;
                for (int b = 1; b <= 29; ++b) if (zoneOfBand (b) == z) { Mw += dbToPow (md.mid[b]); Sw += dbToPow (md.side[b]); } }
        }
        if (worst < -9.0f)
        {
            out.flip[md.id] = { worst, wz };   // mostly out of phase: narrowing can't fix it, flipping one side can
            for (int b = 0; b < kNumBands; ++b) W[(size_t) m][(size_t) b] = md.side[b];   // after the flip, mono = old side
            lmax[(size_t) m] = -200; for (int b = 1; b <= 29; ++b) lmax[(size_t) m] = std::max (lmax[(size_t) m], W[(size_t) m][(size_t) b]);
        }
        else if (worst < -3.5f && Sw > 1e-12)
        {
            const float w = (float) std::clamp (std::sqrt (Mw * (std::pow (10.0, 0.2) - 1.0) / Sw), 0.3, 1.0);
            out.width[md.id] = { w, worst };
            out.widthZone[md.id] = wz;
        }
    }

    // C. level vs the anchor
    int anchor = -1;
    for (int m = 0; m < M && anchor < 0; ++m) if (mods[(size_t) m].role == RoleKick) anchor = m;
    for (int m = 0; m < M && anchor < 0; ++m) if (mods[(size_t) m].role == RoleDrumBus) anchor = m;
    auto delta = [&] (int m) { return levelOf (W[(size_t) m].data()) - levelOf (mods[(size_t) m].mid); };
    if (anchor >= 0)
    {
        out.anchor = mods[(size_t) anchor].id;
        const float la = mods[(size_t) anchor].lufsPre + delta (anchor);
        for (int m = 0; m < M; ++m)
        {
            if (m == anchor) continue;
            const float d = mods[(size_t) m].lufsPre + delta (m) - la
                          - (roleLevel (gp, mods[(size_t) m].role) - roleLevel (gp, mods[(size_t) anchor].role));
            out.levelDev[mods[(size_t) m].id] = d;
            if (std::abs (d) > 1.5f) addAll (m, std::clamp (-d, -12.0f, 12.0f));
        }
    }

    // D. kick / bass: take turns or hit together?
    std::set<std::pair<int, int>> kbTogether, kbTurns;
    for (int k = 0; k < M; ++k)
    {
        if (mods[(size_t) k].role != RoleKick || ! mods[(size_t) k].v2) continue;
        for (int m = 0; m < M; ++m)
        {
            if (m == k || ! isBassRole (mods[(size_t) m].role) || ! mods[(size_t) m].v2) continue;
            bool freqShare = false;
            for (int b = 1; b <= 11; ++b)
            {
                const float t = powToDb (dbToPow (W[(size_t) k][(size_t) b]) + dbToPow (W[(size_t) m][(size_t) b]));
                freqShare |= W[(size_t) k][(size_t) b] > t - 9.0f && W[(size_t) m][(size_t) b] > t - 9.0f;
            }
            if (! freqShare) continue;
            Tandem td; td.kick = mods[(size_t) k].id; td.bass = mods[(size_t) m].id;
            td.ov = timeOverlap (mods[(size_t) k].step, mods[(size_t) m].step, 0, 1);
            td.together = td.ov >= 0.45f;
            float pk[kSteps], mx = 0;
            for (int s = 0; s < kSteps; ++s) { pk[s] = dbToPow (mods[(size_t) k].step[0][s]) + dbToPow (mods[(size_t) k].step[1][s]); mx = std::max (mx, pk[s]); }
            int hits = 0, tail = 0;
            for (int s = 0; s < kSteps; ++s)
            {
                const float nrm = mx > 0 ? pk[s] / mx : 0.0f;
                // a hit = a step clearly louder than the step before it
                const float prev = mx > 0 ? pk[(s + kSteps - 1) % kSteps] / mx : 0.0f;
                const bool hit = nrm > 0.4f && nrm > prev * 1.4f;
                td.steps[s] = (uint8_t) (hit ? std::clamp (nrm, 0.0f, 1.0f) * 255.0f : 0.0f);
                if (hit)
                {
                    ++hits;
                    for (int t = 1; t < 4 && pk[(s + t) % kSteps] / mx > 0.35f; ++t) ++tail;
                }
            }
            const double stepMs = 60000.0 / std::max (40.0, bpm) / 4.0;
            td.rel = (float) std::clamp ((hits ? (double) tail / hits : 1.0) * stepMs + 0.6 * stepMs, 40.0, 250.0);
            td.depth = std::clamp (6.0f + 4.0f * (td.ov - 0.45f) / 0.55f, 6.0f, 10.0f);
            out.tandems.push_back (td);
            (td.together ? kbTogether : kbTurns).insert ({ k, m });
        }
    }

    // E. tone of the predicted master vs the target (before clashes, so clash cuts see it)
    double midSum[kNumBands] {};
    for (int m = 0; m < M; ++m) for (int b = 0; b < kNumBands; ++b) midSum[b] += dbToPow (mods[(size_t) m].mid[b]);
    float P[kNumBands], Pn[kNumBands];
    for (int b = 0; b < kNumBands; ++b)
    {
        double s = 0;
        for (int m = 0; m < M; ++m) s += dbToPow (W[(size_t) m][(size_t) b]);
        const double unacc = std::max (0.0, (double) dbToPow (sd.mMid[b]) - midSum[b]);
        P[b] = powToDb (s + (unacc > 0.1 * midSum[b] ? unacc : 0.0));
    }
    normaliseCurve (P, Pn);
    for (int z = 1; z < kNumZones; ++z)
    {
        double dsum = 0; int n = 0, peak = -1, low = -1; float peakDev = -100, lowDev = 100;
        for (int b = 1; b <= 29; ++b)
        {
            if (zoneOfBand (b) != z) continue;
            const float d = Pn[b] - tgt[b];
            dsum += d; ++n;
            if (d > peakDev) { peakDev = d; peak = b; }
            if (d < lowDev) { lowDev = d; low = b; }
        }
        const float zd = (float) (dsum / std::max (1, n));
        const float thr = (z == 4 && gp.resonanceOK) ? 4.5f : 3.0f;
        if (std::abs (zd) <= thr) continue;
        const bool tooMuch = zd > 0;
        const int b = tooMuch ? peak : low;
        double tb = 0; for (int m = 0; m < M; ++m) tb += dbToPow (W[(size_t) m][(size_t) b]);
        int pick = -1; float best = -1;
        for (int m = 0; m < M; ++m)
        {
            const float share = (float) (dbToPow (W[(size_t) m][(size_t) b]) / std::max (tb, 1e-12));
            if (W[(size_t) m][(size_t) b] < powToDb (tb) - (tooMuch ? 12.0f : 15.0f)) continue;
            const float own = ownership (gp, mods[(size_t) m].role, z);
            const float score = tooMuch ? share * (10.0f - own + 1.0f) : share * (own + 1.0f);
            if (score > best) { best = score; pick = m; }
        }
        if (pick < 0) continue;
        ToneF t; t.id = mods[(size_t) pick].id; t.zone = z; t.f = fc()[b]; t.dev = zd;
        t.gain = tooMuch ? -std::min (zd - 1.0f, 6.0f) : std::min (-zd - 1.0f, 4.0f);
        t.q = tooMuch ? (z == 1 ? 0.8f : 1.0f) : 0.9f;
        out.tones.push_back (t);
        EqBand teb; teb.type = EqBell; teb.on = 1; teb.freqHz = t.f; teb.gainDb = t.gain; teb.q = t.q;
        applyBand (pick, teb);
    }
    // F. clashes, checked in mono (mid) and stereo (left/right), only where they play at the same time.
    double T[kNumBands] {}, TL[kNumBands] {}, TR[kNumBands] {}; float maxT = -200;
    for (int b = 1; b <= 29; ++b)
    {
        for (int m = 0; m < M; ++m)
        {
            T[b] += dbToPow (W[(size_t) m][(size_t) b]);
            TL[b] += dbToPow (WL[(size_t) m][(size_t) b]);
            TR[b] += dbToPow (WR[(size_t) m][(size_t) b]);
        }
        maxT = std::max (maxT, powToDb (T[b]));
    }
    struct Hit { int loser, winner, b; float cut, sev; bool monoOnly; };
    std::vector<Hit> hits;
    auto sevIn = [] (float a, float b, float tot, float sep)
    {
        if (a < tot - 9.0f || b < tot - 9.0f) return 0.0f;
        return std::clamp ((sep - std::abs (a - b)) / sep, 0.0f, 1.0f);
    };
    // Per band: the bus that owns the zone keeps it; every other bus sits just far enough below
    // everything ranked above it (using the levels after their own cuts), so cuts never cancel out.
    for (int b = 1; b <= 29; ++b)
    {
        const float tdb = powToDb (T[b]);
        if (tdb < maxT - 35.0f || tdb < -80.0f) continue;
        const int z = zoneOfBand (b);
        float sep = gp.sep[z];
        if (gp.resonanceOK && (z == 2 || z == 3)) sep *= 0.85f;
        std::vector<int> cand;
        for (int m = 0; m < M; ++m) if (W[(size_t) m][(size_t) b] >= tdb - 9.0f) cand.push_back (m);
        if (cand.size() < 2) continue;
        std::sort (cand.begin(), cand.end(), [&] (int x, int y)
        {
            const float ox = ownership (gp, mods[(size_t) x].role, z), oy = ownership (gp, mods[(size_t) y].role, z);
            return std::abs (ox - oy) > 0.01f ? ox > oy : W[(size_t) x][(size_t) b] > W[(size_t) y][(size_t) b];
        });
        std::vector<float> lvl; for (int m : cand) lvl.push_back (W[(size_t) m][(size_t) b]);
        for (size_t k = 1; k < cand.size(); ++k)
        {
            const int c = cand[k];
            float need = 0, sevMax = 0; int win = -1; bool monoOnly = true;
            for (size_t j = 0; j < k; ++j)
            {
                const int w = cand[j];
                float sev = sevIn (lvl[j], lvl[k], tdb, sep);
                if (sev <= 0) continue;
                bool mo = false;
                if (mods[(size_t) w].v2 && mods[(size_t) c].v2)
                {
                    const float st = std::max (sevIn (WL[(size_t) w][(size_t) b], WL[(size_t) c][(size_t) b], powToDb (TL[b]), sep),
                                               sevIn (WR[(size_t) w][(size_t) b], WR[(size_t) c][(size_t) b], powToDb (TR[b]), sep));
                    mo = st < 0.15f;
                    sev *= ovFactor (timeOverlap (mods[(size_t) w].step, mods[(size_t) c].step, z, z));
                }
                float scale = mo ? 0.6f : 1.0f;
                const bool kickW = mods[(size_t) w].role == RoleKick, kickC = mods[(size_t) c].role == RoleKick;
                const auto kbm = std::make_pair (kickW ? w : c, kickW ? c : w);
                if (z <= 1 && (kickW || kickC) && (kbTurns.count (kbm) || kbTogether.count (kbm)))
                {
                    if (kbTurns.count (kbm)) { if (fc()[b] < 100.0f) continue; scale *= 0.5f; sev = std::max (sev, 0.25f); }
                    else scale *= 0.7f;    // the duck takes care of the rest
                }
                if (sev < 0.08f) continue;
                const float n = (sep + 1.0f - (lvl[j] - lvl[k])) * scale;   // aim 1 dB past the line
                if (n > need) { need = n; win = w; }
                sevMax = std::max (sevMax, sev);
                monoOnly &= mo;
            }
            if (win < 0 || need < 1.0f) continue;
            const float cut = std::min (need, 9.0f);
            lvl[k] -= cut;
            hits.push_back ({ c, win, b, cut, sevMax, monoOnly });
        }
    }
    std::sort (hits.begin(), hits.end(), [] (const Hit& x, const Hit& y) { return std::tie (x.loser, x.winner, x.b) < std::tie (y.loser, y.winner, y.b); });
    for (size_t i = 0; i < hits.size();)
    {
        size_t j = i;
        float cut = 0, sev = 0; double logf = 0, wsum = 0; bool monoOnly = true;
        while (j < hits.size() && hits[j].loser == hits[i].loser && hits[j].winner == hits[i].winner && (j == i || hits[j].b - hits[j - 1].b <= 1))
        {
            cut = std::max (cut, hits[j].cut); sev = std::max (sev, hits[j].sev); monoOnly &= hits[j].monoOnly;
            logf += std::log (fc()[hits[j].b]) * hits[j].cut; wsum += hits[j].cut;
            ++j;
        }
        const int b0 = hits[i].b, b1 = hits[j - 1].b;
        if (cut <= 1.0f && sev < 0.2f) { i = j; continue; }
        Clash c;
        c.loser = mods[(size_t) hits[i].loser].id; c.winner = mods[(size_t) hits[i].winner].id;
        c.f = (float) std::exp (logf / wsum); c.cut = cut; c.sev = sev; c.monoOnly = monoOnly;
        c.q = qForOctaves ((b1 - b0 + 1) / 3.0f);
        c.zone = zoneOfBand ((b0 + b1) / 2);
        c.flo = fc()[b0] * std::pow (2.0f, -1.0f / 6.0f); c.fhi = fc()[b1] * std::pow (2.0f, 1.0f / 6.0f);
        double zp = 0; for (int b = 1; b <= 29; ++b) if (zoneOfBand (b) == c.zone) zp += dbToPow (mods[(size_t) hits[i].winner].mid[b]);
        c.refDb = powToDb (zp);
        out.clashes.push_back (c);
        EqBand eb; eb.type = EqBell; eb.on = 1; eb.freqHz = c.f; eb.gainDb = -c.cut; eb.q = c.q;
        applyBand (hits[i].loser, eb);
        i = j;
    }

    return out;
}

// Predicted response of a fix at one band, with adaptive bands only on when the partner plays.
float fixAt (const FixMsg& f, int b, const std::set<uint64_t>& activeNow, bool includeTrim = true)
{
    float db = includeTrim ? f.fix.trimDb : 0.0f;
    for (int i = 0; i < kMaxEqBands; ++i)
    {
        const auto& eb = f.fix.bands[i];
        if (! eb.on) continue;
        if (f.adaptive[i].mode == 1 && ! activeNow.count (f.adaptive[i].partnerId)) continue;
        db += bandResponseDb (eb, fc()[b]);
    }
    return db;
}
} // namespace

// ---------------------------------------------------------------------------
// Plans for the whole track
// ---------------------------------------------------------------------------
void MixBrain::regenerate()
{
    ui.plans.clear();
    ui.barStatus.clear(); ui.barPred.clear(); ui.barIssue.clear(); ui.barIssuePred.clear();
    if (! ui.hasLearn || bars.empty()) return;
    const auto& gp = genre (target.genre);
    const juce::String tname = targetName (target);
    float tgt[kNumBands];
    targetShape (target, tgt);
    const double bpm = ui.bpm > 1 ? ui.bpm : 128.0;
    auto nameOf = [&] (uint64_t id) { auto it = modInfo.find (id); return it == modInfo.end() ? juce::String ("?") : it->second.name; };
    auto roleOf = [&] (uint64_t id) { auto it = modInfo.find (id); return it == modInfo.end() ? (int) RoleCustom : it->second.role; };

    // ---- aggregate each unlocked section ----
    std::vector<SecData> secs;
    std::vector<SecFind> finds;
    for (auto& s : ui.sections)
    {
        if (s.locked) continue;
        SecData sd; sd.label = s.label;
        std::map<uint64_t, BarMod> acc; std::map<uint64_t, int> activeBars;
        double mMid[kNumBands] {}, mSide[kNumBands] {}, en = 0; int nb = 0;
        for (int b = s.start; b < s.end; ++b)
        {
            auto it = bars.find (b);
            if (it == bars.end() || it->second.n == 0) continue;
            const auto& bd = it->second;
            ++nb;
            for (int k = 0; k < kNumBands; ++k) { mMid[k] += bd.mMid[k] / bd.n; mSide[k] += bd.mSide[k] / bd.n; }
            en += bd.mLufs / bd.n;
            for (auto& [id, m] : bd.mods)
            {
                if (m.n == 0 || barLevel (m) < kActiveDb) continue;
                auto& A = acc[id];
                for (int k = 0; k < kNumBands; ++k) { A.mid[k] += m.mid[k] / m.n; A.side[k] += m.side[k] / m.n; A.L[k] += m.L[k] / m.n; A.R[k] += m.R[k] / m.n; }
                for (int z = 0; z < kZones; ++z) for (int st = 0; st < kSteps; ++st) A.step[z][st] += m.step[z][st] / m.n;
                A.lufsPre += m.lufsPre / m.n; A.wsub += m.wsub / m.n; A.v2 = m.v2;
                ++activeBars[id];
            }
        }
        if (nb == 0) continue;
        for (int k = 0; k < kNumBands; ++k) { sd.mMid[k] = powToDb (mMid[k] / nb); sd.mSide[k] = powToDb (mSide[k] / nb); }
        sd.weight = (float) nb * (float) (en / nb) * 1e6f;
        for (auto& [id, A] : acc)
        {
            const int n = activeBars[id];
            if (n < std::max (1, nb / 4)) continue;
            SecMod sm; sm.id = id; sm.role = roleOf (id); sm.name = nameOf (id); sm.v2 = A.v2;
            for (int k = 0; k < kNumBands; ++k) { sm.mid[k] = powToDb (A.mid[k] / n); sm.side[k] = powToDb (A.side[k] / n); sm.L[k] = powToDb (A.L[k] / n); sm.R[k] = powToDb (A.R[k] / n); }
            for (int z = 0; z < kZones; ++z) for (int st = 0; st < kSteps; ++st) sm.step[z][st] = powToDb (A.step[z][st] / n);
            sm.lufsPre = powToDb (A.lufsPre / n); sm.wsub = (float) (A.wsub / n);
            sd.mods.push_back (sm);
        }
        secs.push_back (sd);
        finds.push_back (analyseSection (sd, gp, tgt, bpm));
    }
    double totalW = 0; for (auto& s : secs) totalW += s.weight;
    if (totalW <= 0) totalW = 1;

    // ---- merge the sections into one adaptive plan per bus ----
    std::map<uint64_t, std::vector<FixItem>> items;
    auto where = [] (const std::vector<juce::String>& v)
    {
        juce::StringArray a; for (auto& s : v) if (! a.contains (s)) a.add (s);
        if (a.size() > 3) { a.removeRange (3, a.size()); a.add ("..."); }
        return a.joinIntoString (", ");
    };
    std::set<uint64_t> everyone;
    for (auto& s : secs) for (auto& m : s.mods) everyone.insert (m.id);

    // clean-up
    std::map<uint64_t, std::pair<float, float>> cleanup;
    std::map<uint64_t, std::vector<juce::String>> cleanupWhere;
    for (size_t i = 0; i < finds.size(); ++i)
        for (auto& [id, c] : finds[i].cleanup)
        {
            auto& e = cleanup[id]; e.first = c.first; e.second = std::max (e.second, c.second);
            cleanupWhere[id].push_back (secs[i].label);
        }
    for (auto& [id, c] : cleanup)
    {
        FixItem it; it.cat = FixItem::Cleanup; it.kind = FixItem::Band;
        it.status = c.second > 15.0f ? 2 : 1;
        it.band.type = EqLowCut; it.band.on = 1; it.band.freqHz = c.first;
        it.text = "Low energy below " + fmtHz (c.first) + " isn't needed on a " + roleInfo (roleOf (id)).name + " bus - low cut at " + fmtHz (c.first);
        it.diy = "EQ Eight: low cut (48 dB/oct) at " + fmtHz (c.first);
        it.where = where (cleanupWhere[id]);
        it.weight = 8.0f + c.second / 5.0f;
        items[id].push_back (it);
    }
    // mono below
    std::map<uint64_t, float> monoB;
    for (auto& f : finds) for (auto& [id, w] : f.monoBelow) monoB[id] = std::max (monoB[id], w);
    for (auto& [id, w] : monoB)
    {
        FixItem it; it.cat = FixItem::Mono; it.kind = FixItem::MonoBelow;
        it.status = w > 0.3f ? 2 : 1; it.mono = gp.monoHz;
        it.text = "Low end is wide (" + juce::String (juce::roundToInt (w * 100)) + "% side) - mono below " + fmtHz (gp.monoHz) + " so it hits on club systems";
        it.diy = "Utility: Bass Mono on, " + fmtHz (gp.monoHz);
        it.weight = 6.0f + w * 10.0f;
        items[id].push_back (it);
    }
    // width (falls apart in mono)
    std::map<uint64_t, std::pair<float, float>> widthT; std::map<uint64_t, int> widthZ;
    for (auto& f : finds)
        for (auto& [id, w] : f.width)
        {
            auto it = widthT.find (id);
            if (it == widthT.end() || w.first < it->second.first) { widthT[id] = w; widthZ[id] = f.widthZone.at (id); }
        }
    for (auto& [id, w] : widthT)
    {
        FixItem it; it.cat = FixItem::Width; it.kind = FixItem::WidthK;
        it.status = w.second < -6.0f ? 2 : 1; it.width = w.first;
        it.text = "Loses " + juce::String (-w.second, 1) + " dB at " + zoneName (widthZ[id]) + " in mono"
                + juce::String (w.second < -6.0f ? " (out of phase)" : " (very wide)") + " - width " + juce::String (juce::roundToInt (w.first * 100)) + "%";
        it.diy = "Utility: Width " + juce::String (juce::roundToInt (w.first * 100)) + "% (check with Utility Mono on the master)";
        it.weight = 7.0f - w.second;
        items[id].push_back (it);
    }
    // out of phase -> flip the right channel
    std::map<uint64_t, std::pair<float, int>> flips;
    for (auto& f : finds) for (auto& [id, v] : f.flip) if (! flips.count (id) || v.first < flips[id].first) flips[id] = v;
    for (auto& [id, v] : flips)
    {
        FixItem it; it.cat = FixItem::Width; it.kind = FixItem::FlipK; it.status = 2;
        it.text = "Out of phase: loses " + juce::String (-v.first, 1) + " dB at " + zoneName (v.second) + " in mono (nearly cancels) - flip the right channel's polarity";
        it.diy = "Utility: turn on Phase invert for the right channel (R), then check with Utility Mono on the master";
        it.weight = 30.0f;
        items[id].push_back (it);
    }
    // level (loud sections count more)
    std::map<uint64_t, double> lvSum, lvW; uint64_t anchorId = 0;
    for (size_t i = 0; i < finds.size(); ++i)
    {
        if (finds[i].anchor) anchorId = finds[i].anchor;
        for (auto& [id, d] : finds[i].levelDev) { lvSum[id] += d * secs[i].weight; lvW[id] += secs[i].weight; }
    }
    for (auto id : everyone)
    {
        FixItem it;
        if (id == anchorId) { it.text = "Level anchor: the other buses are balanced against this one"; items[id].push_back (it); continue; }
        if (! lvW.count (id))
        {
            if (! anchorId) { it.text = "Add a MIX Scout set to Kick (or Drum Bus) to balance levels"; items[id].push_back (it); }
            continue;
        }
        const float d = (float) (lvSum[id] / lvW[id]);
        if (std::abs (d) > 1.5f)
        {
            it.cat = FixItem::Level; it.kind = FixItem::Trim;
            it.status = std::abs (d) > 4.0f ? 2 : 1;
            it.trim = std::clamp (-d, -12.0f, 12.0f);
            it.text = "Level: " + juce::String (std::abs (d), 1) + " dB too " + (d > 0 ? "loud" : "quiet") + " vs " + nameOf (anchorId) + " for " + tname
                    + " - trim " + fmtDb (it.trim, true);
            it.diy = "Utility: Gain " + fmtDb (it.trim, true) + " (or lower/raise the bus fader)";
            it.weight = 5.0f + std::abs (d);
        }
        else it.text = "Level vs " + nameOf (anchorId) + " OK (" + fmtDb (d, true) + ")";
        items[id].push_back (it);
    }
    // kick / bass tandem
    struct DuckPlan { Tandem td; double w = 0; std::vector<juce::String> where; };
    std::map<uint64_t, DuckPlan> ducks; std::map<std::pair<uint64_t, uint64_t>, std::pair<float, int>> turns;
    for (size_t i = 0; i < finds.size(); ++i)
        for (auto& td : finds[i].tandems)
        {
            if (td.together)
            {
                auto& d = ducks[td.bass];
                if (secs[i].weight > d.w) { d.td = td; d.w = secs[i].weight; }
                d.where.push_back (secs[i].label);
            }
            else { auto& t = turns[{ td.kick, td.bass }]; t.first += td.ov; ++t.second; }
        }
    for (auto& [bass, d] : ducks)
    {
        FixItem it; it.cat = FixItem::Duck; it.kind = FixItem::DuckK;
        it.status = d.td.ov >= 0.7f ? 2 : 1;
        it.duck.on = 1; it.duck.depthDb = d.td.depth; it.duck.releaseMs = d.td.rel; it.duck.curve = 1.6f;
        const int r = roleOf (bass);
        it.duck.freqHz = (r == RoleSubBass || r == Role808 || r == RoleRollingBass) ? 0.0f : 250.0f;
        std::copy (std::begin (d.td.steps), std::end (d.td.steps), it.duck.steps);
        it.duck.triggerId = d.td.kick;
        it.text = nameOf (bass) + " hits with " + nameOf (d.td.kick) + " (" + juce::String (juce::roundToInt (d.td.ov * 100)) + "% overlap) - Smart Duck "
                + fmtDb (-d.td.depth) + ", release " + juce::String (juce::roundToInt (d.td.rel)) + " ms"
                + (it.duck.freqHz > 0 ? " below " + fmtHz (it.duck.freqHz) : juce::String());
        const int mix = juce::roundToInt (std::clamp (d.td.depth / 12.0f, 0.3f, 1.0f) * 100.0f);
        it.diy = "Compressor on " + nameOf (bass) + ", sidechain from " + nameOf (d.td.kick) + ": ratio 4:1, attack 0.1 ms, release "
               + juce::String (juce::roundToInt (d.td.rel)) + " ms, threshold for ~" + juce::String (juce::roundToInt (d.td.depth)) + " dB reduction. Or Kickstart 3: 1/4, mix " + juce::String (mix) + "%";
        it.where = where (d.where);
        it.weight = 25.0f + d.td.ov * 10.0f;
        items[bass].push_back (it);
    }
    for (auto& [pr, t] : turns)
    {
        if (ducks.count (pr.second)) continue;
        FixItem it; it.cat = FixItem::Info;
        it.text = nameOf (pr.second) + " and " + nameOf (pr.first) + " take turns (" + juce::String (juce::roundToInt (t.first / t.second * 100)) + "% overlap) - no duck needed";
        items[pr.second].push_back (it);
    }
    // clashes -> adaptive cuts on the bus that makes room
    struct CPlan { Clash c; std::vector<juce::String> where; std::set<uint64_t> winners; };
    std::map<uint64_t, std::vector<CPlan>> cplans;
    for (size_t i = 0; i < finds.size(); ++i)
        for (auto& c : finds[i].clashes)
        {
            auto& v = cplans[c.loser];
            bool merged = false;
            for (auto& p : v)
                if (std::abs (std::log (p.c.f / c.f)) < std::log (p.c.winner == c.winner ? 1.41f : 1.26f))
                {
                    if (p.c.winner != c.winner) p.winners.insert (c.winner);
                    if (c.cut > p.c.cut && p.c.winner != c.winner) p.c.winner = c.winner;
                    p.c.f = std::sqrt (p.c.f * c.f); p.c.cut = std::max (p.c.cut, c.cut); p.c.q = std::min (p.c.q, c.q);
                    p.c.sev = std::max (p.c.sev, c.sev); p.c.flo = std::min (p.c.flo, c.flo); p.c.fhi = std::max (p.c.fhi, c.fhi);
                    p.c.monoOnly = p.c.monoOnly && c.monoOnly; p.c.refDb = std::max (p.c.refDb, c.refDb);
                    p.where.push_back (secs[i].label); merged = true; break;
                }
            if (! merged) { CPlan p; p.c = c; p.where.push_back (secs[i].label); p.winners.insert (c.winner); v.push_back (p); }
        }
    for (auto& [los, v] : cplans)
        for (auto& p : v)
        {
            FixItem it; it.cat = FixItem::Clash; it.kind = FixItem::Band;
            it.status = p.c.sev >= 0.5f ? 2 : 1;
            it.band.type = EqBell; it.band.on = 1; it.band.freqHz = p.c.f; it.band.gainDb = -p.c.cut; it.band.q = p.c.q;
            const bool v2Both = [&] { bool a = false, b = false; for (auto& s : secs) for (auto& m : s.mods) { if (m.id == los) a = m.v2; if (m.id == p.c.winner) b = m.v2; } return a && b; }();
            it.adaptive = v2Both && p.winners.size() == 1; it.partnerId = p.c.winner; it.refDb = p.c.refDb;
            juce::StringArray wn; for (auto w : p.winners) wn.add (nameOf (w));
            if (! wn.contains (nameOf (p.c.winner))) wn.insert (0, nameOf (p.c.winner));
            it.text = "Clashes with " + wn.joinIntoString (", ") + " at " + fmtHz (p.c.flo) + "-" + fmtHz (p.c.fhi) + " (" + zoneName (p.c.zone) + ") - cut "
                    + juce::String (p.c.cut, 1) + " dB at " + fmtHz (p.c.f) + (it.adaptive ? " while " + nameOf (p.c.winner) + " plays" : juce::String())
                    + (p.c.monoOnly ? " (only clashes in mono)" : juce::String());
            it.diy = it.adaptive ? "Multiband Dynamics on " + nameOf (los) + ", sidechain from " + nameOf (p.c.winner) + ": duck the band around "
                                       + fmtHz (p.c.f) + " by ~" + juce::String (juce::roundToInt (p.c.cut)) + " dB. Simple version: EQ Eight bell "
                                       + fmtHz (p.c.f) + " " + fmtDb (-p.c.cut) + ", Q " + juce::String (p.c.q, 1)
                                 : "EQ Eight: bell " + fmtHz (p.c.f) + ", " + fmtDb (-p.c.cut) + ", Q " + juce::String (p.c.q, 1);
            it.where = where (p.where);
            it.weight = 20.0f + p.c.sev * 10.0f + p.c.cut;
            items[los].push_back (it);
        }
    // tone (weighted across sections)
    std::map<std::pair<uint64_t, int>, std::tuple<double, double, double, std::vector<juce::String>>> tsum;   // gain*w, f*w, dev*w
    for (size_t i = 0; i < finds.size(); ++i)
        for (auto& t : finds[i].tones)
        {
            auto& e = tsum[{ t.id, t.zone }];
            std::get<0> (e) += t.gain * secs[i].weight; std::get<1> (e) += std::log (t.f) * secs[i].weight;
            std::get<2> (e) += t.dev * secs[i].weight; std::get<3> (e).push_back (secs[i].label);
        }
    for (auto& [key, e] : tsum)
    {
        const float gain = (float) (std::get<0> (e) / totalW);
        if (std::abs (gain) < 1.0f) continue;
        const double wsum = std::accumulate (secs.begin(), secs.end(), 0.0, [&] (double s, const SecData& sd)
                            { return s + (std::find (std::get<3> (e).begin(), std::get<3> (e).end(), sd.label) != std::get<3> (e).end() ? sd.weight : 0.0); });
        const float f = (float) std::exp (std::get<1> (e) / std::max (1e-9, wsum));
        const float dev = (float) (std::get<2> (e) / std::max (1e-9, wsum));
        bool nearCut = false;
        for (auto& x : items[key.first]) if (x.kind == FixItem::Band && std::abs (std::log (x.band.freqHz / f)) < std::log (1.6f)) nearCut = true;
        if (nearCut) continue;
        FixItem it; it.cat = FixItem::Tone; it.kind = FixItem::Band;
        it.band.type = EqBell; it.band.on = 1; it.band.freqHz = f; it.band.gainDb = gain; it.band.q = gain < 0 ? 1.0f : 0.9f;
        it.status = std::abs (dev) > 6.0f ? 2 : 1;
        it.text = juce::String (zoneName (key.second)) + " is " + juce::String (std::abs (dev), 1) + " dB " + (dev > 0 ? "above" : "below") + " the " + tname
                + " curve - " + (gain < 0 ? "cut " : "boost ") + juce::String (std::abs (gain), 1) + " dB at " + fmtHz (f) + " on this bus";
        it.diy = "EQ Eight: bell " + fmtHz (f) + ", " + fmtDb (gain, true) + ", Q " + juce::String (it.band.q, 1);
        it.where = where (std::get<3> (e));
        it.weight = 4.0f + std::abs (dev);
        items[key.first].push_back (it);
    }

    // band budget (6 per Scout)
    for (auto& [id, v] : items)
    {
        std::vector<size_t> bi;
        for (size_t i = 0; i < v.size(); ++i) if (v[i].kind == FixItem::Band) bi.push_back (i);
        std::sort (bi.begin(), bi.end(), [&] (size_t x, size_t y) { return v[x].weight > v[y].weight; });
        for (size_t k = kMaxEqBands; k < bi.size(); ++k)
        {
            auto& it = v[bi[k]];
            it.kind = FixItem::None; it.cat = FixItem::Info;
            it.text = "(Skipped, 6-band limit) " + it.text;
        }
    }

    // ---- per-bar status now and predicted after the fix ----
    std::map<uint64_t, FixMsg> planned;
    for (auto& [id, v] : items) planned[id] = buildMsg (id, v, false);
    auto lockedBar = [&] (int b) { for (auto& s : ui.sections) if (b >= s.start && b < s.end) return s.locked; return false; };
    struct PairIssue { uint64_t a = 0, b = 0; int band = -1; float la = 0, lb = 0, sep = 0; };
    auto evalBar = [&] (const BarData& bd, const std::map<uint64_t, FixMsg>* fixes, juce::String* issue, PairIssue* pi = nullptr) -> int
    {
        std::vector<uint64_t> ids; std::vector<std::array<float, kNumBands>> mid, side;
        std::vector<const BarMod*> bm;
        float loud = -200;
        for (auto& [id, m] : bd.mods) if (m.n) loud = std::max (loud, barLevel (m));
        std::set<uint64_t> act;
        for (auto& [id, m] : bd.mods) if (m.n && barLevel (m) > std::max (kActiveDb, loud - 30.0f)) act.insert (id);
        double dMid[kNumBands] {}, dSide[kNumBands] {};
        for (auto id : act)
        {
            const auto& m = bd.mods.at (id);
            std::array<float, kNumBands> a {}, s {};
            const FixMsg* fx = nullptr;
            if (fixes) { auto it = fixes->find (id); if (it != fixes->end()) fx = &it->second; }
            const bool flip = fx && fx->flipRight && m.v2;
            for (int b = 0; b < kNumBands; ++b)
            {
                a[(size_t) b] = powToDb (m.mid[b] / m.n);
                s[(size_t) b] = powToDb (m.side[b] / m.n);
                if (flip)
                {
                    const float om = a[(size_t) b], os = s[(size_t) b];
                    dMid[b] += dbToPow (os) - dbToPow (om); dSide[b] += dbToPow (om) - dbToPow (os);
                    a[(size_t) b] = os; s[(size_t) b] = om;
                }
                if (fx)
                {
                    const float r = fixAt (*fx, b, act);
                    const float sw = 20.0f * std::log10 (std::max (0.05f, fx->width)) + (fx->fix.monoBelowHz > 0 && fc()[b] < fx->fix.monoBelowHz ? -30.0f : 0.0f);
                    dMid[b] += dbToPow (a[(size_t) b] + r) - dbToPow (a[(size_t) b]);
                    dSide[b] += dbToPow (s[(size_t) b] + r + sw) - dbToPow (s[(size_t) b]);
                    a[(size_t) b] += r; s[(size_t) b] += r + sw;
                }
            }
            ids.push_back (id); mid.push_back (a); side.push_back (s); bm.push_back (&m);
        }
        float maxSev = 0; juce::String what;
        double T[kNumBands] {}; float maxT = -200;
        for (int b = 1; b <= 29; ++b) { for (auto& a : mid) T[b] += dbToPow (a[(size_t) b]); maxT = std::max (maxT, powToDb (T[b])); }
        for (int b = 1; b <= 29; ++b)
        {
            const float tdb = powToDb (T[b]);
            if (tdb < maxT - 35.0f || tdb < -80.0f) continue;
            const int z = zoneOfBand (b);
            const float sep = gp.sep[z];
            for (size_t x = 0; x < ids.size(); ++x)
                for (size_t y = x + 1; y < ids.size(); ++y)
                {
                    const float wm = mid[x][(size_t) b], wn = mid[y][(size_t) b];
                    if (wm < tdb - 9.0f || wn < tdb - 9.0f) continue;
                    float sev = std::clamp ((sep - std::abs (wm - wn)) / sep, 0.0f, 1.0f);
                    if (bm[x]->v2 && bm[y]->v2)
                    {
                        float sa[kZones][kSteps], sb[kZones][kSteps];
                        for (int zz = 0; zz < kZones; ++zz) for (int st = 0; st < kSteps; ++st)
                        { sa[zz][st] = powToDb (bm[x]->step[zz][st] / bm[x]->n); sb[zz][st] = powToDb (bm[y]->step[zz][st] / bm[y]->n); }
                        sev *= ovFactor (timeOverlap (sa, sb, z, z));
                    }
                    if (fixes && z <= 1)
                        for (auto pr : { std::make_pair (x, y), std::make_pair (y, x) })
                        {
                            auto it = fixes->find (ids[pr.second]);
                            if (it != fixes->end() && it->second.duck.on && it->second.duck.triggerId == ids[pr.first]) sev *= 0.25f;
                        }
                    if (sev > maxSev)
                    {
                        maxSev = sev; what = nameOf (ids[x]) + " vs " + nameOf (ids[y]) + " at " + fmtHz (fc()[b]);
                        if (pi) { pi->a = ids[x]; pi->b = ids[y]; pi->band = b; pi->la = wm; pi->lb = wn; pi->sep = sep; }
                    }
                }
        }
        float pm[kNumBands], ps[kNumBands];
        for (int b = 0; b < kNumBands; ++b)
        {
            pm[b] = powToDb (std::max (1e-12, bd.mMid[b] / bd.n + dMid[b]));
            ps[b] = powToDb (std::max (1e-12, bd.mSide[b] / bd.n + dSide[b]));
        }
        float worst = 0; int wz = 0, zl[kZones]; float zlv[kZones], mx = -200;
        for (int z = 0; z < kZones; ++z) { monoLoss (pm, ps, z, &zlv[z]); mx = std::max (mx, zlv[z]); zl[z] = 0; }
        for (int z = 1; z < kZones; ++z)
        {
            if (zlv[z] < mx - 25.0f) continue;
            const float l = monoLoss (pm, ps, z);
            if (l < worst) { worst = l; wz = z; }
        }
        juce::ignoreUnused (zl);
        const int st = (maxSev >= 0.5f || worst < -6.0f) ? 2 : (maxSev >= 0.2f || worst < -3.5f) ? 1 : 0;
        if (pi && maxSev < 0.5f) pi->band = -1;
        if (issue)
            *issue = st == 0 ? juce::String ("OK")
                   : (maxSev >= 0.2f ? what : "Mono: " + juce::String (zoneName (wz)) + " " + juce::String (worst, 1) + " dB");
        return st;
    };

    // ---- check the plan against every learned bar and correct what is still red (up to 3 rounds) ----
    for (int round = 0; round < 5; ++round)
    {
        std::map<std::pair<uint64_t, int>, std::pair<float, uint64_t>> extra;   // (loser, band) -> extra cut, winner
        std::set<std::pair<uint64_t, int>> winnerLouder;
        for (auto& [bar, bd] : bars)
        {
            if (lockedBar (bar)) continue;
            PairIssue pi;
            if (evalBar (bd, &planned, nullptr, &pi) < 2 || pi.band < 0) continue;
            const int z = zoneOfBand (pi.band);
            const float oa = ownership (gp, roleOf (pi.a), z), ob = ownership (gp, roleOf (pi.b), z);
            const bool aWins = std::abs (oa - ob) > 0.01f ? oa > ob : pi.la >= pi.lb;
            const uint64_t los = aWins ? pi.b : pi.a, win = aWins ? pi.a : pi.b;
            const float need = (pi.sep + 1.0f) - std::abs (pi.la - pi.lb) * (aWins == (pi.la >= pi.lb) ? 1.0f : -1.0f);
            auto& e = extra[{ los, pi.band }];
            if (need > e.first) e = { need, win };
            const float lw = aWins ? pi.la : pi.lb, ll = aWins ? pi.lb : pi.la;
            if (lw >= ll) winnerLouder.insert ({ los, pi.band });
        }
        if (extra.empty()) break;
        // Puts up to `amount` dB of cut on bus `id` at frequency f; returns how much it achieved.
        auto addCut = [&] (uint64_t id, float f, float amount, uint64_t partner) -> float
        {
            auto& vec = items[id];
            int nb = 0; for (auto& it : vec) nb += it.kind == FixItem::Band;
            for (size_t k = 0; k < vec.size(); ++k)
            {
                auto& it = vec[k];
                if (! (it.kind == FixItem::Band && it.band.type == EqBell && std::abs (std::log (it.band.freqHz / f)) < std::log (1.15f))) continue;
                const float before = it.band.gainDb;
                it.band.gainDb = std::max (-9.0f, it.band.gainDb - amount);
                if (it.adaptive && it.partnerId != partner) it.adaptive = false;   // now needed against more than one bus
                it.status = std::max (it.status, 1);
                float got = before - it.band.gainDb;
                const float rest = amount - got;
                if (rest > 0.5f && nb < kMaxEqBands)
                {
                    // one band maxed out: stack a second cut on the same spot (keeps following the same partner)
                    FixItem st = it;
                    st.band.gainDb = -std::min (rest, 9.0f);
                    st.text = "Extra cut at " + fmtHz (it.band.freqHz) + " (stacked, " + juce::String (-st.band.gainDb, 1) + " dB) - " + it.text;
                    st.diy = "EQ Eight: a second bell at " + fmtHz (it.band.freqHz) + ", " + fmtDb (st.band.gainDb);
                    st.weight = it.weight - 1.0f;
                    got += -st.band.gainDb;
                    vec.push_back (st);
                }
                return got;
            }
            if (nb >= kMaxEqBands)
            {
                // all 6 bands used: widen and deepen the nearest bell within an octave instead
                FixItem* best = nullptr; float bestD = std::log (2.05f);
                for (auto& it : vec)
                    if (it.kind == FixItem::Band && it.band.type == EqBell)
                    {
                        const float d = std::abs (std::log (it.band.freqHz / f));
                        if (d < bestD) { bestD = d; best = &it; }
                    }
                if (! best) return 0.0f;
                const float before = best->band.gainDb;
                best->band.freqHz = std::sqrt (best->band.freqHz * f);
                best->band.q = std::min (best->band.q, 1.0f);
                best->band.gainDb = std::max (-9.0f, best->band.gainDb - amount * 0.7f);
                best->adaptive = best->adaptive && best->partnerId == partner;
                if (! best->text.contains ("widened")) best->text << " (widened)";
                return (before - best->band.gainDb) * 0.7f;
            }
            FixItem it; it.cat = FixItem::Clash; it.kind = FixItem::Band; it.status = 1;
            it.band.type = EqBell; it.band.on = 1; it.band.freqHz = f; it.band.gainDb = -std::min (amount, 9.0f); it.band.q = 2.5f;
            it.text = "Clashes with " + nameOf (partner) + " around " + fmtHz (f) + " (found checking the plan bar by bar) - cut "
                    + juce::String (-it.band.gainDb, 1) + " dB";
            it.diy = "EQ Eight: bell " + fmtHz (f) + ", " + fmtDb (it.band.gainDb) + ", Q 2.5";
            it.weight = 15.0f;
            vec.push_back (it);
            return -it.band.gainDb;
        };
        for (auto& [key, v] : extra)
        {
            const float f = fc()[key.second];
            const float got = addCut (key.first, f, v.first, v.second);
            const float left = v.first - got;
            if (left > 0.5f && winnerLouder.count (key))   // maxed out, and the owner is the louder one: it shares the space
            {
                const float share = addCut (v.second, f, std::min (left, 4.0f), key.first);
                if (share > 0)
                    for (auto& it : items[v.second])
                        if (it.kind == FixItem::Band && std::abs (std::log (it.band.freqHz / f)) < std::log (1.3f) && ! it.text.contains ("shares"))
                            it.text << " (shares the space with " << nameOf (key.first) << ")";
            }
        }
        for (auto& [id, v] : items) planned[id] = buildMsg (id, v, false);
    }
    // keep loudness: predicted level change of the loud sections -> make-up on every bus
    ui.makeupDb = 0;
    if (ui.keepLoudness && ! items.empty())
    {
        double before = 0, after = 0;
        for (size_t i = 0; i < secs.size(); ++i)
        {
            std::set<uint64_t> act; for (auto& m : secs[i].mods) act.insert (m.id);
            for (auto& m : secs[i].mods)
            {
                const FixMsg fm = buildMsg (m.id, items[m.id], false);
                for (int b = 0; b < kNumBands; ++b)
                {
                    const double kw = kWeights()[b] * secs[i].weight;
                    const double p = dbToPow (m.mid[b]) * kw;
                    const double pf = dbToPow ((fm.flipRight && m.v2) ? m.side[b] : m.mid[b]) * kw;
                    before += p;
                    after += pf * dbToPow (fixAt (fm, b, act)) * ((fm.duck.on && fc()[b] < 300.0f) ? 0.85 : 1.0);
                }
            }
        }
        const float change = powToDb (after) - powToDb (before);
        ui.makeupDb = 0;
        if (change < -0.3f)
        {
            ui.makeupDb = std::min (-change, 6.0f);
            for (auto id : everyone)
            {
                FixItem it; it.cat = FixItem::Loudness; it.kind = FixItem::Makeup; it.status = 1;
                it.trim = ui.makeupDb;
                it.text = "Keep loudness: the fixes take " + juce::String (ui.makeupDb, 1) + " dB out of the mix - add it back here so your limiter is hit as hard";
                it.diy = "Raise your limiter's input gain by " + juce::String (ui.makeupDb, 1) + " dB instead (one place, same result)";
                items[id].push_back (it);
            }
        }
    }

    // order, defaults
    for (auto& [id, v] : items)
    {
        std::stable_sort (v.begin(), v.end(), [] (const FixItem& x, const FixItem& y) { return x.cat != y.cat ? x.cat < y.cat : x.status > y.status; });
        bool anyIssue = false;
        for (auto& it : v) { it.ticked = it.kind != FixItem::None && (it.status >= 1 || it.kind == FixItem::Makeup); anyIssue |= it.kind != FixItem::None && it.kind != FixItem::Makeup; }
        if (! anyIssue) { FixItem it; it.text = "No clashes or problems found for " + tname; v.insert (v.begin(), it); }
    }
    ui.plans = items;
    planned.clear();
    for (auto& [id, v] : items) planned[id] = buildMsg (id, v, false);
    int okNow = 0, okPred = 0, counted = 0;
    for (auto& s : ui.sections) { s.redBars = 0; s.redBarsPred = 0; }
    const int last = bars.rbegin()->first;
    for (int b = ui.firstBar; b <= last; ++b)
    {
        auto it = bars.find (b);
        if (it == bars.end() || lockedBar (b)) { ui.barStatus.push_back (-1); ui.barPred.push_back (-1); ui.barIssue.push_back (lockedBar (b) ? "Locked" : ""); ui.barIssuePred.push_back (""); continue; }
        juce::String issue, issuePred;
        const int now = evalBar (it->second, nullptr, &issue);
        const int pred = evalBar (it->second, &planned, &issuePred);
        ui.barStatus.push_back ((int8_t) now); ui.barPred.push_back ((int8_t) pred); ui.barIssue.push_back (issue); ui.barIssuePred.push_back (issuePred);
        ++counted; okNow += now < 2; okPred += pred < 2;
        for (auto& s : ui.sections) if (b >= s.start && b < s.end) { s.redBars += now == 2; s.redBarsPred += pred == 2; }
    }
    ui.stability = counted ? 100.0f * okNow / counted : 0.0f;
    ui.stabilityPred = counted ? 100.0f * okPred / counted : 0.0f;
}

// ---------------------------------------------------------------------------
// UI + apply
// ---------------------------------------------------------------------------
static bool bandMatches (const EqBand& a, const EqBand& b)
{
    if (! a.on || ! b.on || a.type != b.type) return false;
    if (std::abs (std::log (a.freqHz / b.freqHz)) > 0.03f) return false;
    const bool gainType = a.type == EqBell || a.type == EqLowShelf || a.type == EqHighShelf;
    return ! gainType || std::abs (a.gainDb - b.gainDb) < 0.3f;
}

FixMsg MixBrain::buildMsg (uint64_t id, const std::vector<FixItem>& items, bool selectedOnly) const
{
    FixMsg m;
    int nb = 0;
    for (auto& item : items)
    {
        if (item.kind == FixItem::None || (selectedOnly && ! item.ticked)) continue;
        switch (item.kind)
        {
            case FixItem::Trim:      m.fix.trimDb += item.trim; break;
            case FixItem::Makeup:    m.fix.trimDb += item.trim; m.makeupDb = item.trim; break;
            case FixItem::MonoBelow: m.fix.monoBelowHz = item.mono; break;
            case FixItem::WidthK:    m.width = item.width; break;
            case FixItem::FlipK:     m.flipRight = 1; break;
            case FixItem::DuckK:     m.duck = item.duck; break;
            case FixItem::Band:
                if (nb < kMaxEqBands)
                {
                    m.fix.bands[nb] = item.band;
                    if (item.adaptive) { m.adaptive[nb].mode = 1; m.adaptive[nb].partnerId = item.partnerId; m.adaptive[nb].refDb = item.refDb; }
                    ++nb;
                }
                break;
            default: break;
        }
    }
    m.fix.trimDb = std::clamp (m.fix.trimDb, -12.0f, 12.0f);
    for (auto& s : ui.sections)
        if (s.locked && m.numLocks < (uint32_t) kMaxLocks)
            m.locks[m.numLocks++] = { s.start * ui.beatsPerBar, s.end * ui.beatsPerBar };
    juce::ignoreUnused (id);
    return m;
}

UiState MixBrain::getUi() const
{
    std::lock_guard<std::mutex> lk (mtx);
    UiState u = ui;
    for (auto& m : u.modules)
    {
        auto it = u.plans.find (m.id);
        if (it == u.plans.end()) { m.status = -1; continue; }
        const auto& cf = m.r.currentFix;
        int worst = 0;
        float plannedTrim = 0;
        for (auto& item : it->second) if (item.kind == FixItem::Trim || item.kind == FixItem::Makeup) plannedTrim += item.trim;
        for (auto& item : it->second)
        {
            switch (item.kind)
            {
                case FixItem::Trim: case FixItem::Makeup:
                    item.applied = std::abs (cf.trimDb - std::clamp (plannedTrim, -12.0f, 12.0f)) < 0.15f; break;
                case FixItem::MonoBelow: item.applied = std::abs (cf.monoBelowHz - item.mono) < 1.0f; break;
                case FixItem::WidthK:    item.applied = ! m.basic && std::abs (m.r.widthNow - item.width) < 0.02f; break;
                case FixItem::FlipK:     item.applied = ! m.basic && m.r.flipNow; break;
                case FixItem::DuckK:     item.applied = ! m.basic && m.r.duckOn; break;
                case FixItem::Band:
                    item.applied = false;
                    for (auto& b : cf.bands) item.applied |= bandMatches (b, item.band);
                    break;
                default: break;
            }
            if (item.kind != FixItem::None && item.kind != FixItem::Makeup && ! item.applied) worst = std::max (worst, item.status);
        }
        m.status = worst;
    }
    return u;
}

void MixBrain::setTicked (uint64_t id, int item, bool on)
{
    std::lock_guard<std::mutex> lk (mtx);
    auto it = ui.plans.find (id);
    if (it != ui.plans.end() && item >= 0 && item < (int) it->second.size())
        it->second[(size_t) item].ticked = on;
}

int MixBrain::slotFor (uint64_t id) const
{
    for (auto& m : ui.modules) if (m.id == id) return m.slot;
    return -1;
}

bool MixBrain::apply (uint64_t id, bool selectedOnly)
{
    std::lock_guard<std::mutex> lk (mtx);
    auto it = ui.plans.find (id);
    const int slot = slotFor (id);
    if (it == ui.plans.end() || slot < 0) return false;
    if (! selectedOnly) for (auto& item : it->second) if (item.kind != FixItem::None) item.ticked = true;
    FixMsg m = buildMsg (id, it->second, selectedOnly);
    std::strncpy (m.origin, targetName (target).toRawUTF8(), sizeof (m.origin) - 1);
    for (auto& mv : ui.modules)
        if (mv.id == id)
        {
            FixMsg prev;   // what the Scout has now, for Undo
            prev.fix = mv.r.currentFix;
            if (! mv.basic)
            {
                prev.width = mv.r.widthNow;
                prev.flipRight = mv.r.flipNow;
                for (int i = 0; i < kMaxEqBands; ++i) prev.adaptive[i].mode = 0;
            }
            std::strncpy (prev.origin, "Undo", sizeof (prev.origin) - 1);
            undoMsgs[id].push_back (prev);
            if (undoMsgs[id].size() > 20) undoMsgs[id].erase (undoMsgs[id].begin());
        }
    return link.sendFixMsg (slot, m) != 0;
}

int MixBrain::autoBalance()
{
    std::vector<uint64_t> ids;
    {
        std::lock_guard<std::mutex> lk (mtx);
        for (auto& [id, v] : ui.plans) ids.push_back (id);
    }
    int n = 0;
    for (auto id : ids) n += apply (id, false) ? 1 : 0;
    return n;
}

bool MixBrain::undo (uint64_t id)
{
    std::lock_guard<std::mutex> lk (mtx);
    auto it = undoMsgs.find (id);
    const int slot = slotFor (id);
    if (it == undoMsgs.end() || it->second.empty() || slot < 0) return false;
    FixMsg f = it->second.back();
    it->second.pop_back();
    return link.sendFixMsg (slot, f) != 0;
}
} // namespace woller
