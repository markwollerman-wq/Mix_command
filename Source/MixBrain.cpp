#include "MixBrain.h"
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

// ---------------------------------------------------------------------------
// Live
// ---------------------------------------------------------------------------
void MixBrain::tick (const float* masterBandsDb, float masterLufs, const HostInfo& host, double dt)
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
            ReportV1 r;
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
            mv.basic = r.size < sizeof (ReportV1);
            mv.newer = r.size > sizeof (ReportV1) || r.version > kProtocolVersion;
            for (int b = 0; b < kNumBands; ++b) { mv.pre[b] = powToDb (L.pre[b]); mv.post[b] = powToDb (L.post[b]); }
            mv.colourIndex = L.colourIndex;
            auto u = undoStacks.find (owner);
            mv.undoDepth = u == undoStacks.end() ? 0 : (int) u->second.size();
            mods.push_back (mv);
        }
    }
    for (auto it = live.begin(); it != live.end();)
        it = (now - it->second.lastSeenMs > 5000) ? live.erase (it) : std::next (it);
    std::sort (mods.begin(), mods.end(), [] (auto& x, auto& y) { return x.colourIndex < y.colourIndex; });

    for (int b = 0; b < kNumBands; ++b) masterSm[b] += a * (dbToPow (masterBandsDb[b]) - masterSm[b]);

    ui.modules = std::move (mods);
    for (int b = 0; b < kNumBands; ++b) ui.master[b] = powToDb (masterSm[b]);
    ui.masterLufs = masterLufs;
    ui.bpm = (float) host.bpm;
    ui.targetName = targetName (target);
    computeLive (ui);

    // capture
    if (ui.capturing)
    {
        if (capNeed <= 0)
            capNeed = ui.captureBars * host.num * (60.0 / (host.bpm > 1 ? host.bpm : 120.0)) * (4.0 / std::max (1, host.den));
        if (masterLufs > -60.0f)
        {
            capElapsed += dt;
            for (auto& m : ui.modules)
            {
                if (m.silent) continue;
                auto& c = capAcc[m.id];
                c.m.id = m.id; c.m.role = m.r.roleId; c.m.name = juce::String (juce::CharPointer_UTF8 (m.r.name), 32);
                for (int b = 0; b < kNumBands; ++b) { c.pre[b] += dbToPow (m.r.preBands[b]); c.post[b] += dbToPow (m.r.postBands[b]); }
                c.lp += dbToPow (m.r.lufsPre); c.lq += dbToPow (m.r.lufsPost); c.w += m.r.widthSub; ++c.n;
            }
            for (int b = 0; b < kNumBands; ++b) capMaster[b] += dbToPow (masterBandsDb[b]);
            ++capMasterN;
        }
        ui.captureSeconds = (float) capElapsed;
        ui.captureProgress = (float) std::min (1.0, capElapsed / std::max (0.5, capNeed));
        if (capElapsed >= capNeed) finishCapture();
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
        const float sep = gp.sep[zoneOfBand (b)];
        for (size_t x = 0; x < act.size(); ++x)
            for (size_t y = x + 1; y < act.size(); ++y)
            {
                const float wm = u.modules[(size_t) act[x]].post[b], wn = u.modules[(size_t) act[y]].post[b];
                if (wm < tdb - 9.0f || wn < tdb - 9.0f) continue;
                const float sev = std::clamp ((sep - std::abs (wm - wn)) / sep, 0.0f, 1.0f);
                if (sev > u.bandClash[b]) { u.bandClash[b] = sev; u.clashA[b] = act[x]; u.clashB[b] = act[y]; }
            }
        clashSum += u.bandClash[b];
    }

    float tgt[kNumBands], mnorm[kNumBands];
    targetShape (target, tgt);
    normaliseCurve (u.master, mnorm);
    double mmean = 0; for (int b = 3; b <= 27; ++b) mmean += u.master[b]; mmean /= 25.0;
    for (int b = 0; b < kNumBands; ++b) u.target[b] = tgt[b] + (float) mmean;
    u.hasSignal = u.masterLufs > -60.0f;

    double devAbs = 0;
    for (int z = 0; z < kNumZones; ++z) { u.zoneDev[z] = 0; u.zoneClash[z] = 0; }
    int zn[kNumZones] {};
    for (int b = 1; b <= 29; ++b)
    {
        const int z = zoneOfBand (b);
        const float d = u.hasSignal ? mnorm[b] - tgt[b] : 0.0f;
        u.zoneDev[z] += d; ++zn[z];
        u.zoneClash[z] = std::max (u.zoneClash[z], u.bandClash[b]);
        if (b >= 2 && b <= 28) devAbs += std::abs (d);
    }
    for (int z = 0; z < kNumZones; ++z)
    {
        u.zoneDev[z] /= std::max (1, zn[z]);
        const float c = u.zoneClash[z], d = std::abs (u.zoneDev[z]);
        u.zoneStatus[z] = ! u.hasSignal ? -1 : (c >= 0.5f || d >= 4.5f) ? 2 : (c >= 0.2f || d >= 2.5f) ? 1 : 0;
    }

    u.scoreMask = sigBands ? (float) (100.0 * (1.0 - clashSum / sigBands)) : 100.0f;
    u.scoreTone = u.hasSignal ? (float) (100.0 * std::clamp (1.0 - (devAbs / 27.0) / 8.0, 0.0, 1.0)) : 100.0f;

    // levels vs the anchor (Kick, else Drum Bus, else loudest)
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
    u.score = 0.5f * u.scoreMask + 0.3f * u.scoreTone + 0.2f * u.scoreLevel;
}

