![](docs/images/panel.png)

# Deeko

A 1970s-style rhythm machine for Windows and Linux, as a standalone app and a VST3 instrument. It is inspired by the **Eko ComputerRhythm**, the punched-card drum machine built in Recanati, Italy, in the 1970s. The twelve voices, the noise generator and the clock are circuit simulations built from the original's service-manual schematics, and the step sequencer copies its TTL logic gate for gate. The voices were tuned by ear against recordings of a real unit.

The original is programmed on a grid of lit step buttons or with punched cards. Deeko keeps the grid, gives each of the twelve sounds its own row, and replaces the card reader with sixteen pattern memories. It adds MIDI, DAW sync and separate outputs.

## Features

- **Twelve voices:** bass drum, two timbales (conga and low bongo), two blocks (high bongo and wood block), clave, triangle, hi-hat, snare, two cymbals and the rolling drum (a multi-hit snare roll). They are simulations of the original's circuits: the bridged-T drums, the shared noise generator behind the snare and metals, and the roll's own timer.
- **The original sequencer:** a 12 x 16 grid of step keys, a CANCEL per row and GENERAL CANCEL, HOLD, and the seven time signatures (16, 15, 12, 10, 9, 6 or 5 steps a bar). The clock, the counter and the step memory run as the original's logic does.
- **Sixteen patterns:** pick one while playing and it changes at the end of the bar. COPY duplicates a pattern. Everything is saved with the DAW project.
- **MIDI in:** play any voice from a keyboard or a DAW's piano roll. All twelve fit in one octave. Program change picks a pattern.
- **DAW sync:** the sequencer can follow the host's tempo, transport and loops, or be switched off so Deeko is just a sound module.
- **Separate outputs:** each of the twelve voices can go to its own mixer track.

## Using it

### The grid

