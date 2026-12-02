# Engine Skeleton and Sequencer Logic Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A plain C++ engine for Deeko Box that runs the original's clock, trigger amplifiers, noise source and output stage as simulated circuits and its whole TTL sequencer as chip-level logic, with tests and a render tool; no voices yet.

**Architecture:** Def Box 110's modified-nodal-analysis solver (`Circuit`), extended with inductors, current sources and runtime pot values, runs four netlists (clock, triggers, noise, output) at a fixed 96 kHz simulation rate. Per-package TTL models (SN7493, SN74154, SN7420, SN7474) react to the clock netlist's edges inside the same simulation loop. `Machine` ties them together and resamples to the host rate.

**Tech Stack:** C++20, CMake ≥ 3.22, MSVC 2022 (Windows) and GCC (WSL Ubuntu 24.04), no JUCE. Python 3 with numpy/scipy for `tools/voicecheck.py` (run with `python -P`).

**Spec:** `docs/superpowers/specs/2026-12-01-engine-skeleton-design.md` (approved 2026-12-01). Read it before any task. Every *(reading)* there is confirmed against the scan by the task that codes it.

**Source code being copied:** `D:\analogs_drum_machines\defbox110` (call it DB110 below). Copy files, then rename namespace `defbox` → `deeko`. Do not modify DB110.

**Reference material:** `D:\Eko CompuRhythm\reference\ComputeRhythm\` (service manual PDF, recordings, hits). It stays outside the repo: never copy scans, crops, recordings or transcriptions into `deekobox/`. Render manual pages with PyMuPDF (`python -P`, `import pymupdf`; page 2-4 scans are 10000 px wide); crop with PIL.

## Global Constraints

- Namespace `deeko`. Product name "Deeko Box". Never "Eko", "ComputeRhythm" or "Computerhythm" in anything user-visible; comments, netlists and test names may use the original's part references.
- Identity (not used in code yet, do not change): vendor `rommix0`, manufacturer code `DefB`, plugin code `Deko`, bundle `com.defbox.deekobox`, target `DeekoBox`.
- Parameter IDs, fixed forever: `speed`, `volume`, `level1`-`level6`, `sel1a` `sel1b` … `sel6a` `sel6b`, `timesig` (one of 16 15 12 10 9 6 5), `hold`.
- Real-time safe: no allocation, locks or I/O in any `process()`/`step()` path.
- Simulation rate `kSimRate` = 96 kHz for every netlist; host rates 44.1-192 kHz via `Resampler`.
- Block-size invariant: identical output and trigger offsets for any block size.
- Static MSVC runtime (`CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"`), C++20.
- Delete old test executables before claiming a pass (a failed build leaves the previous exe in place).
- Work happens on branch `engine-skeleton`; the user says "Merge it" to land it on `main`.

## Review Focus

- Panel events with offsets outside `[0, n)`: applied at the nearest block edge, never a crash or a lost event (test in Task 9).
- `prepare()` called again (new host rate) while playing: the step memory, time signature and select switches survive; only timing restarts (test in Task 9).
- SPEED at exactly 0 and 1: the clock still oscillates and the netlist's DC point converges (test in Task 5).
- Choosing a shorter time signature while the counter is past the new length (at step 14, press x5): the counter does what the reset wiring does and never sticks or runs away (test in Task 6).
- Pressing a step button on the step that is currently sounding: the cell changes as wired, and the row line gives at most one trigger for that step (test in Task 7).

---

### Task 1: Repo scaffold, solver and resampler copied over

**Files:**
- Create: `.gitignore` (`build/`, `dist/`, `session_memory.json`)
- Create: `CMakeLists.txt`
- Create: `cmake/embed_circuits.cmake` (copy DB110)
- Create: `src/engine/Circuit.h`, `Circuit.cpp`, `Circuits.h`, `Kernels.h`, `KernelsNone.cpp`, `Resampler.h`, `Resampler.cpp` (copy DB110, namespace `deeko`)
- Create: `src/engine/circuits/rc.cir` (placeholder used by the embed test: `R1 in 0 1k` / `C1 in 0 1u`)
- Create: `tests/harness.h` (copy DB110), `tests/engine_tests.cpp`
- Existing: `tools/voicecheck.py`, `docs/superpowers/specs/…`, `docs/superpowers/plans/…`