// ---------------------------------------------------------------------------
// Capture
// ---------------------------------------------------------------------------
void MixBrain::startCapture (int bars)
{
    std::lock_guard<std::mutex> lk (mtx);
    capAcc.clear();
    std::fill (std::begin (capMaster), std::end (capMaster), 0.0);
    capMasterN = 0; capElapsed = 0; capNeed = 0;
    ui.captureBars = std::max (1, bars);
    ui.capturing = true; ui.captureProgress = 0; ui.captureSeconds = 0;
}

void MixBrain::cancelCapture()
{
    std::lock_guard<std::mutex> lk (mtx);
    ui.capturing = false;
}

void MixBrain::finishCapture()
{
    ui.capturing = false;
    lastCapture.clear();
    for (auto& [id, c] : capAcc)
    {
        if (c.n < 3) continue;
        CapModule m = c.m;
        for (int b = 0; b < kNumBands; ++b) { m.pre[b] = powToDb (c.pre[b] / c.n); m.post[b] = powToDb (c.post[b] / c.n); }
        m.lufsPre = powToDb (c.lp / c.n); m.lufsPost = powToDb (c.lq / c.n); m.widthSub = (float) (c.w / c.n);
        lastCapture.push_back (m);
    }
    for (int b = 0; b < kNumBands; ++b) lastCaptureMaster[b] = capMasterN ? powToDb (capMaster[b] / capMasterN) : -100.0f;
    ui.hasCapture = true;
    ui.captureInfo = "Captured " + juce::String (ui.captureBars) + " bars (" + juce::String (capElapsed, 1) + " s) - "
                   + juce::String ((int) lastCapture.size()) + " buses";
    regenerate();
}

