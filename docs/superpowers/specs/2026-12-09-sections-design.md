# Deeko: a section per sound (design)

Status: approved by the user, 2026-12-09 ("Approve, build it"). **Built** on branch `app` (8b22f1d..5b68db9, then the
final review's fixes), **awaiting the user's try-out.** Changes piece 5 (`2026-12-09-app-design.md`) on branch
`app`, before anything ships.

## Why

The user tried to picture the app in use and asked for every sound to stand alone:
- "I think it would make more sense to keep all sounds separate."
- "That goes for the sequencer too. All sounds should have its own section. That's what I meant."

The original has six rows of 16 steps. Each row has one fader and two instrument buttons, and a row's steps trigger
whichever of its two instruments are on. So two sounds share a pattern and a level. Deeko drops that: twelve sounds,
twelve sections.

## Goals, non-goals, anti-goals

- **Goal:** each sound has its own section, with:
  - its own row of 16 steps and its own CANCEL;
  - its own fader;
  - an on/off button;
  - its own output.
- **Goal:** all twelve on their own outputs at once without crackle: under one core, busiest case.
- **Non-goal:** the original six-row mode. The user's call (2026-12-09): "Twelve rows only".
- **Anti-goal:** the sounds changing. Each voice still sounds as accepted by ear in piece 2. Only the sharing goes.

## Approaches

**Sequencer** (the user chose twelve rows only, over keeping both modes behind a switch):

| | What | Picked |
|---|---|---|
| Twelve rows only | Every sound its own row, fader and output. | **Yes** |
| Both modes | The original six shared rows behind a switch, plus twelve. | No: about twice the sequencer and panel work. |

**Separate outputs** (the user chose cheaper taps):

| | What | Cost | Picked |
|---|---|---|---|
| Cheaper taps | A voice's own output is taken before the output stage, through a linear model of it. | About 0.03 of a core per sounding voice; measured in the build. | **Yes** |
| Keep the copies | As now: a copy of the output stage per voice, with a second core or a lighter circuit to fit. | All twelve measured 1.26-1.33 of a core. | No |
| Only the default | Every voice starts separate; nothing else changes. | Crackles with all twelve. | No |

## Design

### Sequencer and triggers

- **Step memory:** twelve rows of 16 steps, one per voice, in the voice order of `Triggers.h`. It keeps the same
  SN7474 logic, now twelve rows wide. `cardWrite` takes twelve lines.
- **Trigger lines:** each voice gets its own copy of its row's trigger chain, with the parts as drawn:
  - the cell's diode-OR;
  - E-line resistors;
  - Tr501/Tr502;
  - the 1 k load.

  So `triggers.cir` has twelve chains where it had six. A chain now drives one voice instead of two. That is a
  departure from the machine, marked in the netlist (`; departure (2026-12-09, user's call): one chain per voice;
  drawn: one per pair`).
- **The chain's parts also include the step lamp driver** (R409, R909, Tr401). It loads the cell's node, so it sets E's
  level, and each chain keeps one.
- **All twelve chains go in one `triggers.cir`.** That keeps `forEachCircuit` at 16 circuits, and the fixed-point skip
  keeps the circuit cheap. The circuit has no capacitors, and the voices take the line as an ideal source, so the
  timing is exactly as before. Only Newton's last bits move.
- **Wider types:** row-line masks go to 16 bits: `rowLines`, `cardWrite`, `setRowLines`, edges. `Controls` gets
  `select[12]` and `level[12]`. `highVolts`/`lowVolts` are per voice.
- **The on/off button** is the old instrument switch, one per voice. Off means the voice isn't connected, as a
  released select is today, **and MIDI notes for it are silent too** (user's call, 2026-12-09: "Off mutes MIDI too").
  This replaces piece 5's "a hit sounds whatever the select", so the released-voice tail after a Hit goes.
- **Unchanged:** HOLD (all step lines high, so a row with set steps fires once), time signature, START/STOP/SPEED,
  HOST sync, MIDI hits, slots and program change. They now act on twelve rows.

### Levels and the output stage

- **Twelve faders.** In `output.cir` each voice gets its own level pot, behind its own mixing resistor as drawn.
- **Main's level is kept.** The designer's call is 50 k pots: two in parallel load the bus as one 25 k pot did.
  - At full travel a wiper sits on the bus, so the network is the old one and Main nulls against before.
  - With faders partway, levels shift a little against the old shared pot. The builder check's nodal sum at 0.5 gives
    -0.7 to +0.8 dB. Nothing saved depends on it.
- **The 0.74 output scale stays.** The builder re-measures all twelve at once and reports it.

### Separate outputs (taps)

- **A tap:** an OWN voice's output is its output minus its rest value, through a linear model of the stage, then its
  own resampler.
  - The model's gain is the small-signal gain from that voice to Main's output: its mixing resistor and pot, the
    bus loading, Tr634 at its DC point, and VOLUME and its load.
  - C669 and C640 become one-pole high-passes at their corners. C669's corner is near 35 Hz, under the bass drum's
    77 Hz, so the corners matter. They move with the faders and VOLUME too.
  - The gain and corners come from a closed-form nodal solve with Tr634's gm from its DC point. They are recomputed
    without allocation when a fader or VOLUME moves, and tested against a probe of the real stage.
  - The tap carries Tr634's inversion, so a tap and Main are in phase.
  - SNARE's and ROLLING DRUM's second outputs (R651, R743) each get their own gain, summed into the voice's tap.
- **The voice leaves Main**, as now.
- **The per-voice copies of the output stage go** (`Solo::stage`). Kept: the resampler, the quiet skip and `restartAt`.
- **What a tap loses:** Tr634's nonlinearity, the stage's slight colour on loud hits. Main keeps it.
- **Every voice defaults to OWN.** The rule "a voice whose output the DAW hasn't enabled stays in Main" is unchanged.
  - The standalone has no voice outputs, so it plays everything through Main.
  - The voice outputs stay disabled by default, so the standalone's audio device isn't asked for 26 channels.

### Parameters, state and panel

Nothing has shipped, so the IDs can still change.

- **Faders:** `level_a`..`level_f` become `level_<voice>` (12), named "<Name> Level", default 1.
- **On/off:** `sel_<voice>` stays, renamed "<Name> On". The default is on for all twelve; a row with no steps is
  silent anyway.
- **Outputs:** `out_<voice>` defaults to OWN.
- **Pattern bank:** version 2. Twelve rows a slot: "DKPM", the version, the playing slot, then 16 x 12 rows of 16 bits: 390 bytes.
  - Version 1 isn't converted. Nothing was saved during the try-out (user, 2026-12-09: "not yet"), so a version-1 bank
    is refused like any other bad block.
- **State format:** goes to 2.
- **Panel:** twelve rows of 16 steps. Each row has the sound's name, its on/off, its CANCEL, its fader and its
  MAIN/OWN switch.
  - The window grows taller.
  - The layout is the builder's; the look is the user's call on a screenshot. That includes the row order (today's
    order interleaves the old pairs).

## Tests

Engine tests come first, test-first.

**Sequencer**
- Each voice's row triggers only that voice.
- CANCEL clears one row.
- HOLD fires each row with set steps once.
- Slots, copy and the bar-end switch work on twelve rows.
- Bank version 2 round-trips; a version-1 block is refused.
- Off silences the voice's steps and its MIDI notes.

**Sound kept**
- The before-renders are made on the app branch before any code changes. They are kept outside the repo, in
  `reference/ComputeRhythm/renders/sections/`.
  - Main for the busy pattern;
  - each voice alone.
- After the change, at full faders, with each pair's row copied into both voices and both on:
  - Main nulls against the before-render within -60 dB.
  - Each voice alone nulls the same, except ROLLING DRUM and TRIANGLE. Their free-running timers follow the last bits,
    so they are judged as in piece 4: hit count, period and peak.
- An A/B file of the pattern, before then after, goes to the user's ear.
- The golden hashes are re-pinned on Windows and Linux. The comment gives the reason and the nulls. The golden
  pattern is rewritten per voice.

**Taps**
- The closed-form gain and corners against a probe of the real stage.
- Each voice's tap against Main with only that voice on: peak and RMS within 1 dB.
- Checked at fader 1 and 0.5, and VOLUME 1 and 0.3.
- Main with a voice OWN still nulls against Main with that voice off (-60 dB).

**CPU** (processor_smoke, Release)
- The guard moves to twelve OWN, busy. The aim is under 1.0 of a core. The limit is the measured figure plus a margin.
- The worst 512 block is measured and reported. If it is over the 10.67 ms budget, the options go to the user. They
  include a 2:1 decimator in place of the resampler at 48 kHz, and a second core.
- Main-only keeps its guards.

**Processor**
- The new IDs and their defaults.
- An OWN voice whose bus is disabled stays in Main.
- Program change works on twelve rows.

**Both platforms:** Windows and Linux, all tests.

## Tasks

1. **Engine to twelve rows.** Make the before-renders first, then build the step memory, the trigger chains,
   `output.cir` with twelve pots, bank v2, the Machine's controls and view, and off muting MIDI. This task carries the
   sound-kept nulls and the golden re-pin.
2. **Taps replace the output-stage copies,** with the tap tests and a CPU measurement that includes the worst block.
3. **Processor:** the new IDs and defaults, state format 2, and the twelve-OWN CPU guard.
4. **Panel:** twelve rows, with a screenshot for the user.

## Left to the builder

- The panel layout within the user's look.
- The tap's closed form; how it is derived is the builder's.

## Calls made by the designer

- **One trigger chain per voice**, with the parts as drawn. If wrong: nothing audible, since the circuit has no
  capacitors and the voices take the line as an ideal source.
- **50 k level pots** keep Main's level at full faders. If wrong: faders partway sit up to about 0.8 dB off where the
  old shared pot put them.
- **On/off defaults to on for all twelve.**
- **Every output defaults to OWN; the voice buses stay disabled by default.** If wrong: you enable twelve outputs in the
  DAW to get them separate.
- **The tap is linear.** If wrong: a separate output sounds slightly cleaner than the same voice in Main on loud hits.
- **The CPU guard is the busy average; the worst block is reported, not guarded.** If it's over the budget, you choose
  the fix.

## The user's calls

- **"Twelve rows only"** (2026-12-09): no six-row mode behind a switch.
- **Cheaper taps** (2026-12-09): an OWN voice through a linear model of the output stage, over keeping a copy of the
  stage per voice.
- **"Off mutes MIDI too"** (2026-12-09): an off voice ignores MIDI notes, so piece 5's released-voice tail went.
- **"not yet"** (2026-12-09), asked whether anything was saved during the try-out: nothing was, so a version-1 bank and a
  format-1 state are refused, not converted.
- **"they sound the same"** (2026-12-10), on `reference/ComputeRhythm/renders/sections/ab_pattern.wav` (the sale bar,
  before then after Task 1, three times, peak-matched).
- **"Leave it for now"** (2026-12-10), on twelve OWN's busiest 512 block (11.7 ms against 10.67). Revisit after the
  try-out.

## Calls made during the build

Rulings taken while building, by task (the ledger: `.superpowers/sdd/2026-12-09-sections/progress.md`; the task
reports beside it have the rest). Each says why, and what it costs if wrong.

**Method**
- Built subagent-driven, as the user chose for piece 5 ("go with the subagent approach"). If wrong: more review seats
  than wanted.

**Task 1 (engine to twelve rows)**
- `Circuit::kMaxPeriod` went from 8 to 32, and the skip's gate records x on the 32 steps before each check (`kCool`
  32 -> 64). Why: with a pot per voice the output stage rests in a last-bits cycle whose period depends on the faders
  (12 at faders 0, 1 to 48 over 300 settings, 11% above 16); idle had risen to 0.12 of a core against the 0.1 guard.
  The skip replays an exact cycle, so the golden and the after-renders are bit-identical. Recording every step instead
  cost busy +0.02. If wrong: a longer ring per circuit (65 snapshots) and a settling circuit caught up to 64 steps
  later (the slowest 64-block +0.1 ms); periods above 32 are still not skipped.
- The processor's state format stayed 1 in Task 1; Task 3 bumped it to 2. Why: Task 1 was the engine's; the format is
  the processor's. If wrong: piece 5 saves open with empty patterns, accepted (user: "not yet", nothing saved).
- A voice switched off during a MIDI Hit's pulse ends that pulse: `apply()` clears its count and breakpoint (87ea0dd).
  The voice isn't silenced: it rings on with its input open, as a released switch leaves it. Why: "off means off", and
  a voice switched back on mid-pulse otherwise got a shortened strike. If wrong: nothing audible.
- The `render` pattern file is twelve rows in voice order plus optional `off <voice>` lines; the six-row files no
  longer load. If wrong: old pattern files need rewriting (the 12-row ones are `new_*.txt` in
  `reference/ComputeRhythm/renders/sections/patterns/`).
- The before-renders keep the other pairs' upper selects on with their rows empty (the old `render` had no "none"), so
  a voice-alone render still has only that voice sounding.
- `StepMemory` caches each row's flip-flop bits (`q[row]`). Exact and small; a small idle gain.
- `test_off_silences_row` compares within 1e-9, not bit for bit: the cells move START's sample, and the output's
  3.5e-12 V resting cycle lands at another phase. Nothing fires, which is checked exactly.

**Task 2 (taps)**
- The tap model lives in `Output` (`Output::TapModel`, `tapModel()`), read from the stage's own resistances, so it
  can't drift from the netlist or the pots. The fixed parts are read once in `prepare`; no name lookups on the audio
  thread.
- Tr634's gm is Ic/Vt at the DC point (Ic through R678), not the solver's internals: off by Is/Ic, about 1e-11. If
  wrong: the probe would show it; it agrees to 3e-5 dB.
- `kVt` moved into `Circuit.h`, so the tap uses the solver's thermal voltage.
- A pot move keeps the taps' capacitor voltages (as the circuit does) and changes the coefficients; `setTaps()` marks
  every tap not quiet so a held state steps again. If wrong: a sleeping voice slightly off rest could jump on waking.
- A tap is quiet when its voice is still and |s2| and |e2| are within kQuietVolts, not the output alone, so C640 can't
  hold a charge that a later VOLUME rise would uncover.
- Main's DC thump at a fader move (C669, about 0.011, circuit-real) stays in Main and is absent from the taps; the
  fader-move test subtracts Main's no-hit render. If wrong: a fader move in Main thumps faintly where a separate output
  doesn't.
- `test_tap_fader_move_no_alloc` measures at the move's block plus the resampler's latency, against Main's own step
  there. Faders move as automation does (up to 0.04 a block); a jump steps a tap physically, as it steps Main.
- The CPU figures come from `processor_smoke`'s existing run, not a new engine test. `test_tap_level` renders 1.2 s a
  case to keep the suite's time down.

**Task 3 (processor)**
- The twelve-OWN busy guard is 1.0: Task 2's highest figure, 0.90, plus 0.1. If wrong: a loaded machine trips it (see
  M5 below).
