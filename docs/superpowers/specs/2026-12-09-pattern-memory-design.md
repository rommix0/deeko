# Pattern memory: design

Piece 3, a small engine piece. Branch `pattern-memory`. Approved by the user: B (a bank), grid only, approach A.

## Why

The original loads patterns from punched cards. We aren't copying the machine physically, so there is no card
reader (user's call, 2026-12-04). Pattern memory takes its place: patterns are entered on the grid and saved
with the project, so a DAW session reopens with them, and a song can switch between them the way you'd swap cards.

## Goals

- A bank of 16 slots. Each slot holds a grid only: 6 rows x 16 steps. The time signature, instrument selects,
  levels, speed and HOLD stay on the panel, shared by every slot (user's call).
- One slot plays. Editing (step buttons, CANCEL, GENERAL CANCEL) changes the playing slot directly; there is no
  separate store step, so what you see is what gets saved.
- Switching slots while running is queued and lands at the bar's end: the moment the counter wraps to step 1, so
  the new pattern's step 1 is the first thing played. The bar is whatever time signature is in use. While stopped,
  a switch lands at once.
- Copy a slot onto another, so a fill can start from the verse.
- The whole bank turns into a small versioned block of bytes and back, for the plugin's saved state.
- Plain C++ in the engine, no JUCE, tested in `engine_tests` like the rest.

## Non-goals

- The panel's slot picker, MIDI program change or automation for switching, and reading the bank safely while
  audio runs: the app/plugin piece.
- Per-slot time signature, selects or levels (user chose grid only).
- Preset patterns. Slots start empty.
- The card reader and the SN7413.

## Approaches

- **A, chosen: the step memory stays the live copy of the playing slot.** The 96 flip-flops keep working as
  wired (lamps, set on release, CANCEL). The bank holds the other slots. A switch reads the playing grid out of
  the flip-flops into its slot, then loads the new slot through `StepMemory::cardWrite`, one column strobe per
  step, as a card read would have. One live copy, nothing to keep in step.
- B: the bank is the master and the flip-flops mirror it. Every button press updates two copies; a missed sync
  shows the wrong lamps.
- C: drop the flip-flops for plain bits. Loses the TTL model piece 1 copied exactly.

## Design

- **`PatternBank`** (new, `src/engine/Pattern.h/.cpp`): `uint16_t grid[16][6]` (bit k = step k+1 set), the
  playing slot and the pending slot (-1 when none). It knows nothing about flip-flops; `Machine` moves grids
  between it and `StepMemory`.
- **`StepMemory`** gains nothing new for loading: a slot loads as 16 `cardWrite(step, cLines)` calls, bit r of
  `cLines` from row r's grid. Reading a grid out is `lamps(row, 0xFFFF)`, which exists.
- **`Machine`**:
  - New `PanelEvent` kinds, sample-placed like the others: `SelectSlot` (slot 0-15) and `CopySlot` (from, to).
    Out-of-range slots are ignored.
  - `SelectSlot` while running sets the pending slot (the last pick wins; picking the playing slot clears a
    pending one). While stopped, it switches at once.
  - The switch happens inside the simulation loop, on the sample where `counter.step()` goes to 0 from another
    step, before `setRowLines`, so the new grid drives that sample's row lines.
  - `CopySlot` onto the playing slot loads the flip-flops at once (an edit, like CANCEL). Copying from the
    playing slot copies the flip-flops' current grid.
  - Read-out: `playingSlot()`, `pendingSlot()` (-1 for none), `slotSteps(slot, row)` (the playing slot reads
    the flip-flops).
  - `saveBank()` / `loadBank(bytes, size)`: not for the audio thread while it runs (the app piece makes it safe).
    `loadBank` loads the playing slot into the flip-flops at once, clears any pending switch, and returns false on
    a bad block, leaving the bank as it was.
  - `prepare()` again keeps the bank, as it keeps the step memory.
- **Byte format, version 1:** `"DKPM"`, version byte 1, playing slot, then 16 slots x 6 rows x 16-bit
  little-endian (198 bytes). A pending switch isn't saved. A newer version, a wrong size or a slot out of range
  is rejected.

## Calls made by the designer

- 16 slots, empty at start.
- A step button held through a switch keeps its cell set (as `cardWrite` is wired: a held button keeps D high).
  It would set on release anyway.
- Loading a slot strobes all 16 columns in one sample; a real card read would take longer, but there is no
  reader to time it against.

## Tests (in `engine_tests`)

- Edit, switch, switch back: each slot's grid survives; the lamps show the playing slot.
- A switch while running lands where the counter wraps to step 1 (with time signatures 16 and 12), not before;
  the new slot's step 1 fires on that step. Stopped: it lands at once.
- Last pick wins; picking the playing slot cancels a pending switch.
- Copy onto another slot, and onto the playing slot (lamps change at once).
- Save, load into a fresh `Machine`: the same bank and playing slot. Bad magic, newer version, wrong size and a
  slot out of range are rejected and leave the bank unchanged.
- The golden machine hash doesn't move (no slot events, no change in sound).
