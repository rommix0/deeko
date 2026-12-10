// Sequencer tests: counter, decoder, time signature, START/STOP and HOLD as wired on page 3; step memory (page 4).
#include <bit>
#include <cstdint>
#include <string>

#include "harness.h"
#include "Sequencer.h"
using namespace deeko;

namespace {
constexpr int kSigs[] = { 16, 15, 12, 10, 9, 6, 5 };

// One CK period, low half first (the decoder's strobe phase). Returns the step lines seen while CK is low.
uint16_t period(StepCounter& s)
{
    s.clock(false);
    const uint16_t lines = s.stepLines();
    s.clock(true);
    return lines;
}

StepCounter started(int sig)
{
    StepCounter s;
    s.setTimeSig(sig);
    s.setRunning(true);
    return s;
}
} // namespace

TEST(test_counter_bar_length)
{
    for (int n : kSigs) {
        StepCounter s = started(n);
        for (int i = 0; i < 3 * n; ++i) {
            const uint16_t lines = period(s);
            CHECK(lines == (1u << (i % n)), "x" + std::to_string(n) + " period " + std::to_string(i));
        }
    }
}

TEST(test_counter_start_stop)
{
    StepCounter s;
    for (int i = 0; i < 40; ++i) { // stopped: the clock (and its power-up pulse) moves nothing and strobes nothing
        s.clock(i & 1);
        CHECK(s.step() == -1 && s.stepLines() == 0, "stopped, half-period " + std::to_string(i));
    }
    s.setRunning(true);
    CHECK(s.step() == 0 && s.stepLines() == 0, "START with CK high: nothing strobed yet");
    for (int i = 0; i < 7; ++i) CHECK(period(s) == (1u << i), "after START, period " + std::to_string(i));
    s.clock(false); // step 7 strobed, then STOP mid-bar
    CHECK(s.stepLines() == (1u << 7), "step 7 strobed");
    s.setRunning(false);
    CHECK(s.step() == -1 && s.stepLines() == 0, "STOP mid-bar");
    for (int i = 0; i < 9; ++i) s.clock(i & 1); // ends low
    CHECK(s.step() == -1 && s.stepLines() == 0, "stopped again");
    s.setRunning(true); // START while CK is low: step 0 is strobed at once
    CHECK(s.step() == 0 && s.stepLines() == 1u, "START with CK low strobes step 0");
    s.clock(true);
    for (int i = 1; i < 20; ++i) CHECK(period(s) == (1u << (i % 16)), "restart, period " + std::to_string(i));
}

TEST(test_counter_hold)
{
    // As drawn, HOLD leaves the NPN drivers' emitter rail (hexagon 3) open: every driver is off and every step
    // line is pulled high through R128-R143, while the counter runs on.
    StepCounter s = started(16);
    for (int i = 0; i < 3; ++i) period(s);
    s.setHold(true);
    for (int i = 3; i < 23; ++i) {
        s.clock(false);
        CHECK(s.step() == i % 16 && s.stepLines() == 0xFFFF, "HOLD, CK low, period " + std::to_string(i));
        s.clock(true);
        CHECK(s.stepLines() == 0xFFFF, "HOLD, CK high, period " + std::to_string(i));
    }
    s.setHold(false);
    CHECK(s.step() == 7 && s.stepLines() == 0, "HOLD off with CK high");
    for (int i = 7; i < 12; ++i) CHECK(period(s) == (1u << i), "HOLD off, period " + std::to_string(i));
}

TEST(test_counter_step_lines_one_hot)
{
    for (int n : kSigs) {
        StepCounter s = started(n);
        for (int i = 0; i < 4 * 16; ++i) {
            const bool ck = !(i & 1); // starts with CK low
            s.clock(ck);
            const uint16_t lines = s.stepLines();
            if (ck) CHECK(lines == 0, "x" + std::to_string(n) + ": a line with CK high, half-period " + std::to_string(i));
            else CHECK(std::popcount(lines) == 1 && lines == (1u << s.step()),
                       "x" + std::to_string(n) + ": not one-hot on step(), half-period " + std::to_string(i));
        }
    }
}

TEST(test_counter_shorter_timesig_mid_bar)
{
    // x5 puts QC on R0(1) and QA on R0(2); 13 = 1101 has both high, so the press resets the counter at once,
    // and A1 is strobed for the rest of that CK-low half.
    StepCounter s = started(16);
    for (int i = 0; i < 13; ++i) period(s);
    s.clock(false);
    CHECK(s.step() == 13 && s.stepLines() == (1u << 13), "step 13 strobed");
    s.setTimeSig(5);
    CHECK(s.step() == 0 && s.stepLines() == 1u, "x5 at step 13: reset to 0 at once");
    s.clock(true);
    for (int i = 1; i <= 16; ++i) CHECK(period(s) == (1u << (i % 5)), "x5 after the change, period " + std::to_string(i));

    // x10 puts QD and QB on R0: 13 = 1101 has QB low, so 13 plays out; 14 = 1110 resets the moment it's
    // counted (on CK rising, when the decoder is off), so step 14 is never strobed.
    StepCounter t = started(16);
    for (int i = 0; i < 13; ++i) period(t);
    t.clock(false);
    t.setTimeSig(10);
    CHECK(t.step() == 13 && t.stepLines() == (1u << 13), "x10 at step 13: 13 plays out");
    t.clock(true);
    CHECK(t.step() == 0, "x10: 14 resets as it is counted");
    for (int i = 0; i < 16; ++i) CHECK(period(t) == (1u << (i % 10)), "x10 after the change, period " + std::to_string(i));
}

