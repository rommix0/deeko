#include "Sequencer.h"

namespace deeko {

void StepCounter::setTimeSig(int n)
{
    if (n == 16 || n == 15 || n == 12 || n == 10 || n == 9 || n == 6 || n == 5) sig = n;
    update(); // the reset is level-sensitive: a press can clear the count at once
}

void StepCounter::setRunning(bool run) { running = run; update(); }
void StepCounter::setHold(bool h) { hold = h; }
void StepCounter::clock(bool level) { ck = level; update(); }

void StepCounter::resync(bool level)
{
    if (running) ci101.syncA(!level); // the new CK level is the baseline: no edge into CK1
    clock(level);
}

void StepCounter::place(int step)
{
    ci101.q = uint8_t(step & 15);
    ci101.syncB(ci101.qa()); // CK2 is wired to QA: the loaded QA is its level, not an edge
    update();
}

// R0(1)/R0(2) as wired. STOP: the START/STOP lower contacts leave both open, and open TTL inputs read high.
// START: hexagon 1 -> R0(1), hexagon 2 -> R0(2), each the bus of one pole of the time-signature bank.
void StepCounter::resetLines(bool& r01, bool& r02) const
{
    if (!running) { r01 = r02 = true; return; }
    const bool qa = ci101.qa(), qb = ci101.qb(), qc = ci101.qc(), qd = ci101.qd();
    switch (sig) {
    case 15: { // C.I 103: pins 1,2,4,5 = hexagons 8,9,11,12 = QC,QB,QD,QA; pin 6 into the other gate as an inverter
        const bool nand = sn7420(qc, qb, qd, qa);
        r01 = r02 = sn7420(nand, nand, nand, nand);
        break;
    }
    case 12: r01 = qd; r02 = qc; break;
    case 10: r01 = qd; r02 = qb; break;
    case 9:  r01 = qd; r02 = qa; break;
    case 6:  r01 = qb; r02 = qc; break;
    case 5:  r01 = qc; r02 = qa; break;
    default: r01 = r02 = false; break; // x16: both poles to 0 V
    }
}

void StepCounter::update()
{
    // R0 is level-sensitive: a count that reaches the reset decode clears itself at once, and the cleared Q
    // drops R0 again, so two passes settle it. CK2 is wired to QA: it follows QA through the reset.
    const auto settle = [this] {
        for (int pass = 0; pass < 2; ++pass) {
            bool r01, r02;
            resetLines(r01, r02);
            ci101.reset(r01, r02);
            ci101.clockB(ci101.qa());
        }
    };
    settle(); // STOP moves R0 and the CK gate together: the reset is in place before the edge it causes
    ci101.clockA(!ckGated()); // CK1 from -CK
    ci101.clockB(ci101.qa());
    settle();
}

uint16_t StepCounter::stepLines() const
{
    if (hold) return 0xFFFF; // emitter rail open: every driver off, every line pulled up through R128-R143
    const bool g = ckGated();
    return (uint16_t)~sn74154(ci101.q, g, g); // a selected (low) output turns its driver off, so its line goes high
}

StepMemory::StepMemory()
{
    for (auto& row : cell)
        for (auto& c : row) c.set(true, false, true, false); // power-up: cleared, CK resting high
}

void StepMemory::button(int row, int step, bool down)
{
    const uint16_t bit = uint16_t(1u << step);
    held[row] = down ? held[row] | bit : held[row] & ~bit;
    // Pressed: CK grounded. Released: CK rises as the right pole leaves ground, and the cell takes D. Drawn, D is the
    // button's left pole (high through the edge), so a release only sets; here D is the cell's own Q-bar, so a release
    // toggles (departure, 2026-12-10, the user's call at the try-out: "the pattern buttons should be toggle-able").
    cell[row][step].set(!down, cell[row][step].qn(), true, true);
    sync(row, step);
}

void StepMemory::clear(int row)
{
    for (int k = 0; k < 16; ++k) {
        cell[row][k].set(ck(row, k), false, true, false);
        cell[row][k].set(ck(row, k), false, true, true);
        sync(row, k);
    }
}

void StepMemory::cancelRow(int row) { clear(row); }

void StepMemory::cancelAll()
{
    for (int r = 0; r < kRows; ++r) clear(r);
}

void StepMemory::cardWrite(int step, uint16_t cLines)
{
    for (int r = 0; r < kRows; ++r) { // B(step+1) runs through every row: each cell of the column loads its row's C
        const bool d = (cLines >> r & 1) || !ck(r, step); // a held button keeps D high
        cell[r][step].set(false, d, true, true);
        cell[r][step].set(ck(r, step), d, true, true);
        sync(r, step);
    }
}

uint16_t StepMemory::lamps(int row, uint16_t stepLines) const
{
    return q[row] & stepLines;
}

uint16_t StepMemory::rowLines(uint16_t stepLines) const
{
    uint16_t out = 0;
    for (int r = 0; r < kRows; ++r)
        if (lamps(r, stepLines)) out |= uint16_t(1u << r);
    return out;
}

} // namespace deeko
