# MIX Command (WOLLER)

MIX Command goes on the **master bus**. It collects every **MIX Scout**, shows where your buses clash, scores the mix, and sends fixes back to the Scouts with one click, so the mix comes out clean.

![MIX Command](screenshot.png)

## How to use it

1. Put **MIX Scout** last on every bus and pick each one's role. Each bus appears as a tile.
2. Put **MIX Command** on the master and choose a **Target**: Hard Techno, Hard Bounce, Hard Groove, Acid Techno, Bass House, Tech House, or **Reference track**.
3. **Loop your drop** and click **CAPTURE 8 BARS** (4 and 16 bars are also available). Keep it playing until it finishes.
4. **Click a tile** to see that bus's fix list. Clash fixes come first, then clean-up, mono, level and tone.
5. Tick the fixes you want and click **APPLY SELECTED**, or click **APPLY ALL**. The Scout applies the fix. **UNDO** steps back.
6. Watch the graph and the zone lights update as the fixed audio plays.

## The screen

- **Tiles:** one per Scout. The light shows the worst fix not yet applied (red / yellow / green, grey before a capture). `*` = a fix is active. A greyed tile is silent.
- **Spectral graph:** one curve per bus (PRE / POST / BOTH), the master (white) and the target (dashed). **Shaded areas** are where two buses clash: yellow is some overlap, red is a clash.
- **Zone lights:** Sub, Low, Low-mid, Mid, Presence, Air, each with the reason (clash, overlap, or how far it is from the target).
- **Mix Score:** clashes 50%, tonal match 30%, level balance 20%. Hover for the breakdown.

## How fixes are worked out

From the captured section, using each bus's sound **before** its current fix (so a new capture gives a complete fresh fix):

1. **Clean-up:** low cuts a role doesn't need (e.g. Screech below 200 Hz).
2. **Mono:** a wide low end gets mono-below 100 Hz (120 Hz for Bass House and Tech House).
3. **Levels:** each role against the Kick (or the Drum Bus), using the genre's balance.
4. **Clashes:** where two buses fight in the same band, the role that owns that zone keeps it, and the other gets a cut just big enough to separate them. In Hard Techno the kick owns the low end. In Bass House and Tech House the sub bass owns the lowest octave.
5. **Tone:** if a zone of the predicted master is far from the target, the bus adding most to it gets a gentle cut or boost.

Each Scout has 6 EQ bands. The most important fixes win, and the rest are listed as skipped.

## Reference track

Choose **Reference track**, click **LOAD REFERENCE** (WAV, AIFF, MP3 or FLAC) and pick which genre the bus levels should come from. The loudest 30 s of the reference becomes the tonal target. **A/B REF** plays the reference at matched loudness, so you can switch by ear. The file path is saved with the set.

## Tips

- Use **one** MIX Command per set.
- Keep bus faders at 0 dB and use the Scouts' trim instead. Scouts hear the bus before its fader.
- The genre curves and thresholds are starting values. Tell me what sounds wrong and they get tuned.

## Get the Mac plugin (GitHub build)

1. Create a new **private** repo, for example `MixCommand`.
2. Click **uploading an existing file** and drag in `Source`, `Common`, `CMakeLists.txt`, `README.md` and `screenshot.png`. Commit.
3. Click **Add file → Create new file**, name it `.github/workflows/build.yml`, paste in the contents of `build.yml` and commit.
4. Wait for the green check under **Actions** (about 10–15 minutes). Download **MixCommand-macOS**, or get the zip from **Code → Releases**.
5. Unzip twice and move `MIX Command.vst3` into `~/Library/Audio/Plug-Ins/VST3/`, then run:
   ```
   xattr -cr ~/Library/Audio/Plug-Ins/VST3/"MIX Command.vst3"
   ```
6. Quit and reopen Ableton, then **Option-click Rescan**. It appears under **Plug-Ins → WOLLER → MIX Command**.

## Upgrading

MIX Command and MIX Scout talk through **WollerLink v1** (`Common/WollerLink.h`). Either one can be updated without the other. Keep `Common/` identical in both repos.

## Phase 2 ideas

Smart Duck (frequency-specific ducking on each kick hit), Vocal pocket, a per-fix Static/Live switch, Learn from my mix, and separate fixes for drop and breakdown.

Built with JUCE (AGPLv3 or JUCE's commercial licences): fine for personal use. Check JUCE's licence before selling it.