**Interfaces:**
- Produces: `deeko::Circuit` with DB110's API (`load`, `reset`, `step`, `v`, `node`, `source`, `setSource`, `value`, `dcConverged`), `deeko::kSimRate`, `deeko::PartOverride`, `deeko::circuitText(name)`, `deeko::Resampler` (DB110 API); CMake targets `deeko_engine` (static lib, `src/engine` public include) and `engine_tests` (output in `${CMAKE_BINARY_DIR}`); the `TEST`/`CHECK`/`CHECK_NEAR` harness and the counting `operator new` (`g_news`) in `engine_tests.cpp`.

- [ ] **Step 1: First commit on `main`, then branch.** In `deekobox/`: write `.gitignore`, then `git add tools/voicecheck.py docs .gitignore` and commit "docs: piece 1 design and plan; voicecheck from the skill". Then `git switch -c engine-skeleton`.
- [ ] **Step 2: Copy the files listed above.** Rename `namespace defbox` → `namespace deeko` everywhere; remove references to DB110-only headers. CMake: DB110's lines 1-37 pattern, but **no `gen_kernels` step**: `deeko_engine` is built from the engine sources + embedded circuits + `KernelsNone.cpp` (the solver falls back to its generic planned elimination). Project name `DeekoBox`, version 0.1.0.
- [ ] **Step 3: Carry over DB110's solver and resampler tests** into `tests/engine_tests.cpp`, unchanged except namespace: `harness_runs`, `test_circuit_parse_error`, `test_circuit_rc_step`, `test_circuit_diode_dc`, `test_circuit_ce_amp`, `test_circuit_mfb_bandpass`, `test_circuit_newton_cap`, `test_noise_step_fraction`, `test_inv_astable_period`, `test_trig_idle_and_pulse`, `test_resampler_passband`, `test_resampler_alias`, `test_resampler_low_host_rates`, `test_resampler_latency`, `test_resampler_no_drift`, `test_resampler_odd_rates`, plus DB110's `main()` and `operator new` replacement. Add `test_circuits_embedded`: `CHECK(!circuitText("rc").empty(), …)`.
- [ ] **Step 4: Build and run.**
  Run: `cmake -S . -B build -G "Visual Studio 17 2022" -A x64` then `cmake --build build --config Release --target engine_tests -- -m`, delete nothing yet (first build), then `build/engine_tests.exe`.
  Expected: `ALL PASS (17 tests)`.
- [ ] **Step 5: Commit** "build: engine library, solver and resampler from Def Box 110, tests carried over".

---

### Task 2: Solver extensions: inductor, current source, runtime resistance

**Files:**
- Modify: `src/engine/Circuit.h`, `src/engine/Circuit.cpp`
- Test: `tests/engine_tests.cpp`

**Interfaces:**
- Consumes: Task 1's `Circuit`.
- Produces:
  - Netlist element `L<name> a b henries` (trapezoidal companion model, like the capacitor; backward Euler on the sub-step after a gate edge, like the capacitor). DC: a short (0 V across, current solved).
  - Netlist element `I<name> a b amps`: a current source pushing `amps` from `a` through the element into `b` (SPICE convention). `source(name)` finds it; `setSource(idx, amps)` changes it at once.
  - `void Circuit::setResistance(int idx, double ohms)` and `int Circuit::resistor(std::string_view name) const` (-1 if absent). A change rebuilds the stamp base before the next `step()`; no allocation.

- [ ] **Step 1: Write the failing tests.**
  - `test_circuit_lc_ring`: netlist `I1 0 a 0` / `L1 a 0 100m` / `C1 a 0 100n` / `R1 a 0 100k`; `reset()`, set I1 to 1 mA for one sample then 0, run 0.2 s. Zero-crossing frequency within 0.5% of `1/(2π√(0.1·100e-9))` = 1591.5 Hz; envelope decay time constant within 5% of `2RC` = 20 ms.
  - `test_circuit_inductor_dc`: `V1 a 0 5` / `R1 a b 1k` / `L1 b 0 10m`: after `reset()`, `v(b)` within 1e-6 of 0 V.
  - `test_circuit_current_source`: `I1 0 a 2m` / `R1 a 0 1k`: `v(a)` within 1e-9 of 2 V after `reset()`; after `setSource(idx, 1e-3)` and one `step()`, 1 V.
  - `test_circuit_set_resistance`: `V1 a 0 10` / `R1 a b 1k` / `R2 b 0 1k`: 5 V; after `setResistance(resistor("R2"), 3k)` and one `step()`, 7.5 V within 1e-9; `g_news` unchanged across the call and the step.
  - `test_circuit_parse_error` gains cases: `L1 a 0` (missing value) and `I1 a` fail with a line number.
