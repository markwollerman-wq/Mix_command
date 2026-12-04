// MixBrain: reads every MIX Scout, keeps live curves, learns the whole track bar by
// bar, splits it into sections, and turns it into per-bus fixes that follow the
// arrangement. Thread-safe (one mutex); never touched by the audio thread.
#pragma once
#include <juce_core/juce_core.h>
#include <map>
#include <mutex>
#include <vector>
#include "Profiles.h"

namespace woller
{
struct FixItem
{
    enum Cat  { Clash = 0, Duck, Cleanup, Mono, Width, Level, Tone, Loudness, Info };
    enum Kind { None = 0, Trim, Band, MonoBelow, WidthK, DuckK, Makeup, FlipK };
    int cat = Info, kind = None, status = 0;   // status 0 green, 1 yellow, 2 red
    juce::String text, diy, where;             // where = sections it comes from
    EqBand band;
    float trim = 0, mono = 0, width = 1.0f;
    bool adaptive = false; uint64_t partnerId = 0; float refDb = 0;
    FixMsg::Duck duck;
    float weight = 0;
    bool ticked = false, applied = false;
};

struct ModuleView
{
    int slot = -1;
    uint64_t id = 0;
    Report r;
    bool audio = false, silent = true, basic = false, newer = false;
    float pre[kNumBands] {}, post[kNumBands] {};
    int colourIndex = 0;
    int status = -1;       // worst unapplied fix: -1 nothing learned yet, 0..2
    int undoDepth = 0;
};

struct SectionInfo
{
    int start = 0, end = 0;            // bar numbers, end exclusive
    juce::String label;
    bool locked = false, userLabel = false;
    int redBars = 0, redBarsPred = 0;
};

struct HostInfo { double bpm = 120; bool playing = false; int num = 4, den = 4; double ppq = 0; };

struct TargetSpec
{
    int genre = 1;
    bool useReference = false;
    bool refReady = false;
    float refCurve[kNumBands] {};
    juce::String refName;
};

struct UiState
{
    std::vector<ModuleView> modules;
    float master[kNumBands] {}; float masterLufs = -100;
    float target[kNumBands] {};
    float bandClash[kNumBands] {}; int clashA[kNumBands] {}, clashB[kNumBands] {};
    int zoneStatus[kNumZones] {}; float zoneClash[kNumZones] {}, zoneDev[kNumZones] {}, zoneMono[kNumZones] {};
    bool hasSignal = false;
    float score = 100, scoreMask = 100, scoreTone = 100, scoreLevel = 100, scoreMono = 100;
    // learning
    bool learning = false; int learnBars = 0, learnMaxBars = 0; bool quickCapture = false;
    bool hasLearn = false; juce::String learnInfo;
    std::vector<SectionInfo> sections;
    int firstBar = 0;
    std::vector<int8_t> barStatus, barPred;        // per learned bar: -1 none/locked, 0..2
    std::vector<juce::String> barIssue, barIssuePred;
    float stability = 0, stabilityPred = 0;
    double hostBeat = 0; float beatsPerBar = 4; bool hostPlaying = false;
    bool keepLoudness = true; float makeupDb = 0;
    std::map<uint64_t, std::vector<FixItem>> plans;
    juce::String targetName;
    float bpm = 0;
};

class MixBrain
{
public:
    explicit MixBrain (Link& l) : link (l) {}

    void tick (const float* masterMid, const float* masterSide, float masterLufs, const HostInfo& host, double dtSeconds);
    void setTarget (const TargetSpec&);
    TargetSpec getTarget() const;

    void startLearn (int maxBars = 0);      // 0 = whole track (until stopped)
    void stopLearn();
    void setKeepLoudness (bool);

    // section editing (indices into UiState::sections)
    void renameSection (int idx, const juce::String&);
    void splitSection (int idx, int atBar);
    void mergeWithNext (int idx);
    void moveBoundary (int idx, int newStartBar);   // moves the start of section idx
    void toggleLock (int idx);

    UiState getUi() const;
    void setTicked (uint64_t id, int item, bool on);
    bool apply (uint64_t id, bool selectedOnly);
    int  autoBalance();                     // applies every plan, returns buses fixed
    bool undo (uint64_t id);

    static juce::String targetName (const TargetSpec&);
    static juce::String fmtHz (float f);

    // ---- learned data (exposed for tests) ----
    struct BarMod
    {
        double mid[kNumBands] {}, side[kNumBands] {}, L[kNumBands] {}, R[kNumBands] {}, post[kNumBands] {};
        double lufsPre = 0, lufsPost = 0, wsub = 0;
        double step[kZones][kSteps] {};
        int n = 0; bool v2 = false;
    };
    struct BarData
    {
        std::map<uint64_t, BarMod> mods;
        double mMid[kNumBands] {}, mSide[kNumBands] {}, mLufs = 0;
        int n = 0;
    };
    struct ModInfo { int role = RoleCustom; juce::String name; int colourIndex = 0; };

private:
    Link& link;
    mutable std::mutex mtx;

    struct Live
    {
        double pre[kNumBands] {}, post[kNumBands] {};
        uint64_t lastCounter = 0, lastAudioMs = 0, lastSeenMs = 0;
        int colourIndex = 0;
        bool init = false;
    };
    std::map<uint64_t, Live> live;
    int nextColour = 0;
    double masterSm[kNumBands] {}, masterSideSm[kNumBands] {};
    TargetSpec target;
    UiState ui;

    // learning
    std::map<int, BarData> bars;
    std::map<uint64_t, ModInfo> modInfo;
    double notPlayingFor = 0;
    std::map<uint64_t, std::vector<FixData>> undoStacks;
    std::map<uint64_t, std::vector<FixMsg>> undoMsgs;

    void computeLive (UiState&) const;
    void finishLearn();
    void autoSections();
    void labelSections();
    void regenerate();
    int slotFor (uint64_t id) const;
    FixMsg buildMsg (uint64_t id, const std::vector<FixItem>& items, bool selectedOnly) const;
};
} // namespace woller
