# MIX Command 1.5 (WOLLER)

MIX Command goes on the **master bus**. It learns your whole track, finds the sections, and balances every bus so they stop clashing. Auto Balance gets the mix most of the way, and you fix the red spots that are left.

![MIX Command](screenshot.png)

## How to use it

1. Put **MIX Scout** last on every bus and pick each one's role.
2. Put **MIX Command** on the master and choose a **Target**: one of 11 genres, or a reference track.
3. Click **LEARN TRACK** and play the song from start to end. When you stop the transport, MIX Command finishes learning. **CAPTURE** (4/8/16 bars) is still there for a quick check.
4. Check the **arrangement strip**. Sections are found and labelled automatically (Intro, Build, Drop, Breakdown, Outro). **Drag** a boundary to move it, or **right-click** a section to rename, split, merge or **lock** it. Locked sections are never touched.
5. Read the **Stability** line: how much of the track is clean now, and predicted after the fix.
6. Click **AUTO BALANCE** to apply every bus's plan. Or click a bus tile, tick fixes, and use **APPLY SELECTED / APPLY BUS**. **UNDO** steps back.
7. Fix what's still red by hand. Each fix shows a **Do it yourself** line with the stock Ableton steps (EQ Eight, Utility, Compressor sidechain, Multiband Dynamics) or Kickstart 3, so you can learn it.

## What it does for you

- **Adaptive clash cuts.** A cut is tied to the bus it fights and follows it live. Example: the pad is cut at 300 Hz in the drop, and gets its body back in the breakdown when the bass stops.
- **Kick and bass.** It checks whether they take turns (no duck needed) or hit together. When they hit together, it uses **Smart Duck** on the learned kick pattern plus a frequency split.
- **Layered bass clean-up.** With a Sub Bass present, mid basses leave the lowest octave to it.
- **Mono as a full test.** Clashes are checked in stereo and in mono. Buses that fall apart in mono get a width fix, or a polarity flip when they nearly cancel. The **MONO** button lets you listen to the master in mono.
- **Keep loudness.** It adds back the level the fixes take out, so your limiter is hit just as hard.
- **Self-checking plan.** After building the plan, MIX Command replays every learned bar with the fixes applied. It then corrects what's still red, for up to 5 rounds, before showing you anything.

## The screen

- **Tiles:** one per Scout (light = worst fix not yet applied, `*` = fix active).
- **Arrangement strip:** sections on top, **red spots** for bars with problems. Hover over a bar for the reason, and to see whether the plan fixes it.
- **Graph:** buses (PRE/POST/BOTH), the master and the target. Clashes are shaded.
- **Zone lights:** Sub, Low, Low-mid, Mid, Presence, Air, each with a reason (clash, mono loss, or distance from the target).
- **Mix Score:** clashes 40% · tone 25% · mono 20% · level 15%. Hover for the breakdown.

## Genres

Hard Techno, Hard Bounce, Hard Groove, Acid Techno, Bass House, Tech House, **Dubstep, Riddim, Drum & Bass, Trance, Hardstyle**. These are starting values: tell me what sounds wrong and they get tuned.

## Tips

- Use **one** MIX Command per set. Keep bus faders at 0 dB.
- **Re-learn after Auto Balance** to confirm the result with the real audio.
- Smart Duck follows the learned kick pattern. Unlearned fills or live jamming aren't predicted.

## Get the Mac plugin (GitHub build)

1. In your `MixCommand` repo, click **Add file → Upload files**, drag in `Source`, `Common`, `CMakeLists.txt`, `README.md` and `screenshot.png`, and commit.
2. If the repo has no `.github/workflows/build.yml` yet, create it with **Add file → Create new file** and paste in `build.yml`.
3. Download **MixCommand-macOS** from Actions, or the zip from **Code → Releases**.
4. Quit Ableton. Replace `MIX Command.vst3` in `~/Library/Audio/Plug-Ins/VST3/`, run `xattr -cr` on it, then Option-click **Rescan**.

The window is 1100 × 840.

## Upgrading

WollerLink is now v2. Either plugin still works with the other's older version, but the full 1.5 features need both updated. Keep `Common/` identical in both repos.

Built with JUCE (AGPLv3 or JUCE's commercial licences): fine for personal use. Check JUCE's licence before selling it.
