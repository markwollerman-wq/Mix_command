// Genre target profiles for MIX Command. Starting values: tune by ear in testing.
#pragma once
#include "../Common/WollerRoles.h"
#include "../Common/WollerDSP.h"

namespace woller
{
constexpr int kNumGenres = 11;
constexpr int kNumAnchors = 11;
inline const float* anchorFreqs()
{
    static const float f[kNumAnchors] = { 20, 40, 60, 100, 250, 500, 1000, 2500, 5000, 10000, 20000 };
    return f;
}

struct RoleOffset { uint16_t role; float db; };

struct GenreProfile
{
    const char* name;
    int bpmLo, bpmHi;
    float curve[kNumAnchors];      // master tonal balance, relative dB per third-octave band
    float famOffset[5];            // role level offsets by family (Low End excludes the Kick)
    RoleOffset roleOffsets[4];
    float sep[kNumZones];          // dB of separation two buses need in a zone to not clash
    float monoHz;                  // low end mono below this
    bool resonanceOK;              // resonant peaks are part of the sound (acid)
    bool bassOwnsSub;              // sub bass keeps the lowest octave, kick sits above it
};

inline const GenreProfile& genre (int i)
{
    static const GenreProfile g[kNumGenres] = {
        { "Hard Techno", 150, 165, { -6, 0, 1, -1, -6, -10, -13, -16, -19, -24, -36 },
          { -0.5f, 0, -1, 0, 0 }, { { RoleKickTail, 1.0f }, { 0, 0 }, { 0, 0 }, { 0, 0 } },
          { 6, 6, 5, 4, 3.5f, 3 }, 100, false, false },
        { "Hard Bounce", 150, 160, { -7, -1, 0, -1, -6, -10, -12, -14, -17, -22, -34 },
          { 0, 0, 0, 0, 0 }, { { RoleScreech, 2.0f }, { RoleLead, 1.5f }, { RoleMidBass, 1.0f }, { RoleReese, 1.0f } },
          { 6, 6, 5, 4.5f, 4, 3 }, 100, false, false },
        { "Hard Groove", 145, 150, { -8, -2, -1, -2, -6, -9, -12, -14, -17, -21, -33 },
          { -0.5f, 2, -1, 0, 0 }, { { RolePerc, 2.0f }, { RoleDrumLoop, 2.0f }, { RoleHats, 1.0f }, { 0, 0 } },
          { 6, 6, 5, 3.8f, 3.5f, 3 }, 100, false, false },
        { "Acid Techno", 135, 150, { -8, -2, -1, -2, -6, -9, -11, -14, -18, -23, -35 },
          { -0.5f, 0, 0, 0, 0 }, { { RoleAcid, 2.5f }, { 0, 0 }, { 0, 0 }, { 0, 0 } },
          { 6, 6, 4.5f, 4, 3.5f, 3 }, 100, true, false },
        { "Bass House", 124, 128, { -6, 0, 0, -1, -5, -9, -12, -15, -18, -22, -34 },
          { 1, 0, -1, 0, 0 }, { { RoleMidBass, 1.5f }, { RoleReese, 2.0f }, { 0, 0 }, { 0, 0 } },
          { 6, 6, 5, 4.5f, 4, 3 }, 120, false, true },
        { "Tech House", 124, 128, { -8, -1, 0, -2, -7, -10, -13, -16, -18, -22, -34 },
          { 0, 1, -1, 0, 0 }, { { RoleHats, 1.5f }, { RolePerc, 1.5f }, { 0, 0 }, { 0, 0 } },
          { 6, 6, 5, 4.5f, 4, 3 }, 120, false, true },
        { "Dubstep", 140, 140, { -4, 1, 1, -2, -5, -8, -11, -14, -17, -22, -34 },
          { 0, 0, -2, 0, 0 }, { { RoleClap, 3.0f }, { RoleGrowl, 2.0f }, { RoleRiddimBass, 1.0f }, { RoleSubBass, 1.0f } },
          { 6, 6, 5, 4.5f, 4, 3 }, 120, false, true },
        { "Riddim", 140, 150, { -4, 1, 1, -1, -4, -7, -10, -13, -17, -22, -34 },
          { 0, -1, -3, 0, 0 }, { { RoleRiddimBass, 3.0f }, { RoleSubBass, 1.0f }, { RoleClap, 2.0f }, { 0, 0 } },
          { 6, 6, 4.5f, 4, 3.5f, 3 }, 120, false, true },
        { "Drum & Bass", 170, 175, { -6, 0, 0, -2, -6, -9, -12, -14, -17, -21, -32 },
          { 0, 1, -1, 0, 0 }, { { RoleClap, 2.0f }, { RoleReese, 1.5f }, { RoleSubBass, 1.0f }, { 0, 0 } },
          { 6, 6, 5, 4.5f, 4, 3 }, 120, false, true },
        { "Trance", 136, 140, { -9, -2, -1, -2, -6, -9, -11, -13, -15, -19, -30 },
          { -1, 0, 1, 0, 0 }, { { RoleLead, 1.5f }, { RolePad, 2.0f }, { RoleArp, 1.0f }, { 0, 0 } },
          { 6, 6, 5, 4.5f, 4, 3 }, 100, false, false },
        { "Hardstyle", 150, 155, { -6, 0, 1, -1, -5, -9, -12, -14, -16, -21, -33 },
          { -1, 0, 0, 0, 0 }, { { RoleKickTail, 2.0f }, { RoleLead, 1.5f }, { RoleScreech, 1.0f }, { 0, 0 } },
          { 6, 6, 5, 4.5f, 4, 3 }, 100, false, false },
    };
    return g[std::clamp (i, 0, kNumGenres - 1)];
}

// 31-band target curve (relative dB) by log-frequency interpolation of the anchors
inline void targetCurve (const GenreProfile& p, float* out)
{
    for (int b = 0; b < kNumBands; ++b)
    {
        const float f = bandCentres()[b];
        int k = 0;
        while (k < kNumAnchors - 2 && f > anchorFreqs()[k + 1]) ++k;
        const float t = std::clamp ((std::log (f) - std::log (anchorFreqs()[k])) / (std::log (anchorFreqs()[k + 1]) - std::log (anchorFreqs()[k])), 0.0f, 1.0f);
        out[b] = p.curve[k] + t * (p.curve[k + 1] - p.curve[k]);
    }
}

inline float roleLevel (const GenreProfile& p, int roleId)
{
    const auto& r = roleInfo (roleId);
    float lvl = r.levelVsKick;
    if (r.id != RoleKick) lvl += p.famOffset[r.family];
    for (auto& o : p.roleOffsets) if (o.role == r.id) lvl += o.db;
    return lvl;
}

inline float ownership (const GenreProfile& p, int roleId, int zone)
{
    const auto& r = roleInfo (roleId);
    float own = r.own[zone];
    if (p.bassOwnsSub && zone == 0)
    {
        if (r.id == RoleSubBass || r.id == Role808) own = 10;
        if (r.id == RoleKick) own = 9;
    }
    return own;
}

// Normalise a curve to its average over 40 Hz - 10 kHz so shapes can be compared
inline void normaliseCurve (const float* in, float* out)
{
    double s = 0; int n = 0;
    for (int b = 3; b <= 27; ++b) { s += in[b]; ++n; }
    const float m = (float) (s / n);
    for (int b = 0; b < kNumBands; ++b) out[b] = in[b] - m;
}
} // namespace woller
