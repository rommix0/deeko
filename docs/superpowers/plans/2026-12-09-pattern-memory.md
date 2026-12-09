# Pattern Memory Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A 16-slot pattern bank in the engine: the step memory plays one slot, switches land at the bar's end, and the bank saves to and loads from a small block of bytes.

**Architecture:** A plain `PatternBank` (grids plus the playing slot) with its byte format, in a new `Pattern.h/.cpp`. `Machine` moves grids between it and `StepMemory`: the flip-flops stay the live copy of the playing slot, and a slot loads through `StepMemory::cardWrite`, one column per step. Two new sample-placed `PanelEvent` kinds drive it.

**Tech Stack:** C++20, CMake, the repo's own test harness (`tests/harness.h`), no JUCE.

**Spec:** `docs/superpowers/specs/2026-12-09-pattern-memory-design.md`

## Global Constraints

- Engine code is plain C++, no JUCE. `process()` and the events run on the audio thread: no allocation, locks or I/O (`test_machine_no_alloc_in_process` holds this).
- 16 slots, empty at start. A slot holds a grid only: 6 rows x 16 steps, bit k of a row = step k+1 set.
- Byte format version 1, 198 bytes: `"DKPM"`, version byte `1`, playing slot (0-15), then slot 0 row 0 .. slot 15 row 5, each 16-bit little-endian. A pending switch isn't saved. Wrong size, wrong magic, a version other than 1, or a playing slot above 15 is rejected and leaves the bank as it was.
- The golden machine hash (`test_machine_golden`, MSVC 0xc8bab9e744fce07a, GCC 0xf914aa5601f421ad) must not move.
- Build/test as in `D:\Eko CompuRhythm\CLAUDE.md`, on Windows and Linux (WSL, run from PowerShell). Delete the old test executable before building, so a failed build can't report a stale ALL PASS.
- Keep each file's own line endings (`Sequencer.h` is LF; `Machine.h/.cpp`, `CMakeLists.txt` are CRLF); new files CRLF.
- Never "Eko", "ComputeRhythm" or "Computerhythm" in anything user-visible.

## Review Focus

- A switch picked while running, then STOP before the bar ends: the switch lands at STOP (stopped switches land at once). Test in Task 2.
- A host resending the same `SelectSlot` every block, or picking back the playing slot: the pending pick stays the last one; picking the playing slot cancels it. Test in Task 2.
- A damaged or truncated saved block (a project from a newer build, a corrupt file): rejected, the bank untouched. Test in Task 1 and Task 2.
- Re-prepare at a new sample rate (the host changes rate): the bank and the playing slot survive. Test in Task 2.
- The moment a switch lands doesn't depend on the host's block size. Test in Task 2.

---

### Task 1: PatternBank and its byte format