- A state with no `format` is refused like format 1, and a format-1 state is refused whole, its parameters included.
  Why: every state this processor wrote carries a format, and nothing was saved in format 1 (user: "not yet"). If
  wrong: a piece-5 project opens at the defaults.
- `programTwelveTest` and `ownDefaultTest` are their own functions: another processor in `midiTests`' frame
  overflowed the stack.

**Task 4 (panel)**
- The window is 1100 x 636 (was 600), still fixed: twelve rows at a 30 px pitch, keys 24 px tall; the OWN OUTPUTS strip
  went.
- The instrument button is both the sound's name and its on/off (lit red = on), as on the original. A row reads
  instrument, LEVEL, OUTPUT, steps, CANCEL.
- MAIN/OWN is a two-segment switch, its lit segment orange so it doesn't read as another red on/off.
- The row letters A-F are gone: rows are no longer the original's lettered pairs.
- The screenshot shows the defaults only (all on, all OWN): posted clicks don't press JUCE's `TextButton`.
- `kLowerOf` was deleted; `kPairOf` stays, for `Output.cpp`'s pot names.

**Final review**
- **I1: the OWN default stays** (the user's "keep all sounds separate"). It relies on the host leaving the voice buses
  inactive: if FL Studio activates every VST3 output bus on load, a fresh Deeko's Main is silent until the outputs are
  routed. The FL try-out checks a fresh instance's Main first. The fallback is `out_` defaulting to MAIN (one
  character, not part of the plugin's identity). If wrong: silent Main on first load in FL until the outputs are
  routed or switched to MAIN.
- **M5: the CPU guards have thin headroom.** They tripped once (Task 4) on a machine still busy from a build (busy
  0.78 / 1.10, slowest 12.4 ms) and passed when run again on their own. A failing CPU guard is rerun on a quiet machine
  before it counts.
- The final fixes: `Machine.h`'s Hit comment now says an off voice's pulse ends and the voice rings on (M1); stale
  six-row comments fixed (M2); `kVoiceId` is one table in `PluginProcessor.h`, and `editor_rows_attached` checks every
  row's step key, on/off, fader and MAIN/OWN against `processor_smoke`'s own ID table (M3; swapping two IDs in the
  shared table fails it six times); `test_tap_level_rates` checks the taps at 44.1, 96 and 192 kHz (M4).

## Results

**Sound kept** (Task 1, `render` at 44.1 kHz, faders at full, each pair's row copied into both voices; before-renders
from 8b22f1d):

| render | null | triggers |
|---|---|---|
| Main, busy bar | -95.1 dB | same (85) |
| Main, busy bar, all twelve on | -93.4 dB | same (170) |
| the sale bar | -95.4 dB | same (80) |
| the golden pattern | -102.3 dB | same (12) |
| each voice alone | -91.9 (CYMBAL 1) to -121.3 dB (TRIANGLE) | same |

ROLLING DRUM and TRIANGLE also match structurally: hits 230 vs 230 and 18 vs 18, the same period, peak within 0.0001 dB.
The CPU nulls (speed-ups against the reference) hold: busy without the roll and triangle -70.4 dB, golden -78.1 dB, each
voice alone worst -67.0 dB, roll 187 vs 187 hits. All twelve struck at once: Main peak 0.8451 (-1.46 dBFS), unchanged.

**Golden hashes** (`test_machine_golden`), re-pinned in Task 1 (the golden pattern rewritten per voice; 12 triggers and
a 0.180 peak, both unchanged), not moved since:

| | old | new |
|---|---|---|
| MSVC | 0x23a9f4faaa13b875 | 0x2f46f67aeade9644 |
| GCC | 0xccd563cfab6eda70 | 0x15466706e4db83db |

**Tests:** `engine_tests` went 168 (piece 5) -> 173 (Task 1) -> 175 (its fixes) -> 178 (Task 2) -> 179 (the final
fixes), ALL PASS on Windows (Release) and Linux. `processor_smoke` ALL PASS on both (Linux under xvfb); it prints no
count.

**Taps:**
- Closed form against a probe of the real stage (12 voices plus SNARE's and ROLLING DRUM's second inputs, 60 Hz and
  1 kHz, faders 1 and 0.5, VOLUME 0.3, the next fader at 0): worst 3.0e-5 dB, complex error 1.4e-5 (limits 0.2 dB and
  1e-3).
- Each voice's tap against Main with that voice alone, 48 kHz, the four settings: peak and RMS worst 0.057 dB (CYMBAL
  2); nulls -43.7 (CYMBAL 2) to -74.8 dB (TRIANGLE), limit -30. In phase: correlation 1.0000.