// Step memory (block 400). A step button sets its cell when released (the CK rising edge); only CANCEL clears.
namespace {
void press(StepMemory& m, int row, int step)
{
    m.button(row, step, true);
    m.button(row, step, false);
}

int cellsSet(const StepMemory& m)
{
    int n = 0;
    for (int r = 0; r < StepMemory::kRows; ++r) n += std::popcount(m.lamps(r, 0xFFFF));
    return n;
}
} // namespace

TEST(test_memory_button)
{
    StepMemory m;
    CHECK(cellsSet(m) == 0, "power-up: all clear");
    m.button(2, 9, true);
    CHECK(cellsSet(m) == 0, "held: CK low, nothing latched yet");
    m.button(2, 9, false);
    CHECK(m.lamps(2, 0xFFFF) == (1u << 9) && cellsSet(m) == 1, "release sets exactly row C step 10");
    CHECK(m.lamps(2, 1u << 9) == (1u << 9) && m.lamps(2, 1u << 8) == 0, "the lamp lights only with its step line high");
    CHECK(m.lamps(2, 0) == 0, "no step line, no lamp");
    // Toggle (departure, 2026-12-10, the user's call at the try-out: "the pattern buttons should be toggle-able"):
    // Q-bar on D, so each release flips the cell.
    m.button(2, 9, true);
    CHECK(m.lamps(2, 0xFFFF) == (1u << 9), "a second press, held: still set");
    m.button(2, 9, false);
    CHECK(cellsSet(m) == 0, "a second release clears it");
    press(m, 2, 9);
    CHECK(m.lamps(2, 0xFFFF) == (1u << 9) && cellsSet(m) == 1, "a third sets it again");
    press(m, 2, 9);
    for (int r = 0; r < StepMemory::kRows; ++r)
        for (int k = 0; k < 16; ++k) press(m, r, k);
    CHECK(cellsSet(m) == 192, "every button sets its own cell");
    for (int r = 0; r < StepMemory::kRows; ++r)
        for (int k = 0; k < 16; k += 2) press(m, r, k);
    CHECK(cellsSet(m) == 96 && m.lamps(5, 0xFFFF) == 0xAAAA, "and clears its own cell");
}

TEST(test_memory_cancel)
{
    StepMemory m;
    for (int r = 0; r < 6; ++r) {   // six rows, so r and 15 - r never meet
        press(m, r, r);
        press(m, r, 15 - r);
    }
    press(m, 11, 7);
    m.cancelRow(2);
    for (int r = 0; r < 6; ++r)
        CHECK(m.lamps(r, 0xFFFF) == (r == 2 ? 0 : (1u << r) | (1u << (15 - r))), "cancelRow(2), row " + std::to_string(r));
    m.button(4, 7, true); // held through CANCEL: CLR wins, then the release still clocks the cell
    m.cancelRow(4);
    CHECK(m.lamps(4, 0xFFFF) == 0, "row E cancelled with a button held");
    m.button(4, 7, false);
    CHECK(m.lamps(4, 0xFFFF) == (1u << 7), "released after CANCEL: set");
    CHECK(m.lamps(11, 0xFFFF) == 1u << 7, "row 11 untouched");
    m.cancelAll();
    CHECK(cellsSet(m) == 0, "GENERAL CANCEL clears every row");
}

// Sections (2026-12-09): twelve rows, one per voice. A row's CANCEL clears that row only, for each of the twelve.
TEST(test_row_cancel_one_row)
{
    CHECK(StepMemory::kRows == 12, "twelve rows");
    for (int c = 0; c < StepMemory::kRows; ++c) {
        StepMemory m;
        for (int r = 0; r < StepMemory::kRows; ++r) press(m, r, r);
        m.cancelRow(c);
        for (int r = 0; r < StepMemory::kRows; ++r)
            CHECK(m.lamps(r, 0xFFFF) == (r == c ? 0u : 1u << r), "cancelRow(" + std::to_string(c) + "), row " + std::to_string(r));
    }
}

