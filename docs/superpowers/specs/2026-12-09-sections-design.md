# Deeko: a section per sound (design)

Status: approved by the user, 2026-12-09 ("Approve, build it"). Changes piece 5 (`2026-12-09-app-design.md`) on branch `app`, before anything ships.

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
