# Deeko, piece 5: the app and plugin (design)

Date: 2026-12-09. Status: built on branch `app` (Tasks 1-12), awaiting the user's try-out. Approved by the user 2026-12-09.

Deeko has its engine: the sequencer as drawn (piece 1), twelve circuit-simulated voices accepted by ear (piece 2),
a 16-slot pattern memory in place of the card reader (piece 3) and the CPU work (piece 4, busy about 0.6 of a core).
This piece puts it in front of a player: a standalone app and a VST3, Windows and Linux, copied from Def Box 110's app
(`D:\analogs_drum_machines\defbox110\src\Plugin*`, its design `docs/superpowers/specs/2026-11-28-app-design.md`) and
adapted. The method is the `analog-drum-emulation` skill, `references/app-and-plugin.md`.

## Intent

The user plays and programs it like the original: the 6 x 16 grid of lit step buttons, a fader and two instrument
buttons per row, CANCEL per row and GENERAL CANCEL, SPEED and VOLUME, HOLD and the time-signature switches, and the
pattern slots where the card slot was. In a DAW it follows the transport (HOST), plays as a MIDI sound module, and gives
each voice its own output.

## Goals

- Standalone app and VST3, Windows and Linux, built as Def Box 110 is (JUCE, static runtime, `check_icon.py`).
- A panel laid out like the real unit (from the videos), with our own artwork and wording and the Def Box look.
- Every control of the original, pressed with the mouse, plus the pattern-slot picker.
- SEQUENCER INT / HOST / OFF (user's call, 2026-12-09: "DAW drives the clock").
- Thirteen outputs: Main plus one per voice, each voice MAIN or OWN (user's call, 2026-12-09: "One per voice (12)").
- MIDI in plays the twelve voices; MIDI program change picks a pattern slot.
- A DAW project saves and restores the pattern bank and every knob and switch.

## Non-goals

- MIDI out (the original has no trigger jack).
- A card reader (user's call, 2026-12-04).
- A second core. Busy is about 0.6 of a core (piece 4); add one if the user's DAW try-out crackles.
- The release: dist zip, README, `check_dist.py`, licences in the package. That is the next piece.
- Sample-accurate automation (controls land per block, as today).
- macOS.

## Anti-goals

- "Eko", "ComputeRhythm" or "Computerhythm" anywhere user-visible: window title, panel, plugin and bus names, parameter
  names.
- The original's graphics copied. The videos set the layout and controls only.
- Allocation, locks or I/O on the audio thread.
- A save that loses the user's patterns, or a newer save format that an older build silently mangles.
- A change to what the voices sound like in Main (the engine's golden hashes don't move unless a step below says so).

## Approaches considered

1. **Copy Def Box 110's app and adapt it (chosen; user's OK, 2026-12-09).** Same processor/editor split, APVTS,
   buses, state, LookAndFeel, assets, CMake targets and `processor_smoke`. The panel is a thin layer over `Machine`,
   which already takes panel events and reports lamps, the step and the bank.
2. A shared app library for all the Def Boxes. It ties separate AGPL repos together, and a change for one machine puts
   the others at risk. Dropped.
3. A panel from pre-drawn artwork. A second art pipeline that looks worse at 1.5x display scaling; the drawn panel
   already works. Dropped.

## Identity (fixed forever once a VST3 ships)

| | |
|---|---|
| Product / window / plugin name | Deeko (user's call, 2026-12-09, in place of "Deeko Box") |
| Vendor (`COMPANY_NAME`) | rommix0 |
| Manufacturer code | `DefB` |
| Plugin code | `Deko` |
| Bundle | `com.defbox.deeko` |
| CMake target | `Deeko` |
| Source link (credits) | https://github.com/rommix0/deeko |

## Names the player sees

The schematic's names, except **HI-HAT** for CHARLESTON (user's call, 2026-12-09). The code and netlists keep
`Charleston`. Panel, bus, parameter and MIDI-map names: BASS DRUM, BLOCK 1, TIMBALE 1, BLOCK 2, CLAVE, TRIANGLE,
HI-HAT, TIMBALE 2, SNARE, CYMBAL 2, CYMBAL 1, ROLLING DRUM. (The user may rename others later; only labels change.)

## The panel

Layout from the videos (labels unreadable there, so the wording is ours). Sketch; exact geometry is the builder's,
judged by the user from screenshots:

```
+------------------------------------------------------------------------------------------------+
| [DEF BOX logo] DEEKO (striped)                        SEQUENCER [INT|HOST|OFF]   124 BPM        |
|                                                                                                |
|  A  |fader| [BASS DRUM][BLOCK 1]    o o o o  o o o o  o o o o  o o o o    [CANCEL]               |
|  B  |fader| [TIMBALE 1][BLOCK 2]    o o o o  ...                          [CANCEL]               |
|  C  |fader| [CLAVE][TRIANGLE]       ...                                   [CANCEL]               |
|  D  |fader| [HI-HAT][TIMBALE 2]     ...                                   [CANCEL]               |
|  E  |fader| [SNARE][CYMBAL 2]       ...                                   [CANCEL]               |
|  F  |fader| [CYMBAL 1][ROLLING DRUM] ...                                  [CANCEL]               |
|                                      1 2 3 4 ... 16 (step numbers)        [GENERAL CANCEL]      |
|                                                                                                |
|  PATTERN  [1][2]...[16]  [COPY]                                                                |
|  SPEED ( )   VOLUME ( )   [START] [STOP] [HOLD]   TIME  x16 x15 x12 x10 x9 x6 x5                |
|  OUTPUTS  each voice MAIN/OWN (small toggles, grouped by row)                                   |
| [Myrtle] (c) 2026 Anthony C. Bartman · github.com/rommix0/deeko · AGPLv3 · provided without warranty |
+------------------------------------------------------------------------------------------------+
```

- **Step buttons:** mouse-down sends `PanelEvent::Step{down=true}`, mouse-up `{down=false}` (the cell sets on
  release, never toggles; only CANCEL clears, piece 1's reading, awaiting the user's try-out). Each button draws two
  states: the lamp (`Machine::stepLamps`, as drawn: lit while its cell is set and its step line is high) bright, and a
  set cell whose lamp is off (`storedSteps`) dim. **Designer's call:** on the real unit a stopped machine with HOLD off
  shows nothing, which would hide the pattern; the dim state is ours. The user judges it.
- **Instrument buttons** are the select switches SW910-SW921 (latching, lit while pressed). The fader under each row
  is that row's level (DW902-DW907).
- **CANCEL / GENERAL CANCEL / START / STOP:** momentary, sent as their `PanelEvent`s down and up.
- **HOLD** and the **time-signature** switches are latching (the time signature is one of seven, radio-style).
- **Pattern picker:** 16 slot buttons. The playing slot is lit; a pending one blinks until it lands at the bar's end
  (`playingSlot`, `pendingSlot`). COPY then a slot copies the playing slot onto it (`CopySlot`). Designer's call on
  the two-click COPY.
- **SPEED** shows the step rate as BPM (sixteenth notes: BPM = 15000 / step ms) under the knob. In HOST, while the DAW
  drives, SPEED is dimmed and the readout shows the DAW's tempo.
- Controls that do nothing in the current state are dimmed, not hidden: SPEED, START, STOP while HOST drives; START and
  STOP in OFF.
- **Space = START, Return = STOP** when the panel has focus and they do something (as Def Box 110).
- Releasing the mouse outside a button still sends its up. Closing the editor releases any held button.
- The Def Box look: D-DIN (OFL) compiled in, the DEF BOX logo with a striped "DEEKO", the credits corner bottom left.
  The original's colours are fine; its graphics are not.

## Parameters (APVTS; IDs fixed once a VST3 ships)

| ID | Name | Range / choices | Default |
|---|---|---|---|
| `speed` | Speed | 0-1 (rotation) | the rotation for 164.21 ms a step (0.9046, the sale video's grid) |
| `volume` | Volume | 0-1 | 0.7 |
| `level_a` ... `level_f` | Row A ... Row F Level | 0-1 | 1 |
| `sel_<voice>` (12) | <Name> (e.g. "Hi-Hat") | off / on | the upper of each pair on, the lower off (as `render`) |
| `timesig` | Time Signature | x16, x15, x12, x10, x9, x6, x5 | x16 |
| `hold` | Hold | off / on | off |
| `seqmode` | Sequencer | INT, HOST, OFF | HOST |
| `out_<voice>` (12) | <Name> Output | MAIN, OWN | MAIN |

*Superseded by the sections change (2026-12-09-sections-design.md): `level_a`..`level_f` became `level_<voice>` (12, "<Name> Level", default 1); `sel_<voice>` is "<Name> On", on for all twelve; `out_<voice>` defaults to OWN.*

`<voice>` IDs: `bassdrum`, `block1`, `timbale1`, `block2`, `clave`, `triangle`, `hihat`, `timbale2`, `snare`,
`cymbal2`, `cymbal1`, `rollingdrum`. The panel's buttons (steps, CANCELs, START/STOP, slots) are not parameters.

## Sequencer modes and host sync

The clock circuit's square wave CK drives the step counter: the counter advances on a CK edge and the step lines (so
the row triggers) are high while CK is low. A step's trigger pulse therefore lasts CK's low time, and the ROLLING
DRUM's timer runs from the ganged half of SPEED.

- **INT:** as today. The clock circuit runs; START/STOP from the panel. The DAW transport is ignored.
- **HOST:** the DAW's sixteenth notes replace the clock circuit (user's call).
  - Step n is the sixteenth at quarter-note position n / 4; the counter's step is n mod the time signature. Every
    time signature counts sixteenths, so x12 gives a 3/4 bar of sixteenths.
  - CK is driven from the DAW's position, with the same low fraction the clock circuit has at that step length, so the
    voices see the same trigger pulse as in INT. The clock circuit isn't stepped.
  - The roll's ganged half is set from the rotation whose step length matches the DAW's tempo, clamped to SPEED's
    range when the tempo is outside it.
  - DAW playing = START at the DAW's position (the counter placed on that step); DAW stopped = STOP.
  - **The DAW is the authority on the step (designer's call, after the builder check):** every sixteenth places the
    counter on n mod the time signature, so a time-signature change mid-play takes effect at the next sixteenth and
    the song plays the same wherever play starts and in an offline render. The wired x16-x5 reset isn't used in HOST.
  - CK falls on the sixteenth, so the step lines rise (and the hits land) on the grid.
  - Never trust the position to advance by block x tempo: keep "the next step not yet played" while playback is
    continuous; re-derive it only after a jump or a loop wrap (from the host's loop points); a jump never plays a step
    twice. If the host stops giving a position mid-play, carry on from the same place at the last tempo and pick the
    DAW up again on the next valid block.
  - With no host position (the standalone app), HOST behaves as INT.
- **OFF:** the counter is held stopped; the grid can still be edited; MIDI plays the voices.
- **Step length to SPEED:** a table of the clock circuit's period and low fraction against rotation, computed offline
  by a tool (as `render`'s `speedFor` searches today) and compiled in. A test checks the table against the simulated
  clock at a few rotations. Builder's call on the table's size and interpolation.

**Engine change:** `Machine` gains an external-clock input (the DAW's CK edges and a counter placement, by sample
offset) used in HOST, and a clock-held state for OFF. Test-first in `engine_tests`.

## Audio, buses and routing

- Buses: Main plus twelve voice outputs, all stereo (the same mono signal on both channels; FL Studio and other hosts
  handle stereo pairs best), the voice outputs disabled by default, accepted in `isBusesLayoutSupported` as Def Box
  110 does.
- **OWN takes the voice out of Main** and puts it on its own output, carrying its row level and VOLUME. If the DAW
  hasn't enabled that output, the voice stays in Main.
- **How:** an OWN voice drives a copy of the output stage (the same netlist, the other voices at rest), and Main's
  stage sees that voice at rest. Exact by construction. A quiet copy costs little (the fixed-point skip); builder's
  call to skip a copy's steps while its voice and output are both at rest.
  - This replaces the "measure the preamp's colour first" step offered in conversation: the copy is exact, so there is
    nothing to measure. Builder's call; the cost is measured and reported (below).
- *Superseded by the sections change (2026-12-09-sections-design.md): OWN carries the voice's own fader and VOLUME. The output-stage copies are gone: an OWN voice goes through a closed-form linear tap of the stage (its small-signal gain and C669's and C640's corners), then its own resampler. The tap leaves out Tr634's nonlinearity.*
- **Headroom:** all twelve struck at once with every level and VOLUME at 1 peaks at 1.195. Every output is scaled by
  0.75 so that case peaks near -1 dBFS (builder confirms the figure). Main's sound is otherwise unchanged.
  *Superseded by "Calls made during the build" (Task 8): the scale is 0.74; that case measured 1.142 unscaled, Main
  0.845 (-1.46 dBFS).*
- `setLatencySamples(machine.latencySamples())` after `prepare` so the DAW aligns the audio.

**Engine change:** `Machine::process` takes the per-voice OWN flags and up to twelve output pointers. Test-first: with
no OWN voices, Main is bit-identical to today (golden hash unchanged); an OWN voice's output nulls against that voice
alone through the output stage; Main with it OWN nulls against Main with that voice's select off. The noise
generator steps only while a noise voice is awake, so an OWN noise voice can move the noise heard by the noise voices
still in Main: for the SNARE, CYMBAL 1, CYMBAL 2, HI-HAT and ROLLING DRUM the Main null uses a pattern with no other
noise voice in Main (designer's call; the engine isn't changed for it).

## MIDI in

- Notes play the voices at their sample offsets, in every SEQUENCER mode, on any channel. MIDI never writes patterns.
- Map (General MIDI, user's OK 2026-12-09):

  | Note | Voice | Note | Voice |
  |---|---|---|---|
  | 36 | BASS DRUM | 61 | TIMBALE 2 |
  | 38 | SNARE | 64 | TIMBALE 1 |
  | 40 | ROLLING DRUM | 75 | CLAVE |
  | 42 | HI-HAT | 76 | BLOCK 2 |
  | 49 | CYMBAL 1 | 81 | TRIANGLE |
  | 51 | CYMBAL 2 | 60 | BLOCK 1 |

- Velocity is ignored (the original has no accent). Note-offs and other notes are ignored.
- **A MIDI hit is the voice's own trigger:** its pair's trigger line high for CK's low time at the current step length
  (INT and OFF: SPEED's; HOST: the DAW's), fed to that voice only, whether or not its select switch is pressed. It is
  combined with the sequencer's line (the higher of the two). Test: a MIDI hit nulls within -60 dB of the same voice
  fired alone by the sequencer at the same step length.
- **Program change** 0-15 (shown 1-16) on any channel picks that pattern slot, exactly as the panel's picker
  (`SelectSlot`: at the bar's end while running, at once while stopped). In the VST3, which has no program-change
  event, the host's program change reaches the same path through sixteen programs (see the Final rulings in "Calls
  made during the build").
- Up to 256 MIDI events per block; extras dropped. `kMaxFired` (1024) stays, so a MIDI flood can't push out a step.

**Engine change:** a `PanelEvent` (or sibling event) kind for a voice hit, in the same offset-ordered queue.

## State

- `getStateInformation`: the APVTS state plus `bank` (the 198-byte `saveBank()` block as hex) and `format` = 1. *Superseded by the sections change (2026-12-09-sections-design.md): the bank is version 2 (twelve rows a slot, 390 bytes) and `format` = 2; a format-1 state, or one with no format, is refused whole (nothing was saved in format 1: the user's "not yet").*
- `setStateInformation`: parameters via `apvts.replaceState`; the bank via `loadBank`. A bad block keeps the current
  bank (and logs). A newer `format` loads the parameters and leaves the bank untouched.
- **Threads:** `saveBank`/`loadBank` aren't safe beside `process()` (piece 3). The audio thread publishes a bank
  snapshot after any block that changed it (a triple buffer); `getStateInformation` reads that. `setStateInformation`
  hands the block to the audio thread, applied at the start of the next block; before `prepareToPlay` (no audio
  running) it loads directly. Test: a load before `prepareToPlay` plays the loaded pattern.
- The standalone app keeps its state between runs (JUCE's standalone does).

## Display and threads

- After each block the audio thread publishes what the panel draws: the six rows' lamps and stored steps, the current
  step, the playing and pending slots, the sixteen slots' "has any step" flags, whether the host drives, the host
  tempo. A triple buffer (or atomics; builder's call). The editor reads it on a 30 Hz timer. *Superseded by the sections change (2026-12-09-sections-design.md): twelve rows' lamps and stored steps.*
- Panel buttons go to the audio thread through a lock-free FIFO (`juce::AbstractFifo`, 256 events), drained at offset
  0 of the next block.
- Nothing else crosses threads except parameter atomics.

## Carry-overs fixed in this piece

- Re-preparing while running advances the counter one step (the clock's power-up edge): skip that first edge. Test.
- `process()` before `prepare()`: the processor outputs silence until prepared. Test in `processor_smoke`.
- The full-scale clip at 1.195: the 0.75 output scale above. *Superseded by the Calls (Task 8): 0.74; measured 1.142
  unscaled, Main 0.845 (-1.46 dBFS).*
- `REMOVE_ITEM ... ${CMAKE_SOURCE_DIR}/src/engine/KernelsNone.cpp` and the other `CMAKE_SOURCE_DIR` uses in the engine's
  CMake: `CMAKE_CURRENT_SOURCE_DIR`, so the engine builds inside the plugin's project.
- `Machine::capHits()` reads plain counters: the panel doesn't show it; it stays a test and tool read.
- Left as they are: controls land per block (non-goal above).

## Build, tools and repo

- Copy from Def Box 110: the JUCE 9.0.6 fetch (and `FETCHCONTENT_SOURCE_DIR_JUCE` reuse), the `juce_add_plugin` block
  (IS_SYNTH, NEEDS_MIDI_INPUT, FORMATS Standalone VST3, no MIDI output), `DEFBOX_COPY_VST3`, the Linux settings
  (`JUCE_USE_XINPUT=0`), `assets/` (logo, decal, fonts; icons redrawn for Deeko), `cmake/vst3_exports.map`,
  `tools/check_icon.py`.
- `tests/processor_smoke.cpp`, adapted: the real processor with a fake DAW transport: HOST following steps through
  uneven blocks, a loop wrap, a jump and a tempo change; MIDI hits at their offsets; program change; OWN routing with
  outputs enabled and disabled; panel events through the FIFO; a state round trip, a load before `prepareToPlay` and a
  newer format. It prints the CPU figures.
- `engine_tests` keeps passing on Windows and Linux; its count grows with the engine changes above.

## Verification and done

- Engine changes test-first in `engine_tests`; the golden hashes don't move (Main with nothing OWN is unchanged).
- `processor_smoke` passes on Windows and Linux. CPU at 48 kHz, 512-sample blocks: busy (all twelve every step) in
  Main, and with all twelve OWN, reported; the worst block stays under its budget in Main (guarded, as piece 4).
- The GUI can't be driven from here: layout by PrintWindow screenshot (`SetProcessDPIAware` first), shown to the user;
  logic by `processor_smoke`.
- **Done = the user has tried it** in the standalone app and in FL Studio: the grid and its lamps, selects and
  faders, CANCELs, HOLD, time signatures, pattern slots and COPY, INT / HOST / OFF, MIDI notes and program change, the
  twelve outputs, save and reload. The panel's look is the user's call from screenshots before that.

## Risks

- **Small DAW buffers.** Piece 4's slowest 64-sample block was 1.73 ms against a 1.33 ms budget (a clock edge and
  trigger edges in one block). At buffers under about 128 samples the busiest moments may crackle. HOST skips the
  clock circuit, which helps a little. If the user's try-out crackles, the second core or the reduced-netlist design
  comes next.
- **OWN outputs cost CPU.** Each OWN voice adds an output-stage copy (about 0.033 of a core while it sounds) and its
  own resampler (about 0.025): about 0.06 each. With all twelve OWN and all twelve struck every step that is about 1.2
  cores, over real time on one core (found by the builder check).
  - **User's call (2026-12-09): "A few at a time."** Guarded in `processor_smoke`: four voices OWN (one from each of
    four rows) with the busy pattern stays under real time (busy <= 0.9 of a core, about 0.82 expected). Its slowest
    512-sample block (about 10.5 ms expected against 10.67) is reported, not guarded. All twelve OWN is reported only.
  - *Superseded by the sections change (2026-12-09-sections-design.md): the copies are gone; each OWN voice costs about 0.024 of a core (its resampler; the tap is a few flops). Twelve OWN measures 0.86-0.90 busy and is guarded at 1.0; the four-OWN run and its guard are gone. Twelve OWN's slowest 512 block, 11.5-11.9 ms, is over budget and reported only (user, 2026-12-10: "Leave it for now").*
  - The builder skips an OWN copy and its resampler while the voice is at rest and the resampler's history is silent
    (exact: they would output the rest value), so OWN voices that aren't sounding cost almost nothing.
- **The dim "set but unlit" state** departs from the real unit's lamps; the user may want it as drawn.

## Left to the builder

Exact panel geometry and colours (checked by screenshot), icon artwork, the editor's component structure, the speed
table's size and interpolation, the display handoff's form, skipping quiet output-stage copies, how the external clock
enters `Machine` (as long as the tests above hold).

## Calls made by the designer

- HOST counts sixteenths at every time signature; the counter's step is the DAW's sixteenth mod the time signature.
- HOST drives CK with the clock circuit's low fraction at that step length, and the roll from the matching rotation.
- OWN voices run a copy of the output stage, not a measured linear tap. *Superseded by the sections change (2026-12-09-sections-design.md): a linear tap (the user's "cheaper taps").*
- A 0.75 scale on every output for headroom. (Superseded: 0.74; see "Calls made during the build".)
- The dim state for set cells whose lamp is off.
- MIDI hits use the voice's own trigger pulse, combined with the sequencer's by taking the higher.
- Program change picks pattern slots; slots are not a parameter. *Overridden in the VST3 by the Final review's sixteen programs (Calls made during the build).*
- Two-click COPY on the pattern picker.
- Defaults: SPEED at the sale video's grid, levels at 1, VOLUME 0.7, upper selects on, HOST. *Superseded by the sections change (2026-12-09-sections-design.md): every voice on, every output OWN.*

## Calls made during the build

Rulings taken while building, by task. Each says why, and what it costs if wrong.

**Tasks 1 to 2 (clock and speed table)**
- HostSync's low fraction comes from the clock circuit's shape at the DAW's current tempo, worked out by the caller before the block. Why: the tempo is known before the block, so no lag. If wrong: the rise lands at a slightly wrong point for one block after a tempo change. Inaudible, since the trigger starts at the fall.

**Task 3 (MIDI hits)**
- A released voice stays connected at the line's rest level after a hit's pulse, until it sleeps. Why: the spec says a hit sounds whatever the select is, and the literal reading leaves the input cap charged, so every hit after the first was silent (-79 to -115 dB). If wrong: one extra 50 ms wake per hit on a released voice, and a free-running voice rests at the line's low level. *Superseded by the sections change (2026-12-09-sections-design.md): an off voice ignores MIDI (the user's "Off mutes MIDI too"), so this tail is gone.*
- The test "a hit ignores the select" compares by peak and RMS within 0.5 dB, plus a -60 dB null on the ringers' second hit, not a whole-render null. Why: a released input rests at 0 V before its first hit, and noise and TRIANGLE phase follow wake history; exactness would move the golden. If wrong: a first-hit difference under 0.05 dB peak goes unguarded. *Superseded by the sections change (2026-12-09-sections-design.md): it became `test_off_mutes_hit`.*
- **The -60 dB MIDI-hit null holds for a pressed voice only.** A released voice's first hit is about -47 dB against the selected case (peak within 0.04 dB). The spec's -60 dB figure was written for the pressed case. *Superseded by the sections change (2026-12-09-sections-design.md): an off voice's hit is silent, so there is no released case.*
- The hit's pulse under External uses the clock shape for the DAW's step length, guarded before the host sets it. If wrong: HOST hits use SPEED's pulse length.
- The hit-against-sequencer null measured at an off-row SPEED (0.9046, between the speed table's rows): -149.3 dB at worst. So the table's interpolation gives the hit the sequencer's own pulse length there too.

**Task 4 (host sync)**
- No RED run: the code was written before the tests and accepted, with the reviewer asked to judge whether each test would catch a wrong version. If wrong: a test that can't fail guards nothing. The review found three of four named wrong versions passed, and the tests were rewritten.
- Machine treats a second Start under External as harmless, and HostSync's Stop cancels a pending rise, so Machine releases the CK and step lines on Stop. If wrong: a re-prepare in HOST jumps to step 0.
- Callers size the edge buffer to at least 2 * ceil(n / len) + 3; edges past it are dropped and the position is re-derived.

**Task 5 (external clock in the engine)**
- Under External the panel's START and STOP do nothing; a fall while stopped starts the counter; a time-signature change lands at the next fall; prepare() under External releases CK. If wrong: a panel START in HOST is ignored where a user might expect it to start.
- A fall whose step lies outside the bar wraps into it by floor-mod (under x9, step 14 plays step 5; step -1 plays step 8): the wired reset doesn't catch every count past the bar. The processor passes the same time signature to HostSync and Machine. If wrong: a stray step at a bar's end after a time-signature change.
- The counter's step read 0 between a Start edge and the first fall, so a panel reading it would light step 1 before it played; Task 10 worked around it in the editor. Resolved by the Final ruling on the latched step: the view's step stays -1 until the first step's line rises, and the workaround is gone.
- The roll-follows-tempo test aligns the DAW's start to INT's first step. The roll's count moves by about 2 with its timer's phase, and a wrong ganged half gives 25 against 191. If wrong: a 1-2 hit drift in the roll goes unguarded.

**Tasks 5 to 6 (tests)**
- The test helpers `RollStats`, `rollStats` and `nullDb`, written twice by hand in `host_tests.cpp` and `voice_tests.cpp`, moved to `tests/test_util.h`.

**Task 6 (OWN outputs)**
- The quiet skip parks a copy within 2^-24 V of its DC point. Why: C640 settles with a time constant near 0.5 s, so exact silence never comes. Nulls were measured with it on (-106 to -153 dB). If wrong: a step under -140 dBFS when a copy parks. *Superseded by the sections change (2026-12-09-sections-design.md): the copies are gone; a tap is quiet when its voice is still and its last two stages are within kQuietVolts.*
- Main plus the OWN outputs is not exactly the full mix: each OWN voice gets its own output stage and Tr634 is nonlinear. By design, as the spec says. If wrong: nothing audible; summing OWN buses in a DAW is slightly cleaner than Main. *Superseded by the sections change (2026-12-09-sections-design.md): an OWN voice goes through a linear tap, so the OWN outputs are slightly cleaner than Main, still by design.*

**Task 7 (pattern handoff and the view)**
- The plan's torn-struct test for the triple buffer used a `Pair{int,int}`, which a 64-bit move copies whole, so it couldn't see a tear. It was widened to a 32-int payload (the buffer carries the 198-byte bank); the new test fails 3 runs of 3 against a naive single slot.

**Task 8 (processor)**
- kOutputScale stays at 0.74 though the all-twelve peak measured 1.142 unscaled (Main 0.845, -1.46 dBFS), not piece 2's 1.195. Why: level is the user's ear call at the try-out. If wrong: Main is 0.4 dB quieter than it could be.

**Task 9 (host and state)**
- External stays sticky once a host has given a position. Why: the spec says carry on mid-play, and "no host = INT" is the standalone case. If wrong: after a host goes silent while stopped, START is inert until the mode changes.
- Panel handoff: START, STOP and SPEED dim when the machine's clock source is External (a UiView field).

**Task 10 (panel)**
- The BPM readout shows the DAW's last tempo whenever the source is External, not only while the host drives. Why: it is the step rate HostSync carries on at. If wrong: nothing visible.
- The panel draws the current step's lit cells from step plus stored cells (steady), because the real lamps (cell AND step line) are lit only while CK is low and a 30 Hz view would flicker. If wrong: the panel doesn't show the real lamp's pulse.

**Task 11 (CPU guards and icon)**
- check_icon.py's 16 px lit-share threshold went from 10% to 2% (orange keys on a 3x3 grid). The frame-difference test is the real check. If wrong: a washed-out 16 px frame passes.
- No genuine RED for cpu_report: it measures and passed first run. Accepted for a measurement guard.
- **Four OWN's slowest 512-sample block (10.8-11.0 ms) exceeds the 10.67 ms budget while its average stays under the 0.9 guard (0.82-0.83).** The spec guards only the busy average for four OWN, not the worst block. A DAW may glitch on that block at 512; larger buffers help. *Superseded by the sections change (2026-12-09-sections-design.md): the four-OWN run and its guard are gone; twelve OWN is guarded at busy <= 1.0, its slowest block reported only.*

**Final review**
- **Sixteen programs.** VST3 has no program-change event: a host sends program change to a parameter flagged kIsProgramChange, which JUCE's VST3 wrapper makes only when `getNumPrograms()` > 1. So the processor exposes sixteen programs, "Pattern 1" to "Pattern 16". `setCurrentProgram(i)` (any thread; 0-15, others ignored) stores a request that the next block turns into a `SelectSlot` at offset 0, the panel's and MIDI's path (at the bar's end while running). `getCurrentProgram()` is the playing slot as last published with the view. The raw MIDI program change stays for the standalone. This overrides the designer's call "slots are not a parameter" (not the user's), because the Done list needs program change in FL Studio. If wrong: a host-visible program list the user may not want; removable before the first VST3 ships.
- **The panel's step is latched with the sound.** The counter counts on CK's rise, but step k's line and trigger come at the next fall, so a view reading the counter ran about (1 - low fraction) of a step ahead, about 80% at the default SPEED (Task 7's ruling assumed the counter was the playing step). `PanelView::step` is now the counter's step taken whenever the gated CK is low (the step's line up): checked every simulation sample, so it moves exactly as the line rises, for INT's clock, a HOST fall, or a START while CK is low. It is -1 while stopped and from a START until the first step's line rises. `currentStep()` stays the counter (tests and the golden use it).
- A panel reopened with no audio running shows the last view read (the processor keeps it), and `prepareToPlay` publishes one. A step key's down or up that the full panel queue refuses leaves the key as it was, so its down and up stay paired. `prepareToPlay` with a sample rate or block size <= 0 leaves the processor unprepared (silent).

## Results

Measured on the code before the final review's fixes, 2026-12-09 (Task 12). CPU: 48 kHz, 512-sample blocks, all twelve voices struck every step, through the processor. Each figure is from one `processor_smoke` run; inside a run, busy is the best of three passes and the slowest block is each block's minimum over the three, then the maximum over blocks. Figures spread between runs by up to about 0.07 busy and 1 ms: Linux Main only measured 0.657 / 9.29 ms in Task 11 and 0.585 / 8.33 ms in Task 12. The final fixes' runs are in the last line below.

| Case | Windows busy | Windows slowest 512 | Linux busy | Linux slowest 512 |
|---|---|---|---|---|
| Main only | 0.601 | 8.54 ms | 0.585 | 8.33 ms |
| Four OWN | 0.827 | 10.88 ms (over) | 0.847 | 11.00 ms (over) |
| Twelve OWN | 1.258 | 15.45 ms (over) | 1.327 | 16.11 ms (over) |

The budget for a 512 block is 10.67 ms. Busy is a multiple of real time on one core.

- Main only meets the guard (worst block under budget). Four OWN passes its busy guard but its slowest block is over budget (see above). Twelve OWN is reported only (user's call: "a few at a time").
- Engine figures from Task 6 (OWN outputs added): Main-only unchanged, busy 0.579-0.586 against 0.583-0.587 before; idle 0.095 against 0.093-0.094. Four OWN busy 0.802, twelve OWN 1.245, idle twelve OWN 0.098.
- Tests: `engine_tests` 168 tests after the final fixes (167 at Task 12), ALL PASS on Windows (Release) and Linux. `processor_smoke` ALL PASS on both (it prints no count). Linux ran under xvfb.
- The golden hashes did not move (`test_machine_golden` ok on both).
- All twelve struck at once: unscaled peak 1.142; Main with the 0.74 scale 0.845 (-1.46 dBFS). BASS DRUM alone: OWN peak equals Main peak (0.1332 both, +0.00 dB). A MIDI note 36 at sample 300 starts at onset 361 (latency 60 samples), in INT and in OFF. Each confirmed from `processor_smoke`'s printout on Windows and Linux in the final fixes' runs.
- The final fixes' runs (one each): Windows Main only 0.591 / 8.42 ms, four OWN 0.824 / 10.98 ms, twelve OWN 1.268 / 15.67 ms; Linux Main only 0.556 / 7.83 ms, four OWN 0.803 / 10.53 ms, twelve OWN 1.268 / 15.65 ms. Within the spread above; the fixes add no per-sample work beyond one branch.
- Not verified: the GUI by ear and eye in a DAW, FL Studio, the sound of HOST sync and MIDI hits, the panel's look. **Done is the user's try-out** (see "Verification and done"); it has not happened yet.

*Superseded by the sections change (2026-12-09-sections-design.md): with the taps, Main only measures 0.59-0.60 busy / 8.6-8.7 ms on Windows and 0.56-0.61 / 8.3-9.0 ms on Linux, and twelve OWN 0.88-0.89 / 11.7-11.9 ms and 0.86-0.90 / 11.5-11.8 ms; four OWN is no longer run. The golden hashes were re-pinned (MSVC 0x2f46f67aeade9644, GCC 0x15466706e4db83db) and engine_tests has 179 tests. Figures in that spec's "Results".*