| Control | What it does |
| --- | --- |
| Step keys | Click to set a step, click again to clear it. Set steps light up white as they play. |
| INSTRUMENT | Turns a row's sound on or off. An off sound is silent and ignores MIDI. |
| LEVEL | The row's volume. |
| OUTPUT | MAIN (the main mix) or OWN (the sound's own output). See [Outputs](#outputs). |
| CANCEL | Clears that row. GENERAL CANCEL clears every row. |

### Controls

| Control | What it does |
| --- | --- |
| SPEED | 39–325 BPM, counted in sixteenth notes. The panel shows the BPM. Dimmed when the DAW sets the tempo. |
| VOLUME | Output level. |
| START / STOP | Start and stop the sequencer. **Space** = START and **Return** = STOP when the panel has the keyboard focus. |
| HOLD | Holds every step on at once, as the original's switch does: each row with steps strikes once, and the whole pattern lights up. |
| TIME SIGNATURE | How many steps make a bar: x16, x15, x12, x10, x9, x6 or x5. |
| SEQUENCER | INT, HOST or OFF. See [In a DAW](#in-a-daw). |
| PATTERN 1–16 | Picks a pattern. While playing, the new one blinks and takes over at the end of the bar. |
| COPY | Click COPY, then a pattern number: the playing pattern is copied onto it. |

Your patterns are saved with the DAW project. The standalone app keeps them between sessions.

## In a DAW

### SEQUENCER switch

| Mode | Behaviour |
| --- | --- |
| **INT** | Runs on its own SPEED knob. START/STOP (or Space/Return) start and stop it. |
| **HOST** (default) | Follows the DAW. It plays when the transport plays, on the DAW's tempo, one step per sixteenth note, lined up with the song position. Loops are followed. With x12 a bar is 12 sixteenths, so the pattern fits a 3/4 bar. In the standalone app there's no DAW, so HOST runs like INT. |
| **OFF** | The built-in sequencer never runs. Deeko only plays MIDI notes, for example from your DAW's own step sequencer. |

The grid still edits patterns in all three.

### MIDI notes in

All twelve voices sit on one octave. Each is on the nearest General MIDI drum note, so the bass drum, snare and hi-hat line up with a standard drum map.

| Note number | Name (middle C = C3, most DAWs) | Name in FL Studio (middle C = C5) | Voice |
| --- | --- | --- | --- |
| 36 | C1 | C3 | Bass drum |
| 37 | C#1 | C#3 | Clave |
| 38 | D1 | D3 | Snare |
| 39 | D#1 | D#3 | Block 2 |
| 40 | E1 | E3 | Rolling drum |
| 41 | F1 | F3 | Timbale 1 |
| 42 | F#1 | F#3 | Hi-hat |
| 43 | G1 | G3 | Timbale 2 |
| 44 | G#1 | G#3 | Triangle |
| 45 | A1 | A3 | Block 1 |
| 46 | A#1 | A#3 | Cymbal 2 |
| 47 | B1 | B3 | Cymbal 1 |

MIDI notes play on any channel. Other notes are ignored. The original has no velocity, so neither does Deeko: every hit is the same strength, set by the row's LEVEL. MIDI plays the voices; it doesn't write into patterns.

**Program change** 0–15 picks pattern 1–16, the same as clicking it on the panel. In a VST3 host the sixteen patterns also appear as the plugin's programs.

### Outputs

Deeko has a stereo main output plus twelve extra stereo outputs, one per voice, named after it. Set a voice to OWN and it leaves the main mix and plays on its own output, still shaped by its LEVEL and VOLUME. Enable the extra outputs in your DAW and route each one to a mixer track. If the DAW hasn't enabled a voice's output, that voice stays in the main mix, so nothing goes silent. OWN is the default, so a fresh Deeko plays everything in the main mix until you enable outputs.

Each output has a peak limiter just under -1 dBFS, so busy patterns don't clip. It adds 1.5 ms of latency, which Deeko reports to the DAW for compensation.

## Known limits

The voices, the clock and the sequencer logic are full circuit simulations, and they are heavy. On the development PC (48 kHz, 512-sample buffers) the heaviest case, all twelve voices struck on every step, takes about 0.6 of a CPU core in the main mix and about 0.9 with every voice on its own output. Very small buffers (under about 128 samples) or a much slower PC may crackle on busy patterns.

## Install

### Windows

From `Deeko-<version>-win64.zip`:

- **VST3:** copy the whole `Deeko.vst3` folder to `C:\Program Files\Common Files\VST3`, then rescan plugins in your DAW.
- **Standalone:** `Deeko.exe` runs from anywhere. Pick the audio and MIDI devices under Options.

### Linux

From `Deeko-<version>-linux-x64.tar.gz`:

```
tar xzf Deeko-<version>-linux-x64.tar.gz
mkdir -p ~/.vst3
cp -r Deeko-<version>-linux-x64/Deeko.vst3 ~/.vst3/
```

- **VST3:** the copy above puts it in `~/.vst3`, where Linux DAWs look. Then rescan plugins.
- **Standalone:** `Deeko` runs from anywhere. Pick the audio (ALSA or JACK) and MIDI devices under Options.
- **Requirements:**
  - a 64-bit x86 system with glibc 2.38 or newer: Ubuntu 23.10/24.04 or later, Fedora 39 or later, Debian 13;
  - an X11 or XWayland desktop;
  - fontconfig, FreeType and ALSA, which desktop systems already have. The C++ runtime is built in.
- **Not yet tested:** the Linux build has only been tested on a virtual screen.

## Building from source

JUCE 9.0.6 is downloaded automatically on the first configure. During the build, a small tool (`gen_kernels`) writes each circuit's solver code from its netlist.

### Windows

You need Windows 10 or later, Visual Studio 2022 (or its Build Tools), CMake 3.22+ and git.

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target Deeko_Standalone Deeko_VST3
```

- The standalone app ends up in `build/Deeko_artefacts/Release/Standalone/`.
- The VST3 is also copied to `C:\Program Files\Common Files\VST3`. That needs write access to the folder, usually admin. Without it, add `-DDEFBOX_COPY_VST3=OFF` to the first command. The VST3 then stays in `build/Deeko_artefacts/Release/VST3/`.

To make a release zip, run:

```
cmake --build build --config Release --target dist
```

It builds both, then writes `dist/Deeko-<version>-win64/` and its `.zip`.

### Linux

Ubuntu 24.04 (also works in WSL 2). You need g++, CMake 3.22+, git and JUCE's Linux development packages:

```
sudo apt install build-essential cmake git libasound2-dev libjack-jackd2-dev \
    libfreetype-dev libfontconfig1-dev libx11-dev libxcomposite-dev libxcursor-dev \
    libxext-dev libxinerama-dev libxrandr-dev libxrender-dev
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release
cmake --build build-linux --target Deeko_Standalone Deeko_VST3 -j
cmake --build build-linux --target dist -j
```

- The VST3 is copied to `~/.vst3` after each build. Add `-DDEFBOX_COPY_VST3=OFF` to the first `cmake` command to skip that.
- `dist` writes `dist/Deeko-<version>-linux-x64/` and its `.tar.gz`.

## Tests

Windows:

```
cmake --build build --config Release --target engine_tests processor_smoke
build/Release/engine_tests.exe
build/processor_smoke_artefacts/Release/processor_smoke.exe
python -P tools/check_icon.py
python -P tools/check_dist.py
```

Linux (`xvfb-run` gives the smoke test a virtual screen):

```
cmake --build build-linux --target engine_tests processor_smoke -j
build-linux/engine_tests
xvfb-run -a build-linux/processor_smoke_artefacts/Release/processor_smoke
DEFBOX_BUILD=build-linux python3 tools/check_dist.py
```

- `engine_tests` covers the circuits (each voice, the clock, the trigger chains, the output stage), the sequencer's logic as the schematic wires it, the pattern memory, host sync and the MIDI map. It also pins a hash of a whole rendered pattern per platform, so any change to the sound shows up.
- `processor_smoke` runs the real plugin and panel with a fake DAW transport, writes `build/renders/panel.png` (the picture above) and prints the CPU figures.
- `check_icon.py` (Windows only) needs Pillow.
- `check_dist.py` checks the archive the `dist` target made for the platform it runs on.

## Credits and licences

- © 2026 Anthony C. Bartman. Deeko is free software under the **GNU Affero General Public License v3** (see [LICENSE](LICENSE)). It is provided without warranty. Source: https://github.com/rommix0/deeko
- Built with [JUCE](https://juce.com), used under its AGPLv3 licence.
- Panel font: **D-DIN** by Datto, under the SIL Open Font License 1.1 ([licenses/D-DIN-OFL.txt](licenses/D-DIN-OFL.txt)).
- JUCE compiles in third-party code, including zlib, HarfBuzz, SheenBidi, LunaSVG, PlutoVG, libpng, the IJG JPEG library, libwebp, FLAC, Ogg Vorbis, Opus and the VST3 SDK. Their licences and notices are in [licenses/THIRD-PARTY.txt](licenses/THIRD-PARTY.txt), which `tools/third_party_notices.py` regenerates when the JUCE version changes.

Deeko is an independent project. It is not affiliated with or endorsed by Eko. Eko and ComputerRhythm are trademarks of their respective owners.
