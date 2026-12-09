# CPU: design

Piece 4, an engine piece. Branch `cpu`. Approved by the user: 2x real time on one core (2026-12-09), approach 1
(cheap passes first, measured one by one).

## Why

The app and plugin come next, and the engine can't keep up yet: with all twelve voices sounding, one second of
audio takes 1.0-1.2 s to render (48 kHz, 512-sample blocks, Windows Release), so a plugin would crackle. The user
wants it to play every voice without crackling and to sound exactly as it does now.

## Goals

- **Busy case at 2x real time on one core:** `test_voices_cpu_report`'s sounding case (every select pressed, every
  cell set, the 164 ms grid, all twelve struck every step) renders in at most 0.5 s per second of audio, Windows
  Release, 48 kHz, 512-sample blocks (user's call). Linux measured and reported too.
- **No block over its budget:** in that busy run, the slowest 512-sample block renders in less than its own
  duration (10.7 ms). A plugin crackles on its worst block, not its average. The slowest 64-sample block is reported,
  not bounded (designer's call: hosts at 64 samples are rare, and piece 1 found clock-flip-plus-edge blocks at
  154-228% there).
- **Idle at 10x real time or better** (at most 0.1 s per second; today 0.25-0.30). Designer's call: the skill's 50x
  for an idle engine isn't reachable while the clock runs as a circuit (0.048 alone), and the clock stays a circuit.
- **Sound unchanged.** Each optimisation either keeps the golden machine hash on both platforms (bit-identical) or
  stays within -60 dB of the reference render (below) and the hash is re-pinned with the reason in the commit. One
  that can't goes to the user as an A/B or is dropped.
- **The ROLLING DRUM is judged by ear, once.** Its timer free-runs, so a last-bit change shifts its phase (MSVC and
  GCC already differ there) and a sample-by-sample null can't pass even when nothing audible moved. The null test
  holds the mix with the roll released to -60 dB; the roll alone gets a structural check (hits per roll, mean hit
  period within 1%, peak within 0.5 dB of the reference). At the end, one A/B of the roll (reference vs optimised,
  in the busy pattern) goes to the user, covering every step at once (designer's call: one listening round, not
  one per step).

## Non-goals

- A second thread (user chose one core).
- A lower simulation rate for any block, or a cheaper non-circuit model of the clock or trigger lines (both change
  the sound or the timing; approach 3 was set aside).
- Changing any netlist or part value.
- Reduced netlists (the DK method): only if approach 1 misses 2x, and then as its own short design brought to the user.
- Instruction-set flags (`/arch:AVX2`, `-march`): they raise the plugin's minimum CPU and, with fused
  multiply-adds, change the answer's bits. The baseline x86-64 build stays. Link-time optimisation is allowed if it
  pays (it doesn't change the arithmetic).
- The app/plugin carry-overs (re-prepare advancing the counter, `process()` before `prepare()`, thread-safe bank).

## Anti-goals

- A speed-up that holds on today's tests but not on a pattern that keeps every block awake.
- Allocation or locks in `process()`.
- Output that changes with block size beyond what the existing invariance tests allow.

## Where the time goes (measured 2026-12-09)

Machine, Windows, `test_voices_cpu_report`: all twelve sounding 1.0-1.2x of a core, idle 0.25-0.30x.

Each circuit stepping alone with its inputs held (Linux, share of one core, Newton passes per sample):

| Circuit | Unknowns | Share | Passes | Non-linear parts |
|---|---|---|---|---|
| Trigger lines | 50 | 0.117 | 1.00 | 24 (transistors, diodes) |
| ROLLING DRUM | 40 | 0.153 | 1.56 | astable, `jump()` |
| Clock | 15 | 0.048 | 1.07 | 6 |
| SNARE | 23 | 0.048 | 1.00 | |
| Output stage | 29 | 0.038 | 1.00 | 1 op-amp |
| Noise | 19 | 0.033 | 1.00 | 2 |
| BASS DRUM / CYMBAL 1 | 14 | 0.025 / 0.034 | 1.00 | |

Every pass assembles and factorises the whole matrix, even when nothing in the circuit has changed. The solver
already has Def Box 110's constant stamp base, compact planned entries, `exp()` reuse and device indices, and its
hook for generated kernels (`Kernels.h`, `findKernel`), but links `KernelsNone.cpp`, so no kernel is ever found.

## Approaches

1. **Chosen: cheap passes first, measured one by one, stop at 2x.** Remove solves of circuits that haven't changed,
   switch on the generated kernels, reuse factorisations, then cut Newton passes on the busy voices if still short.
2. Reduced netlists (DK method): the biggest single win, but a second solver with delicate maths. Fallback only.
3. A plain-logic model of the clock and trigger lines: fast, but drops the circuit where the trigger pulse shape
   feeds the voices. Set aside.

## Design

Measurement and the null test come first, so every later step is judged by them.

1. **Measurement.**
   - `test_voices_cpu_report` also prints the slowest 512-sample block of the busy run (and a 64-sample busy run's
     slowest block), and gains the bounds above as checks in Release builds only (Debug prints). Guards sit at the
     goal, not at 70-75% of a measured number (designer's call: the goal is what matters to the user; the skill's
     70-75% rule is for guarding a speed already reached, and is applied once the goal is met if the measured
     number has real headroom).
   - A scratch per-circuit profile (as in the table) is rerun after each step and quoted in the commit message.
     It stays outside the repo.
2. **Reference and null test.** `Machine::setReference(bool)`: every circuit in the machine solves as today's
   code did before this piece (each optimisation below has an off switch it sets). New `test_cpu_null`: the busy
   pattern for 4 s and the golden pattern for 4 s, rendered optimised and reference, each within -60 dB of the
   reference's peak (max absolute difference). Reference mode is not `Circuit::setReference` (the dense solver):
   that changes the answer's last bits and turns off prediction, so it isn't "today's render".
3. **Generated kernels.** Port Def Box 110's `tools/gen_kernels.cpp` and its CMake wiring: a generator built from
   the engine's sources with `KernelsNone.cpp`, writing `gen/Kernels.cpp` for every embedded netlist that has a
   sparse plan; the engine library drops `KernelsNone.cpp` (`REMOVE_ITEM`) and links the generated file. Expected
   bit-identical (the same arithmetic in the same order); the golden hash must not move. A test checks every
   machine circuit runs generated (`Circuit::generated()`).
4. **Trigger lines solve only on change.** The trigger netlist has no capacitors or inductors, so its solution is a
   function of the six row lines alone. `Triggers::step()` skips the solve when no row line changed since the last
   converged solve (and the per-sample `rowLines()` / `setRowLines` recompute is cached on the counter's step lines
   and the step memory). Not bit-identical: today each sample's one Newton pass nudges the last bits, which reach
   the voices through `setTrigger`; judged by the null test, hash re-pinned.
5. **Reuse the factorisation when the matrix is unchanged.** When nothing the matrix depends on has moved since
   the last factorisation (step size and rule, resistances, and no D, Q or op-amp outside its linear part whose
   linearisation changed), solve with the stored factors: one substitution instead of assemble + factor. Covers
   the output stage and the linear stretches of the voices. Details are the builder's (how "unchanged" is tracked;
   whether a junction-voltage threshold, i.e. modified Newton, pays on the non-linear circuits), measured and
   null-tested.
6. **Only if still short of 2x or the worst block: fewer Newton passes** on ROLLING DRUM and the busy voices: use
   `predict()` only when `beLeft == 0` (piece 2's carry-over), a better start across the roll's `jump()`, and
   whatever the profile then points at.

Each step is its own commit, kept only if it pays (measured) and passes the null test; one that doesn't pay is
reverted and noted in the plan's ledger. The work stops once the goals are met.

**If a goal is still missed after step 6:**
- 2x missed: stop and bring the user the reduced-netlist design (approach 2).
- The worst block missed: find which sample costs it. If it is `jump()` (its worst case is about 7.7e5 Newton
  iterations in one sample), capping its work changes the answer whenever the cap is hit, so that goes to the user
  as a decision with an A/B, not built on the designer's say.
- Idle missed: reported in the final table with what is left (the clock is the floor); not escalated.

Timings: the busy and idle figures are the best of three runs, and the slowest block is the minimum over three
deterministic runs of each block's time (designer's call: an OS interrupt then can't fail the guard, while a block
that is really slow is slow in every run).

## Tests

- `test_cpu_null` (new, above); `test_machine_golden` stays, re-pinned only by a step that changes the answer.
- `test_voices_cpu_report`: the busy, worst-block and idle bounds (Release only).
- Generated kernels: every machine circuit runs generated; the generic and generated paths agree bit for bit on
  each netlist for a short render (the existing `setGenerated(false)` switch).
- Each optimisation's off switch: optimised and reference agree within the null bound on that circuit alone.
- Every existing test stays green on Windows and Linux; CPU timings are taken with nothing else building.

## Calls made by the designer

- The slowest-block goal at 512 samples, 64 reported only.
- Idle at 10x, not the skill's 50x.
- Guards at the goals themselves.
- `Machine::setReference` as today's code, not the dense solver.
- Steps 3-5 in that order (cheapest and safest first); step 6 only if needed.
- The roll held out of the sample-by-sample null, checked structurally, and one A/B at the end.
- No instruction-set flags; LTO allowed.
- Timings as the best or minimum of three runs; a `jump()` cap only on the user's say.

## Listening

- 2026-12-09: the ROLLING DRUM and TRIANGLE A/Bs (reference then optimised, three times; `roll_ab.wav`,
  `triangle_ab.wav` under `reference/ComputeRhythm/renders/cpu/`). The user: "they sound the same." Accepted.

## Done

Busy at 2x or better and no 512-sample block over budget on Windows, idle at 10x, Linux measured, the null test
green, every test green on both platforms, a table of before and after in the final message.