TEST(test_memory_row_lines)
{
    StepMemory m;
    press(m, 0, 3);
    press(m, 4, 3);
    CHECK(m.rowLines(1u << 3) == 0b010001, "step 4 fires rows A and E");
    CHECK(m.rowLines(1u << 4) == 0, "step 5 fires nothing");
    CHECK(m.rowLines(0) == 0, "no step line");
    press(m, 5, 0);
    CHECK(m.rowLines(0xFFFF) == 0b110001, "HOLD (all lines high): every row with a cell set is high");
    m.cardWrite(3, 0b100000000110); // B4 strobes the whole column: rows 1, 2 and 11 high, every other row low
    CHECK(m.rowLines(1u << 3) == 0b100000000110, "card: rows 1, 2 and 11 set, 0 and 4 cleared, the others stay clear");
    CHECK(m.rowLines(1u << 0) == 0b100000, "card: other columns untouched");
}

TEST(test_memory_press_on_current_step)
{
    // Step 4's line is high while the button is pressed and released: the cell sets on release and the row line
    // goes high then; each later release toggles it (clear, set, clear), the line following the cell, once each.
    StepMemory m;
    const uint16_t lines = 1u << 3;
    int rises = 0;
    bool prev = m.rowLines(lines) & 2;
    const auto look = [&] {
        const bool now = m.rowLines(lines) & 2;
        rises += now && !prev;
        prev = now;
        return now;
    };
    m.button(1, 3, true);
    CHECK(!look(), "pressed: not set yet");
    m.button(1, 3, false);
    CHECK(look(), "released: set, row B high");
    for (int i = 0; i < 3; ++i) {
        m.button(1, 3, true);
        look();
        m.button(1, 3, false);
        look();
    }
    CHECK(!prev && rises == 2, "row B rose " + std::to_string(rises) + " times, and ends low");
    CHECK((m.rowLines(lines) & ~2) == 0, "other rows untouched");
}

// ---- speed table ----
#include <cmath>
#include <vector>

#include "Clock.h"
#include "SpeedTable.h"

namespace {
// The clock simulated directly (as tools/render.cpp's clockPeriod does): mean period over 8 rises after 100 ms, and
// the fraction of it CK is low. false if the clock stops.
bool simClock(double rot, double& periodMs, double& lowFrac)
{
    Clock k;
    k.setSpeed(rot);
    if (!k.prepare()) return false;
    std::vector<double> rises;
    double fall = -1, low = 0;
    const long long settle = (long long)(0.1 * kSimRate), limit = (long long)(6.0 * kSimRate);
    for (long long n = 0; n < limit && rises.size() < 9; ++n) {
        if (!k.step() || n < settle) continue;
        const double t = n - 1 + k.edgeFrac();
        if (!k.ck()) fall = t;
        else {
            if (fall >= 0 && !rises.empty()) low += t - fall;
            rises.push_back(t);
        }
    }
    if (rises.size() < 9) return false;
    const double per = (rises[8] - rises[0]) / 8;
    periodMs = per * 1e3 / kSimRate;
    lowFrac = low / 8 / per;
    return true;
}
} // namespace

TEST(test_speed_table_matches_clock)
{
    for (double rot : { 0.30, 0.60, 0.9046, 0.9433, 0.99 }) {
        double ms = 0, low = 0;
        CHECK(simClock(rot, ms, low), "clock runs");
        const ClockShape s = clockShape(rot);
        CHECK(std::fabs(s.periodMs - ms) <= 0.005 * ms, "period within 0.5%");
        CHECK(std::fabs(s.lowFrac - low) <= 0.01, "low fraction within 0.01");
    }
}

TEST(test_rotation_for_inverts)
{
    CHECK(std::fabs(clockShape(rotationFor(164.21)).periodMs - 164.21) <= 0.005 * 164.21, "164.21 ms round trip");
    CHECK(std::fabs(clockShape(rotationFor(1.0)).periodMs - minPeriodMs()) < 1e-9, "fast end");
    CHECK(std::fabs(clockShape(rotationFor(1e6)).periodMs - maxPeriodMs()) < 1e-9, "slow end");
    CHECK(minPeriodMs() < 164.21 && 164.21 < maxPeriodMs(), "164.21 ms in range");
}

// The panel's SPEED knob is linear in BPM (the user's call at the try-out, "should be linear"): the drawn audio-taper
// pot crowds the tempo into the last part of its turn. knob 0 = the slowest clock, 1 = the fastest, evenly between.
TEST(test_speed_knob_linear)
{
    const double lo = 15000.0 / maxPeriodMs(), hi = 15000.0 / minPeriodMs();
    for (int i = 0; i <= 20; ++i) {
        const double k = i / 20.0, want = lo + k * (hi - lo);
        const double bpm = 15000.0 / clockShape(rotationForKnob(k)).periodMs;
        CHECK(std::fabs(bpm - want) <= 0.001 * want, "knob " + std::to_string(k) + ": " + std::to_string(bpm) + " BPM, want "
              + std::to_string(want));
    }
    CHECK(std::fabs(15000.0 / clockShape(rotationForKnob(knobForPeriod(164.21))).periodMs - 15000.0 / 164.21) <= 0.05,
          "the sale video's 164.21 ms round trip");
}
