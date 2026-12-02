// Sequencer tests: counter, decoder, time signature, START/STOP and HOLD as wired on page 3.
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