- [ ] **Step 2: Run, expect the four new tests to fail** (unknown element / missing method).
- [ ] **Step 3: Implement** the three features in `Circuit.cpp`: parse, stamp (dense and planned-sparse paths: an `L` adds an equation row like a V source, or a companion conductance plus history current, the builder's choice as long as `checkAssembly()` still holds), `capUpdate`-style history update, save/restore state for sub-steps.
- [ ] **Step 4: Run all tests.** Expected: `ALL PASS (21 tests)`, including DB110's `test_circuit_*` unchanged.
- [ ] **Step 5: Commit** "feat(solver): inductors, current sources, resistance set at run time".

---

### Task 3: Pot tapers

**Files:**
- Create: `src/engine/Pots.h`
- Test: `tests/engine_tests.cpp`

**Interfaces:**
- Produces: `double deeko::taperLin(double rot)`, `double deeko::taperA(double rot)` (both: rotation 0-1 → fraction of track 0-1, clamped), `struct deeko::Pot { int top, bottom; double ohms; }` and `void deeko::setPot(Circuit&, const Pot&, double fraction)` setting the two resistors (top = (1-f)·R, bottom = f·R, each at least 1 Ω so the matrix stays regular).
- `taperA` is `(exp(k·rot) − 1) / (exp(k) − 1)` with `k = 2·ln 9` (10% of the track at mid rotation; the usual audio-taper model).

- [ ] **Step 1: Failing test `test_pot_tapers`:** `taperA(0)==0`, `taperA(1)==1`, `taperA(0.5)` within 1e-12 of 0.1, monotonic over 101 points, `taperLin(0.25)==0.25`, both clamp `-1 → 0` and `2 → 1`.
- [ ] **Step 2: Run, expect fail.** **Step 3: Implement** in the header. **Step 4: Run, expect pass.**
- [ ] **Step 5: Commit** "feat: pot tapers".

---

### Task 4: TTL package models

**Files:**
- Create: `src/engine/Logic.h`, `src/engine/Logic.cpp`
- Test: `tests/engine_tests.cpp`

**Interfaces:**
- Produces (pure state machines, logic levels as `bool`, `true` = high):
  - `struct SN7493 { uint8_t q = 0; void clockA(bool level); void clockB(bool level); void reset(bool r01, bool r02); bool qa() const; bool qb() const; bool qc() const; bool qd() const; }` (negative-edge clocks; `q` bit 0 = QA … bit 3 = QD; reset while both R0 inputs are high, dominating the clocks; QA → B input wiring is done by the caller, not inside).
  - `uint16_t sn74154(uint8_t abcd, bool g1, bool g2)`: bit k low ⇔ output k selected (active low); all high unless both G inputs are low.
  - `bool sn7420(bool a, bool b, bool c, bool d)`: 4-input NAND (one gate; the package has two).
  - `struct SN7474Half { bool q = false; void set(bool clockLevel, bool d, bool preN, bool clrN); }` (rising-edge clock; active-low preset and clear override the clock; preset and clear both low gives Q = Q̄ = high: represent it with `bool both = true` and `qn()` returning high too).

- [ ] **Step 1: Failing tests** `test_sn7493_counts` (16 negative edges on A with QA wired to B by the test: q goes 1,2,…,15,0; positive edges change nothing), `test_sn7493_reset_dominates` (R01=R02=1 holds q=0 through clock edges; one high is not a reset), `test_sn74154_truth_table` (all 16 × 4 G combinations), `test_sn7420_truth_table` (all 16), `test_sn7474_truth_table` (D captured on rising edge only; preset, clear, both-low case).
- [ ] **Step 2: Run, expect fail.** **Step 3: Implement.** **Step 4: Run, expect pass** (`ALL PASS (27 tests)`).
- [ ] **Step 5: Commit** "feat(logic): SN7493, SN74154, SN7420, SN7474 models".

---

### Task 5: The clock (impulse generator block 100)

**Files:**
- Create: `src/engine/circuits/clock.cir`, `src/engine/Clock.h`, `src/engine/Clock.cpp`
- Test: `tests/engine_tests.cpp`

**Interfaces:**
- Consumes: `Circuit` (Task 2), `Pots.h` (Task 3).
- Produces: `class deeko::Clock { bool prepare(std::string* err); void setSpeed(double rot); bool step(); bool ck() const; double edgeFrac() const; double speedHalf() const; }`. `step()` runs one simulation sample and returns true if the TTL-level CK output crossed 1.4 V in this sample; `ck()` is its level after the sample; `edgeFrac()` is where in the sample it crossed (0-1, from linear interpolation). `speedHalf()` returns the ganged pot's fraction for the Rolling Drum's half (Dw901/1, A taper, same rotation).

- [ ] **Step 1: Read and record.** From page 3 (impulse generator block 100, right of centre), transcribe Tr101-Tr106, R101-R111, C101-C103, R105 (47 k trimmer, start at mid-track), SPEED pot (1 MΩ A, as top/bottom resistors `RSPDa`/`RSPDb`) into `clock.cir`, with a comment per element naming its part reference. Confirm the four *(reading)* items in the spec's "Clock" section (Tr104/C103's role, CK vs −CK into CK1, what the TIME lamp Tr123/Tr124 is driven from, whether the clock runs while stopped) and write each confirmed reading into the spec's "Calls" section in one line.
- [ ] **Step 2: Failing tests.**
  - `test_clock_dc_op`: `prepare()` succeeds, `dcConverged()`, CK settles to a TTL level within 50 ms.
  - `test_clock_period_vs_speed`: measure the CK period (mean of 8 periods after 100 ms settling) at speed 0, 0.1 … 1.0; periods strictly decrease as speed rises; print the table (rotation → ms).
  - `test_clock_covers_recordings`: the range of periods spans at least 110-180 ms per step (the videos' 122 and 164 ms grids with ±10% margin). One step = one CK period (confirm in Step 1; if the counter advances on a different division, adjust the assertion to steps and note it in the spec).
  - `test_clock_speed_extremes` (Review Focus): at rotation exactly 0 and exactly 1, `dcConverged()` and at least 4 CK edges in 4 s.
- [ ] **Step 3: Run, expect fail.** **Step 4: Implement** `Clock` (loads `circuitText("clock")`, `setPot` on speed change, crossing detection on the CK node). **Step 5: Run, expect pass.**
- [ ] **Step 6: If `test_clock_covers_recordings` fails** with a correct transcription, try R105 across its track (it's a factory trimmer) and record the setting that covers the range in the spec; if no setting does, stop and report the measured range to the user before going on.
- [ ] **Step 7: Commit** "feat(clock): impulse generator simulated; SPEED range covers the recordings".

---

### Task 6: Step counter, decoder, time signature, START/STOP and HOLD

**Files:**
- Create: `src/engine/Sequencer.h`, `src/engine/Sequencer.cpp`
- Test: `tests/sequencer_tests.cpp` (add to `engine_tests` in CMake)

**Interfaces:**
- Consumes: Task 4's chip models.
- Produces: `class deeko::StepCounter { void setTimeSig(int n); void setRunning(bool run); void setHold(bool hold); void clock(bool ck); int step() const; uint16_t stepLines() const; }`. `clock()` takes the CK level each time it changes. `step()` is 0-15 (−1 when stopped). `stepLines()` bit k = step line A(k+1) high (after the Tr107-Tr122 drivers; all low when HOLD cuts their rail or the decoder isn't strobed). `setTimeSig` takes 16, 15, 12, 10, 9, 6 or 5 (anything else is ignored).

- [ ] **Step 1: Read and record.** From page 3 (and page 5 for the button bank): the SN7493 wiring (CK1 source, CK2 = QA?, R0 lines), the SN74154 strobe (which clock phase), the time-signature switches and SN7420 (which outputs reset the counter and how), START/STOP, HOLD's rail. Write the confirmed reading into the spec's "Calls" in a few lines, including whether the reset is asynchronous (a glitch at step N+1) or clocked.
- [ ] **Step 2: Failing tests** (in `tests/sequencer_tests.cpp`, driving `clock()` with alternating levels):
  - `test_counter_bar_length`: for each of 16 15 12 10 9 6 5, running from a start, the step sequence over 3 bars is 0…n−1 repeated.
  - `test_counter_start_stop`: stopped → `step() == -1` and no step line ever high; START → the first strobed step is 0; STOP mid-bar then START → begins at 0 again.
  - `test_counter_hold`: HOLD on → `stepLines()` stays 0 while `step()` keeps advancing; HOLD off → lines resume on the current step.
  - `test_counter_step_lines_one_hot`: whenever `stepLines() != 0` it has exactly one bit, equal to `1 << step()`, and only during the strobe phase confirmed in Step 1.
  - `test_counter_shorter_timesig_mid_bar` (Review Focus): at step 13, `setTimeSig(5)`; the counter behaves as the Step 1 reading says (assert that exact sequence) and within 16 clocks is cycling 0…4.
- [ ] **Step 3: Run, expect fail.** **Step 4: Implement** `StepCounter` by wiring the chip models as the drawing does (no shortcut counters). **Step 5: Run, expect pass.**
- [ ] **Step 6: Commit** "feat(sequencer): counter, decoder, time signature, start/stop, hold as wired".

---

### Task 7: Step memory (impulse selectors block 400)

> Note: Rulings 16/18 (`lamps(row, stepLines)`, `cardWrite(step, cLines)`) and 19 (block 500 = cascaded inverters, `triggers.cir`) superseded the signatures and text below.

**Files:**
- Modify: `src/engine/Sequencer.h`, `src/engine/Sequencer.cpp`
- Test: `tests/sequencer_tests.cpp`

**Interfaces:**
- Consumes: `SN7474Half` (Task 4), `StepCounter::stepLines()` (Task 6).
- Produces: `class deeko::StepMemory { void button(int row, int step, bool down); void cancelRow(int row); void cancelAll(); void cardWrite(int row, int step, bool bit); uint16_t lamps(int row) const; uint8_t rowLines(uint16_t stepLines) const; }`. Rows 0-5 = A-F, steps 0-15. `rowLines()` bit r high ⇔ row r's diode-OR output is high for these step lines. `cardWrite` is the B-line input, implemented as wired but unused until the card reader piece.

- [ ] **Step 1: Read and record.** From page 4, row A, steps 15/16 (D401-D408, R401-R410, C.I 401, Tr401/Tr402, L401/L402): how the button drives the 7474 (toggle, set, set-while-held), how A15 and the flip-flop gate the row line (diode-AND vs clock), how CANCEL and GENERAL CANCEL (SW-909, R481) clear it, and which hexagon goes to which E line. Write the confirmed reading into the spec's "Calls".
- [ ] **Step 2: Failing tests.**
  - `test_memory_button`: one press changes exactly one cell as Step 1 says; `lamps()` follows; other 95 cells untouched.
  - `test_memory_cancel`: `cancelRow(2)` clears row C only; `cancelAll()` clears all six.
  - `test_memory_row_lines`: with cells (row 0, step 3) and (row 4, step 3) set, `rowLines(1 << 3) == 0b010001`; `rowLines(1 << 4) == 0`; `rowLines(0) == 0`.
  - `test_memory_press_on_current_step` (Review Focus): with the step line for step 3 high, pressing (row 1, step 3) changes the cell as wired, and across that step the row line rises at most once.
- [ ] **Step 3: Run, expect fail.** **Step 4: Implement.** **Step 5: Run, expect pass.**
- [ ] **Step 6: Commit** "feat(sequencer): six-row step memory with buttons and cancels".

---

### Task 8: Trigger amplifiers, select switches, noise source, output stage

> Note: Rulings 16/18 (`lamps(row, stepLines)`, `cardWrite(step, cLines)`) and 19 (block 500 = cascaded inverters, `triggers.cir`) superseded the signatures and text below.

**Files:**
- Create: `src/engine/circuits/triggers.cir` (six Schmitt stages, one netlist), `src/engine/circuits/noise.cir`, `src/engine/circuits/output.cir`
- Create: `src/engine/Triggers.h/.cpp`, `src/engine/Noise.h/.cpp`, `src/engine/Output.h/.cpp`
- Test: `tests/engine_tests.cpp`

**Interfaces:**
- Consumes: `Circuit`, `Pots.h`.
- Produces:
  - `enum deeko::Voice { BassDrum, Block1, Timbal1, Block2, Clave, Triangle, Charleston, Timbale2, Snare, Cymbal2, Cymbal1, RollingDrum, kVoices };` (in `Triggers.h`), with `constexpr int kPairOf[kVoices]` and `constexpr bool kLowerOf[kVoices]` from the spec's select table (pair 0 = BASS DRUM/BLOCK 1 … pair 5 = CYMBAL 1/ROLLING DRUM).
  - `class Triggers { bool prepare(std::string* err); void setRowLines(uint8_t lines); void setSelect(int pair, bool upper, bool lower); void step(); double voiceVolts(Voice v) const; uint16_t rose() const; }`. Row lines become V sources (0 V / logic-high volts from the Step 1 reading) at E1-E6; `voiceVolts` is the select switch's output (0 V when that switch is off); `rose()` bit v set when voice v's trigger crossed half the supply upward in this sample. The E-line-to-pair mapping comes from Task 7's reading.
  - `class Noise { bool prepare(std::string* err, uint64_t seed = 1); void setLevel(double amps); void step(); double volts() const; }`: a seeded Gaussian generator (xorshift64* plus Box-Muller, no allocation) drives the `I` source standing in for Tr611's junction, in parallel with a resistor for its DC path (spec "Noise generator"); `volts()` is the node that feeds the voices.
  - Together these are the spec's **voice slot**: piece 2's voice netlists read `Triggers::voiceVolts(v)` and `Noise::volts()` and write `Output::setVoice(v, …)`.
  - `class Output { bool prepare(std::string* err); void setVoice(Voice v, double volts); void setRowLevel(int pair, double rot); void setVolume(double rot); void step(); double out() const; }`: voice inputs as V sources at the row pots DW902-DW907 (25 k, linear unless the drawing says otherwise), bus resistors, preamp Tr634, Volume Dw608 (100 k linear).

- [ ] **Step 1: Read and record.** Transcribe block 500 (page 2 bottom left), the select switches SW910-SW921 and their E wiring (page 2 middle), the noise generator (page 2 top right) and the preamp and row pots (page 2 right and middle). Confirm the *(reading)* items in the spec's "Trigger amplifiers", "Instrument select", "Noise generator" and "Output stage" sections; write them into "Calls".
- [ ] **Step 2: Failing tests.**
  - `test_triggers_dc_op`: `dcConverged()`, all `voiceVolts` near 0 with row lines low.
  - `test_triggers_one_edge_per_selected_voice`: pair 2 with upper on, lower off; a 20 ms high on E3 gives exactly one `rose()` for Clave and none for Triangle; both on → one each; print the pulse width and peak volts at the voice input.
  - `test_noise_source_flat`: the generator alone (before the circuit), 2 s at 96 kHz: 1/3-octave band levels 20 Hz-20 kHz within ±1 dB of their mean; RMS doubles within 1% when `setLevel` doubles; same seed → identical samples, different seed → different.
  - `test_noise_dc_op`: `dcConverged()`, Tr612/Tr613 collector voltages strictly between 1 V and 11 V.
  - `test_output_dc_and_gain`: zero inputs → `out()` settles to a constant (its DC, removed by the caller); a 1 kHz 0.1 V sine at `BassDrum` gives a nonzero output whose amplitude falls monotonically as `setRowLevel(0, …)` goes 1 → 0 and as volume goes 1 → 0; volume 0 → amplitude < −80 dB of volume 1.
- [ ] **Step 3: Run, expect fail.** **Step 4: Implement** the three blocks. **Step 5: Run, expect pass.**
- [ ] **Step 6: Commit** "feat: trigger amplifiers, select switches, noise source and output stage simulated".

---

### Task 9: Machine: everything in one process() call

**Files:**
- Create: `src/engine/Machine.h`, `src/engine/Machine.cpp`
- Test: `tests/engine_tests.cpp`

**Interfaces:**
- Consumes: `Clock`, `StepCounter`, `StepMemory`, `Triggers`, `Noise`, `Output`, `Resampler`.
- Produces: the spec's `Controls`, `PanelEvent` and `Machine` (spec "Engine interface"), plus `struct deeko::Fired { int offset; Voice voice; };`, `const Fired* Machine::lastTriggers(int& count) const` (up to `kMaxFired = 1024` per call), `uint16_t stepLamps(int row) const`, `int currentStep() const`, `bool timeLamp() const`, `bool running() const`, `int latencySamples() const`.
- Loop: per host sample, run `Resampler::need()` simulation samples: Clock → (on an edge) `StepCounter::clock` → `StepMemory::rowLines` → `Triggers::setRowLines`, `step()` → record `rose()` bits as `Fired` at the current host offset → `Noise::step()` → `Output::step()` (voice inputs 0 V until piece 2) → push `out()` minus its prepared DC. Panel events apply before the simulation samples of their host offset; offsets are clamped to `[0, n-1]`. `timeLamp()` follows the reading from Task 5.

- [ ] **Step 1: Failing tests.**
  - `test_machine_plays_a_pattern`: x16, speed for a 164 ms step (find the rotation by bisection on Task 5's clock with a 0.5 ms tolerance and print it), cells (row 0: steps 0, 4, 8, 12) and (row 4: steps 2, 10), BassDrum and Snare selected: over 2 bars, `Fired` times are the expected steps × period (± 1 host sample) with the right voices.
  - `test_machine_block_size_invariance`: identical `Fired` lists and identical output samples for blocks 1, 7, 64, 512, 4096.
  - `test_machine_same_timing_every_rate`: the same pattern at 44.1, 48, 96 and 192 kHz: `Fired` times in seconds agree within one simulation sample (1/96000 s) plus one host sample.
  - `test_machine_no_alloc_in_process`: `g_news` unchanged across 100 process() calls with events.
  - `test_machine_event_offsets_clamped` (Review Focus): events at offsets −5 and n+10 are applied at 0 and n−1; no crash; the step memory reflects both.
  - `test_machine_reprepare_keeps_state` (Review Focus): set cells, time signature 12 and selects; `prepare(96000)` again; lamps, time signature and selects unchanged.
  - `test_machine_golden`: FNV-1a hash of 4 s of output plus the `Fired` list for a fixed pattern; pin the value printed on the first green run (as DB110's golden test does).
- [ ] **Step 2: Run, expect fail.** **Step 3: Implement.** **Step 4: Run, expect pass.**
- [ ] **Step 5: Commit** "feat: Machine ties clock, sequencer, triggers, noise and output together".

---

### Task 10: Render tool and the recordings check

**Files:**
- Create: `tools/render.cpp` (add `render` executable to CMake, output in `${CMAKE_BINARY_DIR}`)
- Test: run by hand against the recordings (outside the repo)

**Interfaces:**
- Consumes: `Machine`.
- Produces: `render <pattern.txt> <seconds> <out.wav> [--speed R | --step-ms M] [--timesig N]`. Pattern file: 6 lines, one per row A-F, 16 characters each (`x` = set, `.` = clear), then optional lines `sel <pair 1-6> <a|b|ab>`. Writes a 44.1 kHz mono WAV with a 1 ms full-scale click per fired voice (until voices exist) and prints one line per trigger: `time_s voice`. `--step-ms` finds the speed by the same bisection as Task 9.

- [ ] **Step 1: Implement** the tool (no test target: it is the check below).
- [ ] **Step 2: Transcribe one bar of the sale pattern** into `D:\Eko CompuRhythm\reference\ComputeRhythm\patterns\sale_bar1.txt` (outside the repo) from `hits/pattern_sale` and the solo runs: use `hits/index.csv` onset times and the `hits/README.md` voice table; note which rows/voices you could not place.
- [ ] **Step 3: Run** `build/Release/render.exe ../reference/ComputeRhythm/patterns/sale_bar1.txt 6 ../reference/ComputeRhythm/patterns/sale_bar1_triggers.wav --step-ms 164`, then compare its trigger times with the recording's onsets for the same bar (first onset aligned): every transcribed hit within 2 ms. Report the table (step, voice, recording s, ours s, difference ms) in the task report.
- [ ] **Step 4: Linux build.** From PowerShell: `wsl -d Ubuntu -- bash -lc 'cmake -S "/mnt/d/Eko CompuRhythm/deekobox" -B ~/deekobox-build -DCMAKE_BUILD_TYPE=Release && cmake --build ~/deekobox-build --target engine_tests render -j12 && ~/deekobox-build/engine_tests | tail -1'`. Expected: `ALL PASS (N tests)` with the same N as Windows.
- [ ] **Step 5: Final Windows check.** Delete `build/Release/engine_tests.exe` and `build/engine_tests.exe`, rebuild, run. Expected: `ALL PASS`.
- [ ] **Step 6: Commit** "tools: render a pattern to trigger clicks; recordings timing check" and report to the user: test count, the SPEED rotations for 122 and 164 ms, the timing table, and every reading confirmed or corrected in the spec. Do not merge; the user says "Merge it".