**Files:**
- Create: `src/engine/Pattern.h`, `src/engine/Pattern.cpp` (picked up by the engine's `file(GLOB)`)
- Create: `tests/pattern_tests.cpp`
- Modify: `CMakeLists.txt:21` (add `tests/pattern_tests.cpp` to `engine_tests`)

**Interfaces:**
- Produces (namespace `deeko`, in `Pattern.h`):
  - `struct Grid { uint16_t row[6] {}; bool operator==(const Grid&) const = default; };`
  - `struct PatternBank { static constexpr int kSlots = 16; std::array<Grid, kSlots> slot {}; int playing = 0; };`
  - `constexpr size_t kBankBytes = 198;`
  - `std::array<uint8_t, kBankBytes> saveBank(const PatternBank& b);`
  - `bool loadBank(PatternBank& b, const uint8_t* p, size_t n);` all or nothing.

- [ ] **Step 1: Write the failing tests** in `tests/pattern_tests.cpp` (header comment, `#include "harness.h"`, `#include "Pattern.h"`):
  - `test_bank_round_trip`: fill every slot with a distinct pattern (`row[r] = uint16_t(0x1111 * (s + 1) ^ (r << 12) ^ s)`), `playing = 11`; save, load into a fresh bank; `CHECK` every grid equal and `playing == 11`.
  - `test_bank_format`: an empty bank with `playing = 3`, slot 2 row 4 = `0xA55A`. `CHECK` bytes 0-3 are `'D','K','P','M'`, byte 4 is 1, byte 5 is 3, and the two bytes at `6 + (2 * 6 + 4) * 2` are `0x5A, 0xA5`.
  - `test_bank_rejects_bad_blocks`: start from a valid saved block; each of these is rejected (`loadBank` false) and leaves a target bank (pre-filled with a known pattern, `playing = 5`) unchanged: size 197, size 199, magic `"DKPX"`, version 0, version 2, playing slot 16.

- [ ] **Step 2: Build and run** `engine_tests test_bank` (the filter matches a substring of the test name): expect a build failure (`Pattern.h` missing).

- [ ] **Step 3: Implement** `Pattern.h/.cpp` as in Interfaces. `loadBank` checks everything before writing anything.

- [ ] **Step 4: Run** `engine_tests test_bank`: expect the three tests to pass. Then the whole suite on Windows: `ALL PASS (111 tests)`.

- [ ] **Step 5: Commit** `pattern: PatternBank and its byte format`.

---

### Task 2: The machine plays the bank

**Files:**
- Modify: `src/engine/Machine.h`, `src/engine/Machine.cpp`
- Modify: `tests/pattern_tests.cpp` (machine tests), `tests/engine_tests.cpp:1303` (the no-alloc test's events)

**Interfaces:**
- Consumes: Task 1's `Grid`, `PatternBank`, `kBankBytes`, `saveBank`, `loadBank`; `StepMemory::cardWrite(step, cLines)` and `StepMemory::lamps(row, 0xFFFF)` (existing).
- Produces, in `Machine.h`:
  - `PanelEvent` gains kinds `SelectSlot` and `CopySlot`, and trailing fields `int slot = 0, to = 0;` (`SelectSlot` uses `slot`; `CopySlot` copies `slot` onto `to`). Existing aggregate initialisers stay valid. Out-of-range slots are ignored.
  - `int playingSlot() const;` `int pendingSlot() const;` (-1 for none) `uint16_t slotSteps(int slot, int row) const;` (the playing slot reads the flip-flops; out of range reads 0).
  - `std::array<uint8_t, kBankBytes> saveBank() const;` (the playing slot from the flip-flops; the stored bank isn't changed)
  - `bool loadBank(const uint8_t* p, size_t n);` (on success the playing slot loads into the flip-flops at once and a pending switch is cleared; on failure nothing changes). Neither is for the audio thread while it runs; say so in the header.

Behaviour (the spec's Design section is binding):
- `SelectSlot` to the playing slot clears a pending switch. Otherwise, while running it sets the pending slot (the last pick wins); while stopped it switches at once.
- A switch: the flip-flops' grid is stored into the playing slot, then the new slot loads through 16 `cardWrite(k, cLines)` calls (bit r of `cLines` = row r's bit k), the pending slot clears.
- Inside the simulation loop, read `counter.step()` before `counter.clock(...)`; if a slot is pending and the step went from above 0 to 0, switch before `setRowLines`.
- `Stop`: after stopping the counter, a pending switch lands at once.
- `CopySlot` with `slot == to` does nothing. The source is the flip-flops if `slot` is playing, else the stored grid. Onto the playing slot it loads the flip-flops at once; onto another slot it stores the grid.
- `prepare()` keeps the bank, the playing slot and a pending switch, as it keeps the step memory.

- [ ] **Step 1: Write the failing tests** in `tests/pattern_tests.cpp`. Each prepares its own `Machine` at 48 kHz (`std::make_unique`). A local helper sets a cell: a press then a release event, applied with a short `process()`. Steps below are indexes 0-15, as `PanelEvent::step` and `currentStep()` count them.
  - `test_slots_keep_their_grids`: stopped; set row A index 0 in slot 0; select slot 1 (lands at once: `playingSlot() == 1`, `storedSteps(0) == 0`); set row E index 3; select slot 0: `storedSteps(0) == 1`, `storedSteps(4) == 0`, `slotSteps(1, 4) == 1 << 3`, `slotSteps(0, 0) == 1`. Out-of-range `SelectSlot` (-1, 16) leaves `playingSlot() == 0`; `slotSteps(16, 0) == 0`.
  - `test_switch_lands_at_bar_end`: for time signatures 16 and 12, SPEED 1.0, BASS DRUM selected on row A, SNARE on row E. Slot 1: row A index 0. Slot 0: row E index 3. Playing slot 0, START, process one host sample at a time. When `currentStep()` first reads 1, `SelectSlot 1`. `CHECK`: `pendingSlot() == 1` and `playingSlot() == 0` on every sample until `currentStep()` reads 0 again; on that sample `playingSlot() == 1`; the SNARE fires once (index 3 of the old slot, before the wrap); the first BASS DRUM fires on a sample whose `currentStep()` is 0 and after the wrap, and none fires before it.
  - `test_switch_block_size_invariant`: the bar-end run at time signature 16 rendered in blocks of 1, 7 and 512 (the select as an event at the same absolute sample): the same `Fired` list (absolute samples) and the same output.
  - `test_switch_pick_rules`: running; `SelectSlot 2` then `SelectSlot 3` in one block: `pendingSlot() == 3`; `SelectSlot 0` (playing): `pendingSlot() == -1`; `SelectSlot 3` repeated over 5 blocks stays pending; `Stop`: `playingSlot() == 3`, `pendingSlot() == -1`. Stopped: `SelectSlot 4` lands at once.
  - `test_copy_slot`: stopped, slot 0 playing with row A index 0. `CopySlot 0 -> 5`: `slotSteps(5, 0) == 1`, the flip-flops unchanged. Set slot 7's grid (select 7, set row C index 9, select 0). `CopySlot 7 -> 0`: `storedSteps(2) == 1 << 9`, `storedSteps(0) == 0` at once. `CopySlot 3 -> 3` and out-of-range copies change nothing.
  - `test_machine_bank_save_load`: fill three slots, leave slot 2 playing with an edit made after the last switch, leave a switch to slot 6 pending (running). `saveBank()` into a fresh prepared `Machine`'s `loadBank`: `playingSlot() == 2`, `pendingSlot() == -1`, every `slotSteps` equal, `storedSteps` shows slot 2's grid including the late edit. A bad block (wrong size) returns false and changes nothing. Re-`prepare(96000)` keeps the bank, the playing slot and the pending slot.
  - In `tests/engine_tests.cpp` `test_machine_no_alloc_in_process`: add `SelectSlot` (slot 1), `CopySlot` (0 to 2) and a second `SelectSlot` (slot 0) to the event array, so switches run inside the no-allocation check.

- [ ] **Step 2: Build and run** `engine_tests test_s` and `engine_tests test_copy` and `engine_tests test_machine_bank`: expect build failures (the new kinds and methods don't exist).

- [ ] **Step 3: Implement** the Interfaces and Behaviour above in `Machine.h/.cpp`. Keep the pending slot as a `Machine` member (it isn't saved). Update the comments on `PanelEvent` and `prepare()`.

- [ ] **Step 4: Run** the new tests, then the whole suite on Windows and on Linux: `ALL PASS (117 tests)` on both, and `test_machine_golden` prints its pinned hash unchanged on each.

- [ ] **Step 5: Commit** `machine: play the pattern bank, switch at the bar's end`.

- [ ] **Step 6: Record the piece** in `D:\Eko CompuRhythm\CLAUDE.md` (outside the repo, not committed): a "Piece 3 (pattern memory)" section with where the spec and plan are, the test count, and the carry-overs to the app/plugin piece (slot picker, program change or automation, `saveBank`/`loadBank` off the audio thread need a safe hand-over).