void MixBrain::regenerate()
{
    if (! ui.hasCapture) return;
    ui.plans = generatePlans (lastCapture, lastCaptureMaster, target);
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
// UI + apply
// ---------------------------------------------------------------------------
static bool bandMatches (const EqBand& a, const EqBand& b)
{
    if (! a.on || ! b.on || a.type != b.type) return false;
    if (std::abs (std::log (a.freqHz / b.freqHz)) > 0.03f) return false;
    const bool gainType = a.type == EqBell || a.type == EqLowShelf || a.type == EqHighShelf;
    return ! gainType || std::abs (a.gainDb - b.gainDb) < 0.3f;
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
        for (auto& item : it->second)
        {
            switch (item.kind)
            {
                case FixItem::Trim: item.applied = std::abs (cf.trimDb - item.trim) < 0.1f; break;
                case FixItem::MonoBelow: item.applied = std::abs (cf.monoBelowHz - item.mono) < 1.0f; break;
                case FixItem::Band:
                    item.applied = false;
                    for (auto& b : cf.bands) item.applied |= bandMatches (b, item.band);
                    break;
                default: break;
            }
            if (item.kind != FixItem::None && ! item.applied) worst = std::max (worst, item.status);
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
    FixData f;
    int nb = 0;
    for (auto& item : it->second)
    {
        if (item.kind == FixItem::None || (selectedOnly && ! item.ticked)) continue;
        if (! selectedOnly) item.ticked = true;
        if (item.kind == FixItem::Trim) f.trimDb = item.trim;
        else if (item.kind == FixItem::MonoBelow) f.monoBelowHz = item.mono;
        else if (item.kind == FixItem::Band && nb < kMaxEqBands) f.bands[nb++] = item.band;
    }
    for (auto& m : ui.modules)
        if (m.id == id) undoStacks[id].push_back (m.r.currentFix);
    if (undoStacks[id].size() > 20) undoStacks[id].erase (undoStacks[id].begin());
    return link.sendFix (slot, f, targetName (target).toRawUTF8()) != 0;
}

bool MixBrain::undo (uint64_t id)
{
    std::lock_guard<std::mutex> lk (mtx);
    auto it = undoStacks.find (id);
    const int slot = slotFor (id);
    if (it == undoStacks.end() || it->second.empty() || slot < 0) return false;
    const FixData f = it->second.back();
    it->second.pop_back();
    return link.sendFix (slot, f, "Undo") != 0;
}

// ---------------------------------------------------------------------------
// The fix generator
// ---------------------------------------------------------------------------
namespace
{
struct Proposal
{
    float f, cut, q, sev; int zone; float flo, fhi;
    std::set<int> winners;
    int cat;
};

float levelOf (const float* bandsDb)
{
    double s = 0;
    for (int b = 0; b < kNumBands; ++b) s += dbToPow (bandsDb[b]);
    return powToDb (s);
}

float qForOctaves (float oct)
{
    const float r = std::pow (2.0f, oct);
    return std::clamp (std::sqrt (r) / (r - 1.0f), 0.6f, 4.0f);
}
} // namespace

std::map<uint64_t, std::vector<FixItem>> MixBrain::generatePlans (const std::vector<CapModule>& mods, const float* masterDb,
                                                                  const TargetSpec& spec)
{
    std::map<uint64_t, std::vector<FixItem>> out;
    const int M = (int) mods.size();
    if (M == 0) return out;
    const auto& gp = genre (spec.genre);
    const juce::String tname = targetName (spec);
    float tgt[kNumBands];
    targetShape (spec, tgt);

    std::vector<std::vector<float>> W ((size_t) M, std::vector<float> (kNumBands));
    std::vector<std::vector<FixItem>> items ((size_t) M);
    std::vector<float> lmax ((size_t) M, -200.0f);
    for (int m = 0; m < M; ++m)
        for (int b = 0; b < kNumBands; ++b)
        {
            W[(size_t) m][(size_t) b] = mods[(size_t) m].pre[b];
            if (b >= 1 && b <= 29) lmax[(size_t) m] = std::max (lmax[(size_t) m], mods[(size_t) m].pre[b]);
        }
    auto applyBand = [&] (int m, const EqBand& eb) { for (int b = 0; b < kNumBands; ++b) W[(size_t) m][(size_t) b] += bandResponseDb (eb, fc()[b]); };
    auto roleName = [&] (int m) { return juce::String (roleInfo (mods[(size_t) m].role).name); };
    auto nameOf = [&] (int m) { return mods[(size_t) m].name.isNotEmpty() ? mods[(size_t) m].name : roleName (m); };

    // A. Clean-up low cuts the role doesn't need
    for (int m = 0; m < M; ++m)
    {
        const float H = roleInfo (mods[(size_t) m].role).lowCutHz;
        if (H <= 0) continue;
        float lowE = -200;
        for (int b = 0; b < kNumBands && fc()[b] < H * 0.8f; ++b) lowE = std::max (lowE, mods[(size_t) m].pre[b]);
        if (lowE <= lmax[(size_t) m] - 30.0f) continue;
        FixItem it;
        it.cat = FixItem::Cleanup; it.kind = FixItem::Band;
        it.status = lowE > lmax[(size_t) m] - 15.0f ? 2 : 1;
        it.band.type = EqLowCut; it.band.on = 1; it.band.freqHz = H; it.band.q = 0.707f;
        it.text = "Low energy below " + fmtHz (H) + " isn't needed on a " + roleName (m) + " bus - low cut at " + fmtHz (H);
        it.weight = 8.0f + (lowE - (lmax[(size_t) m] - 30.0f)) / 5.0f;
        items[(size_t) m].push_back (it);
        applyBand (m, it.band);
    }

    // B. Wide low end -> mono
    for (int m = 0; m < M; ++m)
    {
        float lowMax = -200;
        for (int b = 0; b <= 8; ++b) lowMax = std::max (lowMax, W[(size_t) m][(size_t) b]);
        const float w = mods[(size_t) m].widthSub;
        if (lowMax < lmax[(size_t) m] - 20.0f || w <= 0.12f) continue;
        FixItem it;
        it.cat = FixItem::Mono; it.kind = FixItem::MonoBelow;
        it.status = w > 0.3f ? 2 : 1;
        it.mono = gp.monoHz;
        it.text = "Low end is wide (" + juce::String (juce::roundToInt (w * 100)) + "% side) - mono below " + fmtHz (gp.monoHz)
                + " so it hits on club systems";
        it.weight = 6.0f + w * 10.0f;
        items[(size_t) m].push_back (it);
    }

    // C. Level balance vs the anchor (first, so clash cuts are worked out on balanced levels)
    int anchor = -1;
    for (int m = 0; m < M && anchor < 0; ++m) if (mods[(size_t) m].role == RoleKick) anchor = m;
    for (int m = 0; m < M && anchor < 0; ++m) if (mods[(size_t) m].role == RoleDrumBus) anchor = m;
    auto delta = [&] (int m) { return levelOf (W[(size_t) m].data()) - levelOf (mods[(size_t) m].pre); };
    if (anchor >= 0)
    {
        const float la = mods[(size_t) anchor].lufsPre + delta (anchor);
        for (int m = 0; m < M; ++m)
        {
            if (m == anchor)
            {
                FixItem it; it.cat = FixItem::Info; it.status = 0;
                it.text = "Level anchor: the other buses are balanced against this one";
                items[(size_t) m].push_back (it);
                continue;
            }
            const float actual = mods[(size_t) m].lufsPre + delta (m) - la;
            const float tl = roleLevel (gp, mods[(size_t) m].role) - roleLevel (gp, mods[(size_t) anchor].role);
            const float d = actual - tl;
            FixItem it;
            if (std::abs (d) > 1.5f)
            {
                it.cat = FixItem::Level; it.kind = FixItem::Trim;
                it.status = std::abs (d) > 4.0f ? 2 : 1;
                it.trim = std::clamp (-d, -12.0f, 12.0f);
                it.text = "Level: " + juce::String (std::abs (d), 1) + " dB too " + (d > 0 ? "loud" : "quiet") + " vs "
                        + nameOf (anchor) + " for " + tname + " - trim " + fmtDb (it.trim, true);
                it.weight = 5.0f + std::abs (d);
                for (auto& v : W[(size_t) m]) v += it.trim;
            }
            else
            {
                it.cat = FixItem::Info; it.status = 0;
                it.text = "Level vs " + nameOf (anchor) + " OK (" + fmtDb (d, true) + ")";
            }
            items[(size_t) m].push_back (it);
        }
    }
    else
        for (int m = 0; m < M; ++m)
        {
            FixItem it; it.cat = FixItem::Info; it.status = 0;
            it.text = "Add a MIX Scout set to Kick (or Drum Bus) to balance levels";
            items[(size_t) m].push_back (it);
        }

    // D. Masking: who owns each clashing band, who makes room
    double T[kNumBands] {}; float maxT = -200;
    for (int b = 1; b <= 29; ++b)
    {
        for (int m = 0; m < M; ++m) T[b] += dbToPow (W[(size_t) m][(size_t) b]);
        maxT = std::max (maxT, powToDb (T[b]));
    }
    struct Hit { int loser, winner, b; float cut, sev; };
    std::vector<Hit> hits;
    for (int b = 1; b <= 29; ++b)
    {
        const float tdb = powToDb (T[b]);
        if (tdb < maxT - 35.0f || tdb < -80.0f) continue;
        const int z = zoneOfBand (b);
        float sep = gp.sep[z];
        if (gp.resonanceOK && (z == 2 || z == 3)) sep *= 0.85f;
        for (int m = 0; m < M; ++m)
            for (int n = m + 1; n < M; ++n)
            {
                const float wm = W[(size_t) m][(size_t) b], wn = W[(size_t) n][(size_t) b];
                if (wm < tdb - 9.0f || wn < tdb - 9.0f) continue;
                const float diff = std::abs (wm - wn);
                if (diff >= sep) continue;
                const float om = ownership (gp, mods[(size_t) m].role, z), on = ownership (gp, mods[(size_t) n].role, z);
                const int win = om > on ? m : (on > om ? n : (wm >= wn ? m : n));
                const int los = win == m ? n : m;
                const float cut = std::clamp (sep - (W[(size_t) win][(size_t) b] - W[(size_t) los][(size_t) b]), 1.0f, 9.0f);
                hits.push_back ({ los, win, b, cut, (sep - diff) / sep });
            }
    }
    std::sort (hits.begin(), hits.end(), [] (const Hit& x, const Hit& y)
               { return std::tie (x.loser, x.winner, x.b) < std::tie (y.loser, y.winner, y.b); });

    std::vector<std::vector<Proposal>> props ((size_t) M);
    std::vector<std::vector<Proposal>> wins ((size_t) M);   // for winner info lines
    for (size_t i = 0; i < hits.size();)
    {
        size_t j = i;
        float cut = 0, sev = 0; double logf = 0, wsum = 0;
        while (j < hits.size() && hits[j].loser == hits[i].loser && hits[j].winner == hits[i].winner
               && (j == i || hits[j].b - hits[j - 1].b <= 1))
        {
            cut = std::max (cut, hits[j].cut); sev = std::max (sev, hits[j].sev);
            logf += std::log (fc()[hits[j].b]) * hits[j].cut; wsum += hits[j].cut;
            ++j;
        }
        const int b0 = hits[i].b, b1 = hits[j - 1].b;
        Proposal p;
        p.f = (float) std::exp (logf / wsum); p.cut = cut; p.sev = sev;
        p.q = qForOctaves ((b1 - b0 + 1) / 3.0f);
        p.zone = zoneOfBand ((b0 + b1) / 2);
        p.flo = fc()[b0] * std::pow (2.0f, -1.0f / 6.0f); p.fhi = fc()[b1] * std::pow (2.0f, 1.0f / 6.0f);
        p.winners.insert (hits[i].winner);
        p.cat = FixItem::Clash;
        // merge with a nearby proposal on the same bus
        bool merged = false;
        for (auto& q : props[(size_t) hits[i].loser])
            if (std::abs (std::log (q.f / p.f)) < std::log (1.26f))
            {
                q.f = std::sqrt (q.f * p.f); q.cut = std::max (q.cut, p.cut); q.q = std::min (q.q, p.q);
                q.sev = std::max (q.sev, p.sev); q.flo = std::min (q.flo, p.flo); q.fhi = std::max (q.fhi, p.fhi);
                q.winners.insert (p.winners.begin(), p.winners.end());
                merged = true; break;
            }
        if (! merged) props[(size_t) hits[i].loser].push_back (p);
        Proposal w = p; w.winners = { hits[i].loser };
        wins[(size_t) hits[i].winner].push_back (w);
        i = j;
    }
    for (int m = 0; m < M; ++m)
    {
        for (auto& p : props[(size_t) m])
        {
            juce::StringArray names;
            bool lowPair = roleInfo (mods[(size_t) m].role).family == FamLowEnd;
            for (int w : p.winners) { names.add (nameOf (w)); lowPair &= roleInfo (mods[(size_t) w].role).family == FamLowEnd; }
            FixItem it;
            it.cat = FixItem::Clash; it.kind = FixItem::Band;
            it.status = p.sev >= 0.5f ? 2 : 1;
            it.band.type = EqBell; it.band.on = 1; it.band.freqHz = p.f; it.band.gainDb = -p.cut; it.band.q = p.q;
            it.text = "Clashes with " + names.joinIntoString (", ") + " at " + fmtHz (p.flo) + "-" + fmtHz (p.fhi) + " ("
                    + zoneName (p.zone) + ") - cut " + juce::String (p.cut, 1) + " dB at " + fmtHz (p.f);
            if (lowPair && p.zone <= 1) it.text << " (Phase 2 Smart Duck can do this only on hits)";
            it.weight = 20.0f + p.sev * 10.0f + p.cut;
            items[(size_t) m].push_back (it);
            applyBand (m, it.band);
        }
        // winners: one info line per loser
        std::map<int, Proposal> byLoser;
        for (auto& w : wins[(size_t) m]) if (! byLoser.count (*w.winners.begin())) byLoser[*w.winners.begin()] = w;
        for (auto& [los, w] : byLoser)
        {
            FixItem it;
            it.cat = FixItem::Info; it.status = 0;
            it.text = "Keeps " + juce::String (zoneName (w.zone)) + " around " + fmtHz (w.f) + " - " + nameOf (los) + " makes room";
            items[(size_t) m].push_back (it);
        }
    }

    // E. Tone of the predicted master vs the target
    double postSum[kNumBands] {};
    for (int m = 0; m < M; ++m) for (int b = 0; b < kNumBands; ++b) postSum[b] += dbToPow (mods[(size_t) m].post[b]);
    float P[kNumBands], Pn[kNumBands];
    for (int b = 0; b < kNumBands; ++b)
    {
        double s = 0;
        for (int m = 0; m < M; ++m) s += dbToPow (W[(size_t) m][(size_t) b]);
        const double unacc = masterDb ? std::max (0.0, (double) dbToPow (masterDb[b]) - postSum[b]) : 0.0;
        P[b] = powToDb (s + (unacc > 0.1 * postSum[b] ? unacc : 0.0));
    }
    normaliseCurve (P, Pn);
    for (int z = 1; z < kNumZones; ++z)
    {
        double dsum = 0; int n = 0, peak = -1; float peakDev = -100, lowDev = 100; int low = -1;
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
        const float f = fc()[b];
        bool nearCut = false;
        for (auto& it : items[(size_t) pick])
            if (it.kind == FixItem::Band && std::abs (std::log (it.band.freqHz / f)) < std::log (1.6f)) nearCut = true;
        if (nearCut) continue;
        FixItem it;
        it.cat = FixItem::Tone; it.kind = FixItem::Band;
        it.band.type = EqBell; it.band.on = 1; it.band.freqHz = f;
        it.band.q = tooMuch ? (z == 1 ? 0.8f : 1.0f) : 0.9f;
        if (tooMuch)
        {
            const float cut = std::min (zd - 1.0f, 6.0f);
            it.band.gainDb = -cut;
            it.status = zd > 6.0f ? 2 : 1;
            it.text = juce::String (zoneName (z)) + " is " + juce::String (zd, 1) + " dB above the " + tname + " curve (this bus adds most) - cut "
                    + juce::String (cut, 1) + " dB at " + fmtHz (f);
        }
        else
        {
            const float boost = std::min (-zd - 1.0f, 4.0f);
            it.band.gainDb = boost;
            it.status = 1;
            it.text = juce::String (zoneName (z)) + " is " + juce::String (-zd, 1) + " dB below the " + tname + " curve - boost "
                    + juce::String (boost, 1) + " dB at " + fmtHz (f) + " here";
        }
        it.weight = 4.0f + std::abs (zd);
        items[(size_t) pick].push_back (it);
    }

    // F. Band budget (6 per Scout), ordering, defaults
    for (int m = 0; m < M; ++m)
    {
        auto& v = items[(size_t) m];
        std::vector<size_t> bandIdx;
        for (size_t i = 0; i < v.size(); ++i) if (v[i].kind == FixItem::Band) bandIdx.push_back (i);
        std::sort (bandIdx.begin(), bandIdx.end(), [&] (size_t x, size_t y) { return v[x].weight > v[y].weight; });
        for (size_t k = kMaxEqBands; k < bandIdx.size(); ++k)
        {
            auto& it = v[bandIdx[k]];
            it.kind = FixItem::None; it.cat = FixItem::Info;
            it.text = "(Skipped, 6-band limit) " + it.text;
        }
        std::stable_sort (v.begin(), v.end(), [] (const FixItem& x, const FixItem& y)
                          { return x.cat != y.cat ? x.cat < y.cat : x.status > y.status; });
        bool anyIssue = false;
        for (auto& it : v) { it.ticked = it.kind != FixItem::None && it.status >= 1; anyIssue |= it.kind != FixItem::None; }
        if (! anyIssue)
        {
            FixItem it; it.cat = FixItem::Info; it.status = 0;
            it.text = "No clashes or problems found for " + tname;
            v.insert (v.begin(), it);
        }
        out[mods[(size_t) m].id] = v;
    }
    return out;
}
} // namespace woller
