# Break Mangler

This is Break Mangler. A plugin for VCV Rack It is a multi slot sampler dedicated to the creation of various breaks. And weird electronic processing of other samples and loops. I made it initially because I wanted a way to process jungle breaks in VCV Rack, but it became so much more. It was vibe-coded with AI, open code specifically. I am not a software developer and do not claim to be. If you are a user, feel free to enjoy the plugin, and if you are a developer and feel that you can contribute to the development of this plugin in a meaningful way, then feel free to submit your contributions.

An accessible 8-slot break slicer and mangler for VCV Rack, built
RackAccess-first. Each slot loads a sample (or records live audio), slices it
into 2–64 slices (equal, transient-detected, or manual), and plays slices
through per-slot pattern banks with a focused step editor — speed, pitch,
volume, pan, crossfade, reverse, and loop per slot, plus per-step slice,
pitch, volume, reverse, repeat, probability, and mute editing. Syncs to clock
with a loop-length in beats, overdub and input monitoring for recording, and
full CV modulation throughout.

## Using Break Mangler with VoiceOver and RackAccess

Tab order follows the panel: per-slot rows first, then the shared recording/
sync section, then the focused step editor, then ports.

**Per slot (1–8):** **Slot N Speed** (×0.25–×4, spoken as multiplier),
**Slot N Pitch** (−24 to +24 semitones), **Slot N Volume**, **Slot N Pan**,
**Slot N Slice Count** (2–64), **Slot N Crossfade** (percent),
**Slot N Start** / **Slot N End** (percent), **Slot N Reverse**,
**Slot N Loop**, **Slot N Link Speed/Pitch**, **Slot N Mute**, and transport
buttons **Slot N Record**, **Slot N Play**, **Slot N Stop**. **Slot N Slice
Mode** chooses Equal, Transient, or Manual slicing, with **Slot N Pattern
Length** (1–64 steps), **Slot N Bank** (1–4), and **Slot N Pattern** (1–8)
selecting the slot’s pattern bank and pattern. Matching CV inputs per slot:
Speed, Pitch, Volume, Pan, Slice Count, Start, End, Crossfade, Reverse, Loop,
Mute, Pattern Length, Bank, and Pattern.

**Recording and sync section:** **Sync to Clock** switch, **Loop Length
Beats** (1–32 beats), **Overdub**, **Input Monitoring**, **Record Threshold**
(dB), **Transient Threshold** (× multiplier, for transient slicing), and
**Clear All**. Audio In and Clock In jacks feed recording and sync. Recording
a slot captures live audio through Audio In (threshold-armed); overdub and
monitoring control how new takes layer.

**Focused step editor:** **Edit Slot**, **Edit Bank** (1–4), and
**Edit Pattern** (1–8) select what you are editing; **Edit Step** speaks the
step-in-bar and bar. For the selected step: **Step Slice Index** (0–63),
**Step Pitch** (semitones), **Step Volume** (percent), **Step Reverse**,
**Step Repeat** (1–8), **Step Probability** (percent), **Step Mute**, and the
**Apply Step Edit** button. The context menu adds step/pattern copy, paste,
clear, and randomize actions for the selected slot/bank/pattern/step.

**Loading samples:** context menu per slot — **Load sample…**, **Paste file
path from clipboard** (a file path copied in your file manager; Finder on
macOS, Explorer on Windows, copied URI/path on Linux where xclip or wl-paste
is available), and **Clear sample**. On macOS decoding uses AudioToolbox; on
Windows/Linux, WAV decoding uses the bundled dr_wav loader.

**Outputs:** **Slot 1–8 Audio**, **Mix Left** / **Mix Right**, and
**Gate Out**.

## Controls reference (per slot, ×8, unless noted)

| Control | Range | Default | Spoken value |
|---|---|---|---|
| Speed | ×0.25–×4 | ×1 | multiplier |
| Pitch | −24 to +24 st | 0 st | semitones |
| Slice Count | 2–64 | 16 | slices |
| Crossfade / Start / End | 0–100% | 0% / 0% / 100% | percent |
| Slice Mode | Equal / Transient / Manual | Equal | label |
| Pattern Length | 1–64 steps | 16 | steps |
| Bank / Pattern | 1–4 / 1–8 | 1 / 1 | numbers |
| Record Threshold (global) | −60–0 dB | −40 dB | dB |
| Transient Threshold (global) | ×1.0–×5.0 | ×1.5 | multiplier |
| Loop Length Beats (global) | 1–32 beats | 4 | beats |

## Ports

Per slot (×8): Speed CV, Pitch CV, Volume CV, Pan CV, Slice Count CV, Start
CV, End CV, Crossfade CV, Reverse CV, Loop CV, Mute CV, Pattern Length CV,
Bank CV, Pattern CV inputs; Audio output. Shared: Audio In, Clock In inputs;
Mix Left/Right and Gate Out outputs.

## Building from source

Requirements: [VCV Rack](https://vcvrack.com/) 2.x and the
[Rack SDK](https://vcvrack.com/downloads/) for your platform, plus GNU Make and a
C++11 compiler. This plugin has no extra dependencies.

```
export RACK_DIR=/path/to/Rack-SDK
make            # build plugin.dylib / plugin.dll / plugin.so
make dist       # create dist/BreakMangler-<version>-<os>-<cpu>.vcvplugin
make install    # build and install into your Rack user plugins folder
```

On Windows, build inside MSYS2 (mingw64 shell) with the Windows Rack SDK.
GitHub Actions builds all four packages (macOS x64 and ARM64, Windows x64,
Linux x64) on every push; pushing a tag such as `v2.0.0` publishes them as a
GitHub Release (the tag must match the version in `plugin.json`).

## Installation

Manual install: unzip the `.vcvplugin` package into Rack’s user plugins folder
(`Documents/Rack2/plugins-mac-arm64/` on macOS ARM64, `plugins-win-x64/` on
Windows, `plugins-lin-x64/` on Linux), then restart Rack. Or use `make install`
when building from source.

## Licence and origins

Break Mangler is free software under the **GNU General Public License v3.0 or
later** (see the `LICENSE` file). Bundled component: `src/dr_wav.h` (dr_libs
WAV loader, public domain or MIT-0), used for sample decoding on
Windows/Linux.
