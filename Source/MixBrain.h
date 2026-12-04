// MixBrain: reads every MIX Scout, keeps live curves, detects clashes, scores the
// mix, captures a section and turns it into per-bus fixes. Thread-safe (one mutex);
// never touched by the audio thread.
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
    enum Cat  { Clash = 0, Cleanup, Mono, Level, Tone, Info };
    enum Kind { None = 0, Trim, Band, MonoBelow };
    int cat = Info, kind = None, status = 0;   // status 0 green, 1 yellow, 2 red
    juce::String text;
    EqBand band;
    float trim = 0, mono = 0;
    float weight = 0;
    bool ticked = false, applied = false;
};

struct ModuleView
{
    int slot = -1;
    uint64_t id = 0;
    ReportV1 r;
    bool audio = false, silent = true, basic = false, newer = false;
    float pre[kNumBands] {}, post[kNumBands] {};
    int colourIndex = 0;
    int status = -1;       // worst unapplied fix: -1 no capture yet, 0..2
    int undoDepth = 0;
};

struct HostInfo { double bpm = 120; bool playing = false; int num = 4, den = 4; };

struct TargetSpec
{
    int genre = 1;                 // index into genre()
    bool useReference = false;
    bool refReady = false;
    float refCurve[kNumBands] {};
    juce::String refName;
};

struct UiState
{
    std::vector<ModuleView> modules;
    float master[kNumBands] {}; float masterLufs = -100;
    float target[kNumBands] {};    // target shape positioned at the master's level
    float bandClash[kNumBands] {}; int clashA[kNumBands] {}, clashB[kNumBands] {};
    int zoneStatus[kNumZones] {}; float zoneClash[kNumZones] {}, zoneDev[kNumZones] {};
    bool hasSignal = false;
    float score = 100, scoreMask = 100, scoreTone = 100, scoreLevel = 100;
    bool capturing = false; float captureProgress = 0; float captureSeconds = 0; int captureBars = 8;
    bool hasCapture = false; juce::String captureInfo;
    std::map<uint64_t, std::vector<FixItem>> plans;
    juce::String targetName;
    float bpm = 0;
};

class MixBrain
{
public:
    explicit MixBrain (Link& l) : link (l) {}

    void tick (const float* masterBandsDb, float masterLufs, const HostInfo& host, double dtSeconds);
    void setTarget (const TargetSpec&);
    TargetSpec getTarget() const;
    void startCapture (int bars);
    void cancelCapture();
    UiState getUi() const;
    void setTicked (uint64_t id, int item, bool on);
    bool apply (uint64_t id, bool selectedOnly);
    bool undo (uint64_t id);

    struct CapModule
    {
        uint64_t id = 0; int role = RoleCustom; juce::String name;
        float pre[kNumBands] {}, post[kNumBands] {};
        float lufsPre = -100, lufsPost = -100, widthSub = 0;
    };
    static std::map<uint64_t, std::vector<FixItem>> generatePlans (const std::vector<CapModule>&, const float* masterDb,
                                                                   const TargetSpec&);
    static juce::String targetName (const TargetSpec&);
    static juce::String fmtHz (float f);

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
    double masterSm[kNumBands] {};
    TargetSpec target;
    UiState ui;

    // capture
    struct CapAcc
    {
        CapModule m; double pre[kNumBands] {}, post[kNumBands] {}; double lp = 0, lq = 0, w = 0; int n = 0;
    };
    std::map<uint64_t, CapAcc> capAcc;
    double capMaster[kNumBands] {}; int capMasterN = 0;
    double capNeed = 0, capElapsed = 0;
    std::vector<CapModule> lastCapture;
    float lastCaptureMaster[kNumBands] {};
    std::map<uint64_t, std::vector<FixData>> undoStacks;

    void computeLive (UiState&) const;
    void finishCapture();
    void regenerate();
    int slotFor (uint64_t id) const;
};
} // namespace woller