- Other host rates (`test_tap_level_rates`, faders 1, VOLUME 1): 44.1 kHz BASS DRUM and CYMBAL 1, 96 kHz SNARE and
  TRIANGLE, 192 kHz BLOCK 2 and HI-HAT: peak and RMS worst 0.034 dB (HI-HAT), nulls -48.1 (HI-HAT) to -69.3 dB
  (TRIANGLE), the same on both platforms (limits 1 dB and -30 dB).
- Fader and VOLUME moves (automation-speed): the tap's step beyond Main's own at most 4e-4 of Main's peak; nulls
  against Main minus its no-hit render -43.9 dB worst.

**CPU** through the processor (`processor_smoke`, 48 kHz, 512-sample blocks, all twelve struck every step, best of
three; a block's budget is 10.67 ms; runs spread by up to about 0.07 busy and 1 ms):

| | Win Main only | Win twelve OWN | Linux Main only | Linux twelve OWN |
|---|---|---|---|---|
| piece 5 (output-stage copies) | 0.601 / 8.54 ms | 1.258 / 15.45 ms | 0.585 / 8.33 ms | 1.327 / 16.11 ms |
| Task 1 fixes (copies, twelve rows) | 0.632 / 8.93 | 1.376 / 17.09 | - | 1.342 / 16.34 |
| Task 2 (taps) | 0.592 / 8.64 | 0.878 / 11.76 | 0.607 / 9.03 | 0.902 / 11.69 |
| Task 3 | 0.593 / 8.66 | 0.880 / 11.74 | 0.564 / 8.30 | 0.861 / 11.47 |
| Task 4 | 0.592 / 8.66 | 0.886 / 11.88 | 0.581 / 8.43 | 0.895 / 11.77 |
| final fixes | 0.595 / 8.65 | 0.880 / 11.78 | 0.576 / 8.45 | 0.880 / 11.66 |

- Guards: Main only's slowest block under 10.67 ms; twelve OWN busy <= 1.0. Twelve OWN's slowest block, 11.5-11.9 ms,
  is over budget and reported only (user: "Leave it for now"); a host at 512-sample buffers may crackle on the busiest
  blocks with all twelve OWN.
- Each OWN voice now costs about 0.024 (its resampler); the tap is a few flops.
- The engine's `test_voices_cpu_report` (Main only): Windows busy 0.605, idle 0.095, slowest 512 8.07 ms; Linux 0.594,
  0.086, 7.81 ms (Task 2).

**Not verified:** the panel's look (the faders are barely visible, the twelve red buttons, the row order), FL Studio's
bus handling (I1), the sound in a DAW. Done is the user's try-out.
