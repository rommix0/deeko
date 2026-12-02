# Deeko Box, piece 1: engine skeleton and sequencer logic (design)

Date: 2026-12-01. Status: approved by the user 2026-12-01.

Deeko Box is a software emulation of the Eko ComputeRhythm (Recanati, schematics dated
16/10/1974), built the way Def Box 55 and Def Box 110 were (workspace `CLAUDE.md`, the
`analog-drum-emulation` skill, and `D:\analogs_drum_machines\defbox110`). This document covers
the **first piece**: a plain C++ engine with no JUCE, its tests and tools, and the machine's
whole sequencer, copied from its TTL logic. The voices, app/plugin and card reader come later,
each with its own design.

## Identity (fixed on day one)

| Field | Value |
|-------|-------|
| Product name | Deeko Box (user's call, 2026-12-01) |
| Vendor (`COMPANY_NAME`) | rommix0 |
| Manufacturer code | `DefB` |
| Plugin code | `Deko` (proposed; fixed forever once a VST3 ships, not in this piece) |
| Bundle ID | `com.defbox.deekobox` |
| CMake target | `DeekoBox` (once the JUCE targets arrive) |
| C++ namespace | `deeko` |

Parameter IDs are listed under "Controls" below so that later pieces never rename them.

## Intent

The user judges sound by ear, and on this machine the only good references are **patterns**:
the sale video's solo runs and full pattern, and the demo video's patterns
(`reference/ComputeRhythm/hits/`). Putting the sequencer in the first piece means each voice,
as it's built in piece 2, can be played inside the same pattern the recording holds and judged
there, at the original's timing. The user chose this over the Def Box order (sound side first)
on 2026-12-01.

Unlike the Boss machines, the ComputeRhythm has no firmware. Its sequencer is discrete TTL
(SN7493, SN74154, SN7474, SN7420, SN7413) and transistor stages, all in the service manual.
So its behaviour can be copied from the drawing, odd cases included: a time-signature change
mid-bar, CANCEL while playing, HOLD, START/STOP reset.

## Goals

- **The repo and build:** CMake, the plain-C++ engine library, `engine_tests` (the Def Box tiny
  CHECK/TEST harness), a render tool, `tools/voicecheck.py`. Windows (VS 2022) and Linux (WSL)
  both compile it.
- **The circuit solver** from Def Box 110 (`Circuit.h/.cpp`, modified nodal analysis, netlists
  as text), extended with:
  - an **inductor** element: the voices use 25-250 mH coils (L601-L606), and piece 2 needs them;
  - a **noise current source**: the noise generator is a transistor junction, not a register.
- **The clock** (impulse generator block 100) simulated as a circuit: Tr101-Tr106, C101/C102,
  R101-R111, R105 trimmer and the SPEED pot. Tempo range, the SPEED knob's curve and the clock
  waveform come from the part values.
- **The logic, chip by chip** (user's choice, 2026-12-01): each TTL package is a small C++ model
  following its datasheet truth table, wired as drawn:
  - SN7493 counter (C.I 101) and SN74154 1-of-16 decoder (C.I 102): the step position;
  - the time-signature buttons x16 x15 x12 x10 x9 x6 x5 and SN7420 (C.I 103): the counter reset
    that sets the bar length;
  - START/STOP: the counter's R0(1)/R0(2) reset lines;
  - the 16 PNP step drivers (Tr107-Tr122) making step lines A1-A16, their supply through HOLD;
  - the step memory, impulse selectors block 400: six rows A-F x 16 steps, one SN7474 half per
    step (C.I 401-408 per row), set by the step buttons, cleared by each row's CANCEL and by
    GENERAL CANCEL (SW-909), each step gated onto its row line through a diode.
- **The trigger amplifiers** (impulse amplifier block 500): six two-transistor Schmitt stages
  (Tr501-Tr512) turning row lines E1-E6 into the 12 V trigger pulses, simulated as circuits so
  the pulse shape the voices see is the real one.
- **The instrument select switches** SW910-SW921: each row's trigger goes to either or both of
  its two instruments (see "Voice slots").
- **The noise generator** (Tr611-Tr613, R666-R673, C635-C639) simulated, so piece 2's noise
  voices have their real source.
- **The output stage:** the six row level pots (DW902-DW907, 25 k), the preamplifier
  (Tr634 and its parts) and the Volume pot (Dw608, 100 k). With no voices yet it carries
  silence, but its loading of the voice outputs is in place.
- **The panel's state for later pieces:** the step lamps (each step's latch), the TIME lamp
  (Z90, driven by Tr123/Tr124), the running state.
- **Checks against the recordings:** the SPEED range covers the step grids heard in the videos
  (164 ms in the sale video, about 122 ms in the demo), and a transcribed pattern plays back
  with the recording's step timing (trigger times only; no voices yet).

## Non-goals (this piece)

- **The voices.** All 12 come in piece 2 (circuit simulation from the instrument section
  block 600-700, judged by ear). This piece only provides their slots, triggers and noise source.
  The ROLLING DRUM's own re-strike oscillator is part of that voice, even though its pot is
  ganged with SPEED (Dw901); this piece exposes the shared pot position to the voice slots.
- The JUCE app and plugin, parameters as APVTS, MIDI, DAW sync (INT/HOST/OFF), state saving,
  the panel GUI, the icon, the dist target.
- The **card reader** and card decoder (block 200-300: SN7474 C.I 303, SN7413 C.I 301, SN7493
  C.I 302, SN74154 C.I 304, the START/STEP/STOP track). They write into the same step memory
  through the B1-B16 lines, so nothing built here changes when they arrive; the step cell keeps
  its B input in place.
- The headphone amplifier (TAA621), the power supply, lamp brightness, mains hum.

## Anti-goals

- A generic step sequencer that merely sounds right in normal use. The point of the chip-level
  choice is that edge cases behave like the original.
- Shipping or playing back the recordings, schematics or crops of them (they stay in
  `../reference/`, outside the repo). Netlists we type in ourselves may live in the repo.
- "Eko", "ComputeRhythm", "Computerhythm" in anything user-visible. Comments, netlists and test
  names may use the original's part references.

## Constraints

- Real-time safe: no allocation, locks or I/O in `process()`.
- Any host sample rate 44.1-192 kHz gives the same timing and sound: the circuits run at a fixed
  simulation rate (Def Box 110's `kSimRate` approach, 96 kHz by default) and are resampled to
  the host rate.
- Block-size invariant: the same output for any block size (pinned by a hash, as Def Box 110 did).
- Our only timing references are lossy video audio (Opus). Its step grid is reliable to about
  a millisecond, but the SPEED knob positions in the videos are unknown.

## Source material (what the original does)

Where this body and the Calls section below disagree, the Calls section wins: the body still describes PNP drivers, Schmitt stages, a +12 V clock, HOLD with no step line high, schmitt.cir and Tr611 as the noise junction, all corrected in Calls.

From `reference/ComputeRhythm/service_manual.pdf` (render with PyMuPDF: `python -P`,
`import pymupdf`; pages 2-4 are 10000 px wide scans). Readings marked *(reading)* are the
designer's from the drawing; the builder confirms each against the scan before coding it.

### Clock: impulse generator block 100 (page 3, right)

- An astable multivibrator: Tr101 and Tr102 cross-coupled through **C101 and C102, 0.47 µF**,
  collector loads **R101 and R104, 4.7 k**, base resistors **R102 10 k** and **R103 100 k**, plus
  **R105, a 47 k trimmer** and the **SPEED pot, 1 MΩ (A taper)** setting the timing.
- **Dw901, "double pot 1MA + 0.47M" (labelled Sw901 on page 3, Dw901 on page 2):** the SPEED
  pot is the 1 MΩ half of a ganged pair. The other half, **Dw901/1 470 kΩ A**, is inside the
  ROLLING DRUM's own circuit (page 2: with R901 100 k, around Tr625-Tr632), so the roll's
  re-strike rate follows the tempo. There is **one panel knob**, and the roll's re-strikes are
  made inside that voice, not by the trigger path: the Rolling Drum receives one trigger per
  step like every other voice. (Confirmed from the drawing during the builder check.)
- Tr103 (R106 4.7 k, R107 22 k) buffers it, and Tr104 with **C103 0.22 µF** and R108 10 k shapes
  it *(reading: a pulse stretcher or differentiator; confirm)*.
- **Tr105/Tr106** (R109/R111 1 k, R110 22 k) square it into **CK and −CK**. −CK drives the
  SN7493's CK1 input.
- The **TIME lamp** (Z90, 6 V 30 mA) is switched by Tr123/Tr124 (R144 1 k, R145/R146/R147 10 k)
  *(reading: from a counter output, so it blinks with the beat)*.
- The clock runs from +12 V; the TTL from +5 V.

### Step counter, decoder and time signature (page 3)

- **SN7493 (C.I 101):** a 4-bit binary counter. CK1 from −CK, CK2 from QA *(reading)*, so it
  counts 0-15. **R0(1)/R0(2)** reset it to 0 and come from the START/STOP switch, through the
  time-signature switches' "COUNTER RESET" lines (hexagons 1 and 2) *(reading)*.
- **SN74154 (C.I 102):** decodes QA-QD into 16 active-low lines, strobed by the clock (its G
  inputs) *(reading: so a step line is active only during part of each clock period, which sets
  the trigger width; confirm which phase)*.
- **Step drivers Tr107-Tr122** (bases R112-R127 4.7 k, collector loads R128-R143 1 k): PNP
  switches turning the decoder's low outputs into the high step lines **A1-A16**. Their
  emitters share a rail (hexagon 3) that runs **through the HOLD switch** *(reading: with HOLD
  open, the counter keeps running but no step line goes high, so nothing triggers)*.
- **Time signature:** seven buttons **x16 x15 x12 x10 x9 x6 x5** on one mechanical bank
  (page 5: PCB K-482 with the seven plungers side by side, the usual interlocked push-button
  bank, where pressing one releases the others), and an **SN7420**
  (C.I 103, dual 4-input NAND) on decoder or counter outputs (hexagons 8, 9, 11, 12). The
  pressed button routes the chosen count to the counter reset, so the bar is that many steps
  long *(reading: confirm whether the reset happens on entering step N+1, as a short glitch, or
  is clocked; this decides whether step N+1 can flash for a moment)*.
- **START/STOP** (a latching double switch): STOP holds the counter in reset. START releases
  it, so play starts at step 1 *(reading: confirm whether the clock oscillator keeps running
  while stopped; it seems to)*.

### Step memory: impulse selectors block 400 (page 4)

- Six identical rows A-F. Each row has 8 SN7474s (C.I 401-408 for row A), one flip-flop half per
  step, so 16 steps per row.
- Per step (row A, step 15: D401, R401 470 Ω, R402 4.7 k, R405 4.7 k, D403/D404, R407 4.7 k,
  D407, Tr401, L401):
  - The **step button** (momentary, two contacts) sets or toggles the flip-flop through its
    preset/clear/clock pins *(reading: toggle, set-only, or set-while-held; read the cell
    pin by pin)*.
  - **B15** (from the card decoder) writes the same flip-flop; unused in this piece.
  - The step line **A15** reaches the row line through **D401** and the flip-flop's output, so
    the row line goes high only on steps whose flip-flop is set *(reading: confirm it's a
    diode-AND, not via the flip-flop's clock)*.
  - **Tr401 and lamp L401** show the stored state (the orange step buttons light up).
- **CANCEL** (one per row, on the right of the panel) clears all 16 flip-flops in that row;
  **GENERAL CANCEL (SW-909)** clears all six rows. The row cancel also switches +5 V/+12 V lamp
  supplies (R481, "+5V", "+12V" boxes) *(reading)*.
- The diode-OR'd row output goes to the impulse amplifier's input E1-E6 *(reading: which
  hexagon row letter maps to E1-E6 and to which panel row; see "Voice slots")*.

### Trigger amplifiers: impulse amplifier block 500 (page 2, bottom left)

- Six identical emitter-coupled Schmitt triggers: Tr501/Tr502 for E1 ... Tr511/Tr512 for E6.
  Per stage: input R502 10 k to ground and **R501 22 k** from E; collector loads **R503 10 k**
  and **R505 1 k**; coupling **R504 10 k**; shared emitters. Supply **+12 V**.
- Their outputs feed the instrument select switches, then the voices' trigger inputs.

### Instrument select: SW910-SW921 (page 2, middle)

Each row's trigger goes to two instruments through two push switches, which appear to latch
(the panel has two lit buttons per row, and both are often lit in the videos):

| Row pair (schematic) | Upper switch | Lower switch |
|---|---|---|
| 1 | BASS DRUM (SW910) | BLOCK 1 (SW916) |
| 2 | TIMBAL 1 (SW911) | BLOCK 2 (SW917) |
| 3 | CLAVE (SW912) | TRIANGLE (SW918) |
| 4 | CHARLESTON (SW913) | TIMBALE 2 (SW919) |
| 5 | SNARE (SW914) | CYMBAL 2 (SW920) |
| 6 | CYMBAL 1 (SW915) | ROLLING DRUM (SW921) |

*(reading: the switch numbers are as printed; which pair belongs to which E line, and the
panel's top-to-bottom row order, are to be read from the wiring and a sharp panel photo.)*

### Noise generator (page 2, top right)

Tr611 with R666 33 k, R671 10 k, R672 470 k and C635 (0.0033 µF) is a reverse-biased junction
noise source *(reading)*. Tr612/Tr613 (R663, R669, R670, R678 680 k, C636, R673) amplify it,
filtered by C639 10 µF. It feeds the snare, cymbals, charleston and rolling drum *(reading)*.

The solver has no junction breakdown model, so the junction is modelled as what it does: a
**noise current source (INOISE) with a level parameter**, in parallel with a resistor standing
in for the junction's DC path, so Tr612/Tr613 see a sane bias. Its level isn't known from the
drawing (avalanche noise varies from part to part); piece 2 sets it against the noise voices'
recordings and by ear. The tests check the source itself (flat spectrum, level linear in the
parameter) and the amplifier's DC operating point, not an absolute level. (Designer's call
after the builder check: an avalanche model would add solver work for a number that gets
tuned anyway.)

### Output stage (page 2)

- Each row pair's two voices are mixed through that row's level pot **DW902-DW907 (25 k)**, then
  through R611/R622/R633/R690/R699/R726 (33 k-150 k) onto the preamp bus *(reading)*.
- **Preamplifier:** Tr634 (R674-R680, C669, C640 4.7 µF) with the **Volume pot Dw608, 100 k
  linear**, then the AMPLIFIER OUTPUT jack. The HOLD switch sits next to it on the drawing but,
  as read above, it gates the step rail, not the audio.

## Design

### Repo layout (this piece)

```
deekobox/
  CMakeLists.txt            engine library + engine_tests + tools; no JUCE yet
  src/engine/
    Circuit.h/.cpp          Def Box 110's solver + L element + INOISE element
    Resampler.h/.cpp        from Def Box 110
    Logic.h/.cpp            SN7493, SN74154, SN7420, SN7474 models (SN7413 arrives with the card reader)
    Clock.h/.cpp            the impulse generator netlist block: CK edges out
    Sequencer.h/.cpp        counter + decoder + time signature + step drivers + 6x16 step memory, as wired
    Triggers.h/.cpp         the six Schmitt stages + select switches -> 12 trigger lines
    Noise.h/.cpp            the noise generator block
    Output.h/.cpp           row level pots, preamp, volume
    Machine.h/.cpp          all of the above, one process() call
    circuits/*.cir          clock.cir, schmitt.cir, noise.cir, output.cir (typed in from the drawing)
  tests/
    harness.h               Def Box tiny CHECK/TEST harness
    engine_tests.cpp        solver, chips, sequencer, clock, triggers, block-size invariance, golden hash
  tools/
    render.cpp              renders a pattern to WAV: trigger lines (and later the voices)
    voicecheck.py           from the skill (already in the repo)
  docs/superpowers/specs/   this document
```

### Engine interface (sketch; the builder may refine names)

```cpp
namespace deeko {
enum Voice { BassDrum, Block1, Timbal1, Block2, Clave, Triangle,
             Charleston, Timbale2, Snare, Cymbal2, Cymbal1, RollingDrum, kVoices };

struct Controls {                 // pot positions 0..1 (rotation, not resistance), switch states
    float speed = 0.5f;           // SPEED (and the ganged rolling-drum half)
    float volume = 0.7f;          // Dw608
    float rowLevel[6] {};         // DW902-DW907
    bool select[6][2] {};         // SW910-SW921: [pair][upper, lower]
    int  timeSig = 16;            // 16, 15, 12, 10, 9, 6 or 5
    bool hold = false;
};

struct PanelEvent { int offset; enum Kind { Step, RowCancel, GeneralCancel, Start, Stop } kind;
                    int row = 0, step = 0; bool down = true; }; // Step: a button press or release

class Machine {
public:
    bool prepare(double hostSr, std::string* err = nullptr);   // loads netlists (allocates)
    void setControls(const Controls&);
    // events sorted by offset. main: the mono output; may be silence until piece 2.
    void process(float* main, int n, const PanelEvent* ev, int nEv);
    // Trigger rising edges in the last process(), per voice, at host-sample offsets (tests, tools,
    // later the GUI and MIDI out).
    const struct Fired* lastTriggers(int& count) const;
    uint16_t stepLamps(int row) const;  // bit k = step k+1's flip-flop
    int  currentStep() const;           // 0-15, or -1 while stopped
    bool timeLamp() const;
    bool running() const;
};
}
```

- Panel events are applied at their sample offset, so a button press lands where it happened
  in the block. Pressing a step button changes the flip-flop exactly as the cell's wiring does.
- The logic is **event-driven inside the simulation loop**: each simulation sample, the clock
  block's output is compared with the 1.4 V TTL threshold; on a crossing, the chips are
  re-evaluated in wiring order until they settle (combinational ripple within the same sample;
  TTL propagation delays of 10-40 ns are ignored, as they are far below one sample). Logic
  outputs that drive analog stages (step lines into the Schmitt inputs) become voltages for the
  next simulation sample.
- **Voice slots:** piece 2 adds one netlist per voice. This piece defines the slot: a trigger
  input voltage (the select switch's output), the noise node, and an output node loaded by its
  row level pot. Until then the slots are empty and the output is silence.

### Controls and their parameter IDs (fixed now for later pieces)

| ID | Control | Range |
|---|---|---|
| `speed` | SPEED pot (with the ganged rolling-drum half) | 0-1 rotation |
| `volume` | Volume (Dw608) | 0-1 |
| `level1`-`level6` | row level pots DW902-DW907, in the schematic's pair order | 0-1 |
| `sel1a` `sel1b` ... `sel6a` `sel6b` | instrument select, pair 1-6, upper/lower | on/off |
| `timesig` | x16 x15 x12 x10 x9 x6 x5 | choice |
| `hold` | HOLD | on/off |

The step memory, START/STOP and the CANCELs are not parameters: they are panel events and saved
state, as Def Box 110's pattern memory was.

### Timing checks against the recordings

- `pattern_sale` has a **164 ms** step grid; `pattern_demo_1`/`_2` about **122 ms** (measured
  from onset spacing; the builder re-measures bar by bar). The simulated SPEED range must include
  both, with margin. If it doesn't, the clock netlist is wrong (or the trimmer R105 is set
  somewhere else); fix the reading before any fitting.
- The builder transcribes one bar of `pattern_sale` into the step memory (row by row, from the
  solo runs and the full pattern) and checks that the machine's trigger times match the
  recording's onsets once SPEED is set to its step grid. This is the start of the pattern data
  piece 2 needs. Whether transcribed patterns may live in the repo is the user's call (the skill
  asks it on day one); until they answer, they stay in `../reference/`.

### Verification

- **Solver:** Def Box 110's solver tests carried over and passing. New: an LC tank rings at
  1/(2π√LC) within 0.5% and decays at the rate its series R sets; the noise source's spectrum is
  flat within 1 dB over 20 Hz-20 kHz before filtering, and its level scales as specified.
- **Chips:** each model against its datasheet truth table (all input combinations for
  SN74154 and SN7420; the SN7493 count sequence, reset dominance and ripple order; the SN7474
  preset/clear/clock/D behaviour, including preset and clear together).
- **Sequencer, at each time signature:** the bar is that many steps long; START begins at step
  1; STOP resets; HOLD silences triggers without moving the step position; a time-signature
  change mid-bar behaves as the reset wiring dictates (the test asserts the behaviour the
  builder read from the drawing, written down in this document's "calls" once read).
- **Step memory:** a button press sets/toggles exactly one cell; row CANCEL clears one row;
  GENERAL CANCEL clears all; lamps follow the cells.
- **Clock:** period falls monotonically as SPEED turns up; the range covers 122-164 ms per step
  with margin; the period is the same at 44.1, 48, 96 and 192 kHz host rates (within one
  simulation sample).
- **Triggers:** each fired step produces one rising edge per selected voice; the pulse width and
  levels at the voice inputs are reported (not asserted: they are what the circuit gives).
- **Block size:** identical output and trigger times for block sizes 1, 7, 64, 512 and 4096;
  a golden hash of a reference render.
- **Real-time:** no allocation in `process()` (checked as Def Box 110 did).

## Approaches considered

1. **Chip-level logic, clock and trigger stages simulated as circuits. Chosen by the user
   (2026-12-01).** Each TTL package is a few lines of C++ following its truth table, wired as
   drawn; the clock oscillator, trigger amplifiers, noise source and output stage run in the
   Def Box 110 solver. Exact in the odd cases (mid-bar time-signature change, CANCEL while
   playing, HOLD, reset timing); tempo range, SPEED curve, Rolling Drum rate and trigger shape
   come from part values. Cost: more code up front and a small circuit running all the time.
2. **A simple step counter with fitted timing.** A step index wrapping at the time signature and
   a 6x16 grid; tempo and trigger timing from formulas fitted to the recordings. Least code, but
   the SPEED range and curve would be guesses (one known tempo, knob position unknown), the
   logic's quirks would be lost, and the Rolling Drum rate would be guessed too.
3. **Gate-by-gate simulation** of every NAND and flip-flop inside the packages. Ruled out: much
   more cost for nothing audible over option 1, since these chips have no timing tricks that
   per-package logic misses.

The sound side follows Def Box 110's circuit-simulation method, the one the user accepted there
(designer's proposal; the user can still choose behavioural models for piece 2).

## Calls made by the designer (open to correction)

- Piece 1 includes no voices, only their slots; the first sound arrives in piece 2.
- RSTOP in clock.cir (the START/STOP contact) is never switched: STOP is modelled logically in `StepCounter::ckGated()`, and C103's START/STOP delay is not modelled. (Task 5/6 modelling, final review)
- The card reader is a later piece; the step cell's B input is kept so it plugs in unchanged.
- SN7413 is modelled only when the card reader arrives (it's only in block 200-300).
- TTL propagation delays are ignored (far below one simulation sample).
- Pot positions are rotation 0-1; tapers from the drawing (SPEED "1MA" read as A/log taper,
  Volume 100 k linear as printed).
- Parameter IDs as listed above.
- `timesig` is one choice of seven, because the buttons sit on one interlocked bank (page 5).
  The logic still models the seven switches as wired, so a combination would do what the
  wiring does, but the parameter never produces one. There is no "none pressed" choice; a
  power-up default of x16 is assumed.
- No `roll` parameter: the Rolling Drum's rate is the SPEED knob's ganged half (Dw901/1).
- The noise source's level is a tuning value for piece 2, not a panel parameter.
- Simulation rate 96 kHz by default, as Def Box 110.
- Transcribed patterns stay outside the repo until the user says otherwise.
- Clock supply: block 100 runs from **+5 V**, not +12 V. Its supply rail joins the +5 V line along the top of the sheet, and the SN7493/SN74154 VCC pins hang on the same rail. Only the TIME lamp uses +12 V. (confirmed in Task 5)
- Clock timing: Tr101's base charges through R102 10 k + R105 (a two-terminal trimmer) + SPEED (a rheostat, wiper tied to its +5 V end); Tr102's half is fixed by R103 100 k (about 35 ms). Simulated: 381 ms per step at speed 0 down to 46 ms at speed 1 with R105 at mid-track, so no trimmer setting is needed for the recordings. (confirmed in Task 5)
- SPEED direction (designer's call, not on the drawing): the active track is R105's end to the wiper, (1 - taperA(rotation)) of 1 MΩ, so turning it up is faster. That puts the recordings' 164 and 122 ms at about 0.90 and 0.94. The other lug order would mean turning it up is slower. (Task 5)
- Tr104 with C103 0.22 µF and R108 10 k is the STOP gate, not a pulse shaper: in STOP the START/STOP contact puts +5 V on R108, Tr104 holds Tr105's base low, and CK sits high (−CK low). (confirmed in Task 5)
- The clock keeps running while stopped: Tr101/Tr102 oscillate all the time, and STOP only gates CK/−CK through Tr104. (confirmed in Task 5)
- CK and −CK: −CK drives the SN7493's CK1 (pin 14), and QA drives CK2 (pin 1), so the count moves on −CK's falling edge (CK rising), one step per CK period. CK drives the SN74154's G1 and G2 (pins 18, 19), so a step line is active only while CK is low. (confirmed in Task 5)
- TIME lamp: Tr123's base is fed through R147 10 k from step line A1 (Tr122's collector), with R146 10 k to ground. Tr123's emitter drives Tr124 through R144 1 k, and Tr124 switches Z90 from +12 V. So the lamp flashes on step 1 of each bar, not on every step. (confirmed in Task 5)
- Counter reset: the time-signature bank is seven DPDT buttons. Each pressed button joins its left pole to the bus on hexagon 1 and its right pole to the bus on hexagon 2; the START/STOP switch's lower contacts pass hexagon 1 to R0(1) (pin 2) and hexagon 2 to R0(2) (pin 3). The poles carry: x16 0 V / 0 V; x15 the SN7420's output on both; x12 QD / QC; x10 QD / QB; x9 QD / QA; x6 QB / QC; x5 QC / QA. So R0(1) and R0(2) are both high exactly at count N (x16 never: it wraps at 16 by itself). (confirmed in Task 6)
- SN7420 C.I 103: pins 1, 2, 4, 5 take hexagons 8, 9, 11, 12, which are the SN7493's pins 8, 9, 11, 12 (QC, QB, QD, QA). Pin 6 feeds pins 9, 10, 12, 13 of the other gate, used as an inverter, so pin 8 is high only at 15. (confirmed in Task 6)
- The reset is asynchronous, not clocked: R0 is level-sensitive, so count N clears itself the moment it's counted. That happens on CK rising, while the SN74154 is off (G1/G2 = CK), so step N+1 never flashes. A button pressed mid-bar acts at once: if the current count already has both of the new button's lines high (x5 at count 13 = 1101, QC and QA both high), the counter clears there and then, and A1 is strobed for the rest of that CK-low half. Otherwise the bar runs on until the count first matches (x10 at count 13: 13 plays, 14 = 1110 clears as it's counted). (confirmed in Task 6)
- START/STOP: in STOP the lower contacts leave R0(1)/R0(2) open. Open TTL inputs read high, so the counter is held at 0 and ignores CK (including the clock's power-up pulse); the upper contacts gate CK high through Tr104 at the same time. START reconnects R0 to the bank, and the first CK-low half strobes step 1. With no time-signature button pressed, R0 would float high in the same way and hold the counter at 0; the parameter never produces that state, and the moment between two buttons on the interlocked bank isn't modelled. (confirmed in Task 6)
- Step drivers Tr107-Tr122 are **NPN**, not PNP: emitters on the hexagon 3 rail, collectors pulled up to +5 V through R128-R143 1 k (the rail that also feeds the SN74154's pin 24), bases through R112-R127 4.7 k from decoder output k to step line A(k+1). A selected (low) output turns its driver off, so its line goes high; with CK high all outputs are high and every line is low. (confirmed in Task 6)
- HOLD (page 2, by the preamp): its right pole's common is hexagon 3, one throw is 0 V and the other is unconnected. So HOLD **opens** the emitter rail, every driver turns off, and **all sixteen step lines go high** (pulled up through R128-R143) while the counter runs on. This corrects the design's reading ("no step line goes high"). Downstream, every row with any step set sees its line held high, so a row can fire once as HOLD goes on and then stays silent until HOLD is released. HOLD's left pole has the preamp input on one throw, 0 V on the other and nothing on its common, so it does nothing as drawn (its purpose is a reading, Task 6; the alternative, that it was meant to mute the preamp input, isn't modelled). (confirmed in Task 6)
- SN7493 supply labels: pin 5 (VCC) runs down, crosses the ground symbol's line without a junction dot, and joins the +5 V rail (R109/R111's, the drivers' collector-load rail). Pin 10 (GND) turns onto the ground symbol. The labels are right; they only sit next to the ground line. This agrees with Task 5's NPN reading of Tr105/Tr106, whose emitters are on the ground rail. (confirmed in Task 6)
- Step cell (page 4, row A steps 15/16, C.I 401): step k uses one SN7474 half with step line A(k+1) and card line B(k+1). CK has R405 4.7 k up to the **+3 V** rail (the boxes on page 4 read +3V and +12V; page 2's supply has a +3 V output); the button's right pole grounds CK while pressed (its other throw is unconnected), and D403 pulls CK low while B is low. D has R401 470 Ω to ground through the left pole at rest; pressed, the left pole moves it to R402 4.7 k from +3 V; D401 feeds it from hexagon C (C1 for row A, from the card reader). Q-bar and PRE are unconnected. So a step button **sets** its cell, on release: CK rises as the right pole leaves ground, while D is still high (left pole still on R402, or between contacts, where an open TTL input reads high); D only returns low when R401 meets ground, after the edge. Pressing again leaves it set; only CANCEL clears. (reading, Task 7: the break-before-make order isn't drawn, but it's the only order in which the button does anything; contact bounce on make may set the cell a moment earlier, while pressed, which isn't modelled. Rejected: toggle, which would need Q-bar on D, and set-while-held, which would need PRE.) (wiring confirmed in Task 7)
- Step cell output: Q drives R407 4.7 k into a node that D404 clamps to step line A, so the node is high only while Q and A are both high (a diode-AND). That node drives the row line through D407 (the diode-OR of the row's sixteen cells) and lamp L401 through R409 3.3 k / Tr401 (BC173C, R909 8.2 k base pull-down, lamp from +12 V). So a set step's lamp lights only while its step line is high: on its step while running, all set lamps under HOLD, and none while stopped. `lamps()` therefore takes the step lines too (`lamps(row, stepLines)`, not the brief's `lamps(row)`). (confirmed in Task 7)
- CANCEL: each row's CLR bus (both CLR pins of all eight packages) has R481 4.7 k up to +3 V; the row's CANCEL switch grounds it through its right pole (its left pole only carries ground), and the bus leaves the sheet on triangle D (D1 for row A). GENERAL CANCEL SW-909 (page 2) is three ganged double changeovers whose six poles ground D1-D6 together. Modelled as press-and-release pulses; a button held through a CANCEL still sets its cell on release. (confirmed in Task 7)
- Card write (unused until the card reader): the A(k+1)/B(k+1) lines run across all six row blocks, while C, D and E are per row. So B(k+1) low pulls CK low through D403 in all six step-k cells, and its return clocks each one's D, which its row's C drives through D401 (R401 holds D low when C is low): a card write rewrites a whole column, setting or clearing each row (`cardWrite(step, cLines)`, bit r = row r's C). (reading, Task 7)
- Power-up: the drawing has no power-on reset for the SN7474s (PRE unconnected, CLR only through CANCEL), so their power-up state is undefined; it is modelled as cleared. (modelling choice, Task 7)
- Row to trigger to voices: row A's line leaves page 4 on hexagon E1, and rows B-F on E2-E6 in order. On page 2, E1-E6 feed the trigger stages Tr501/502 ... Tr511/512 left to right, and stage n's output runs up to select pair n: row A -> E1 -> BASS DRUM/BLOCK 1 (SW910/SW916), B -> E2 -> TIMBAL 1/BLOCK 2, C -> E3 -> CLAVE/TRIANGLE, D -> E4 -> CHARLESTON/TIMBALE 2, E -> E5 -> SNARE/CYMBAL 2, F -> E6 -> CYMBAL 1/ROLLING DRUM. (confirmed in Task 7)
- Trigger amplifiers (block 500): not emitter-coupled Schmitt triggers. Each stage is two grounded-emitter NPN inverters in cascade; the emitter rail is the ground line (it ends on the ground symbol right of Tr512). E1 has R501 22 k to ground and R502 10 k into Tr501's base; Tr501's collector has R503 10 k to +12 V and R504 10 k into Tr502's base; Tr502's collector, with R505 1 k to +12 V, is the trigger line. Stages 2-6 use R507-R511, R512-R516, R517-R521, R522-R526, R527-R531 in the same places (there is no R506). There is no hysteresis and no capacitor, so the trigger line simply follows E: high (+12 V through 1 k) while E is high. Simulated: a 20 ms high on E3 gives a 20.000 ms trigger at 12.000 V (no voice loading it), 0.051 V at rest. This corrects the design's reading (which had R502 to ground, R501 from E and shared emitters). (confirmed in Task 8)
- E's high level comes from the step cell's output path (page 4): the SN7474's Q (VOH 3.4 V, typical) through R407 4.7 k into the node that also feeds the lamp driver (R409 3.3 k, R909 8.2 k, Tr401) and, through D407, E. Modelled as one cell per row, its Q a V source at 0 V or 3.4 V from `rowLines()` (D404's clamp to the step line is already in `rowLines()`, Q AND A); the lamp's own load is left out (Tr401's collector on +12 V). E then sits at 1.16 V, which saturates Tr501. (reading, Task 8: under HOLD several set cells drive a row in parallel, modelled as one; the alternative, an ideal source straight on E, would put 3.4 V there and change nothing downstream.)
- Instrument select: each switch's right pole has three contacts, the trigger line (bottom), the voice's trigger input (middle) and an unconnected top one. Released, the moving contact joins middle and top, so the voice's input is left open; pressed, it joins the voice to the trigger line. The left poles are unconnected. Both switches of a pair hang on the same trigger line, and their middle contacts run up to the voices as in Task 7's mapping. `Triggers::voiceVolts()` is the trigger line while pressed and 0 V while released; `rose()` marks a crossing of 6 V upward, so pressing a switch while its row is high also fires the voice, as the wiring would. Voices that load the trigger line (it has a 1 k source impedance) are piece 2's: the slot passes the unloaded voltage. (confirmed in Task 8; latching still the designer's reading from the panel)
- Noise generator: the noise junction is **Tr613's** emitter-base junction, not Tr611: emitter through R673 470 k from +12 V, base grounded, collector unconnected. C638 47 nF couples it into Tr612 (base divider R678 680 k / R670 47 k, emitter R669 470, collector R671 10 k); Tr611, collector on +12 V, follows Tr612's collector into the trimmer Rt663 10 k, whose wiper is the noise line to the voices (it runs both up-left to the top row's voices and down to the lower row's). C639 ("10mF-35V", 10 uF) with R672 470 sits across the rail. The design's R666 33 k and C635 belong to CYMBAL 1, and its "R672 470 k" is R673 (R672 is the 470 Ω beside C639). Simulated DC: junction 8.16 V, Tr612's collector 9.66 V, Tr611's emitter 9.00 V, noise line 4.50 V; the DC test checks Tr612's collector and Tr611's emitter (Tr613's collector is open). (confirmed in Task 8)
- Noise source model: `INZ` (Gaussian, `setLevel` = RMS amps; xorshift64* seeded through splitmix64, Box-Muller) across `RJ` 1 MΩ for the junction's DC path, which puts the junction near 8 V, about a small NPN's emitter-base breakdown. C638 then couples it in with a corner near 9 Hz. Rt663 is set to mid-track. (designer's call, Task 8: the drawing gives neither the junction's resistance nor the trimmer's setting. Rejected: a low dynamic resistance such as 10 k, which would raise the coupling corner to about 60 Hz. Both are tuned with the level in piece 2.)
- Output stage: the mixing resistors sit **before** the row pots, not after. Each voice drives its own resistor into its row pot's wiper; the pot's top end goes through the row's switched jack (with no plug, its break contact joins it to the bus; a plug takes the row out alone) onto the preamp bus, its bottom to ground. So rotation 1 puts the wiper on the bus and 0 grounds the wiper. Resistors: BASS DRUM R611 33 k, BLOCK 1 R690 82 k; TIMBAL 1 R622 62 k, BLOCK 2 R699 47 k; CLAVE R633 150 k, TRIANGLE R708 47 k; CHARLESTON R640 47 k, TIMBALE 2 R726 47 k; SNARE R650 47 k, CYMBAL 2 R736 47 k; CYMBAL 1 R661 68 k, ROLLING DRUM R742 47 k. DW902-DW907 are 25 k with no taper marked: linear. This corrects the design's reading. (confirmed in Task 8)
- Two voices reach their wiper by a second path too: the SNARE's noise part through C628 and R651 100 k, joining R650 at the wiper side, and R743 100 k from inside the ROLLING DRUM onto R742's wiper end. Both are left to those voices' netlists in piece 2, which hand `Output::setVoice()` one voltage per voice. (reading, Task 8)
- Preamplifier and Volume: the bus has R675 4.7 k to ground and C669 220 nF into Tr634's base (R677 220 k from +12 V, R674 22 k to ground); emitter R676 680; collector R678 10 k (the drawing reuses the number of the noise generator's R678 680 k); C640 ("4,7mF-15V", 4.7 uF) to the top of Dw608 (100 k lin). Dw608's wiper ("Out") goes to the AMPLIFIER OUTPUT jack's tip, and with no plug its break contact passes it on to the headphone amplifier: R801 22 k into the TAA621's pin 7, R802 22 k to pin 5 (ground). Modelled with no plug, so 44 k loads the wiper, and `out()` is the wiper. Simulated: 0.1 V at 1 kHz on BASS DRUM gives 42.4 mV at full row level and volume; volume at 0 is 98 dB down. (confirmed in Task 8; no plug is the drawing's rest state, reading, Task 8)
- Recordings timing check: `pattern_sale` bars 5-8 (x16, step 1 = the first onset after START) sit on a **164.21 ms** grid (fit over 61 onsets, residual 0.6 ms rms, the onset finder's 1 ms frames), so "164 ms" above is that rounded. SPEED 0.904572 gives 164.216 ms and 0.943298 gives 122.003 ms, confirming Task 5's 0.90 and 0.94. With one bar transcribed into the step memory and SPEED set to the 164.21 ms grid, every fired step lands within 1.6 ms of the recording's onset (first onset aligned); at a flat 164.00 ms the error grows 0.21 ms a step, to 4 ms by step 16. (confirmed in Task 10)

## Left to the builder

- Every *(reading)* above: confirm against the scan, write the confirmed reading into this
  document's "calls" section, then code it. In particular: the step cell's button behaviour, the
  74154 strobe phase, the time-signature reset mechanism, HOLD, the E-line to row mapping.
- Netlist names, file names and the exact class split.
- The solver's inductor formulation (trapezoidal companion model, as the capacitor) and the noise
  source's random generator (seeded, repeatable, real-time safe).
- How the logic's event loop is organised, as long as the results are block-size invariant.
- Measuring the demo video's step grid bar by bar.
