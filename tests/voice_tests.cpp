// Voice slot tests: the trigger and noise inputs, sleep, and the output stage's second inputs.
#include <cmath>
#include <string>

#include "harness.h"
#include "Output.h"
#include "Voices.h"
using namespace deeko;

namespace {
// A small voice following the netlist conventions: the trigger's edge through C1 kicks Q1 on.
constexpr const char* kTestVoice = R"cir(
VCC vcc 0 12
VTRIG trig 0 0
RTRIG trig tin 1k
C1 tin x 47n
R1 x 0 10k
Q1 c x 0 NPN
R2 vcc c 33k
R3 c out 10k
RMIX out 0 47k
)cir";

// DC-coupled from tin, pulled up through RB while released: its level selected with the line low is far from the
// DC point prepare solves (released).
constexpr const char* kDcVoice = R"cir(
VCC vcc 0 12
VTRIG trig 0 0
RTRIG trig tin 1k
RB vcc tin 100k
R3 tin out 10k
RMIX out 0 47k
C2 out 0 100n
)cir";

// kTestVoice with a stand-in for the roll's pot: RDW901's wiper biases out.
constexpr const char* kPotVoice = R"cir(
VCC vcc 0 12
VTRIG trig 0 0
RTRIG trig tin 1k
C1 tin x 47n
R1 x 0 10k
Q1 c x 0 NPN
R2 vcc c 33k
R3 c out 10k
RMIX out 0 47k
RDW901a vcc w 235k
RDW901b w 0 235k
R4 w out 100k
C2 out 0 100n
)cir";

int samples(double secs) { return (int)(secs * kSimRate); }

// Largest |out - rest| over n samples with the given trigger input.
double run(VoiceBlock& b, double line, bool selected, int n, double rest)
{
    double dev = 0;
    for (int i = 0; i < n; ++i) {
        b.setTrigger(line, selected);
        b.step();
        dev = std::fmax(dev, std::fabs(b.out() - rest));
        if (std::isnan(b.out())) return NAN;
    }
    return dev;
}
}

TEST(test_voice_fires_when_selected)
{
    VoiceBlock b;
    std::string err;
    CHECK(b.prepare(kTestVoice, {}, &err), err);
    const double rest = b.out();
    run(b, 0.05, true, samples(0.01), rest);
    const double hit = run(b, 12, true, samples(0.002), rest);
    std::printf("     voice: rest %.3f V, selected edge moves it %.3f V in 2 ms\n", rest, hit);
    CHECK(hit > 0.1, "a selected edge fires");

    VoiceBlock r;
    CHECK(r.prepare(kTestVoice), "prepare");
    run(r, 0.05, false, samples(0.01), rest);
    const double leak = run(r, 12, false, samples(0.02), rest);
    std::printf("     voice: released edge moves it %.3g V\n", leak);
    CHECK(leak < 1e-6, "a released switch leaves it silent");
}

TEST(test_voice_trigger_impedance)
{
    VoiceBlock b;
    CHECK(b.prepare(kTestVoice), "prepare");
    const Circuit& c = b.circuit();
    const int r = c.resistor("RTRIG");
    b.setTrigger(12, true);
    CHECK_NEAR(c.resistance(r), 1000, 0, "line high: R505's 1 k");
    b.setTrigger(0.05, true);
    CHECK_NEAR(c.resistance(r), kLowOhms, 0, "line low: Tr502 saturated");
    b.setTrigger(12, false);
    CHECK_NEAR(c.resistance(r), 1e9, 0, "released: open");
}

TEST(test_voice_press_while_line_high)
{
    VoiceBlock b;
    CHECK(b.prepare(kTestVoice), "prepare");
    const double rest = b.out();
    run(b, 12, false, samples(0.01), rest);
    const double hit = run(b, 12, true, samples(0.01), rest);
    std::printf("     voice: pressed onto a high line moves it %.3f V\n", hit);
    CHECK(!std::isnan(hit), "no NaN");
    CHECK(hit > 0.1, "one strike");
}

TEST(test_voice_sleeps_with_line_held_high)
{
    VoiceBlock b;
    CHECK(b.prepare(kTestVoice), "prepare");
    const double rest = b.out();
    int sleptAt = -1;
    for (int i = 0; i < samples(3.0); ++i) {
        b.setTrigger(12, true);
        b.step();
        if (sleptAt < 0 && b.asleep()) sleptAt = i;
    }
    std::printf("     voice: asleep after %.1f ms with the line high\n", sleptAt * 1e3 / kSimRate);
    CHECK(sleptAt >= 0 && b.asleep(), "asleep before 3 s");
    CHECK_NEAR(b.out(), rest, 1e-4, "at rest");
    b.setTrigger(0.05, true);
    CHECK(!b.asleep(), "the falling edge wakes it");
    b.setTrigger(0.05, true);
    b.step();
    CHECK(!b.asleep(), "still awake after a step");
}

// R1: a block never loaded is silent and counts as asleep (Machine's golden hash covers the rest).
TEST(test_voice_missing_netlist_is_silent)
{
    VoiceBlock b;
    b.setTrigger(12, true);
    b.setNoise(0.1);
    b.setSpeed(0.3);
    b.step();
    CHECK(!b.loaded(), "never loaded");
    CHECK(b.out() == 0 && b.out2() == 0, "silent");
    CHECK(b.asleep(), "counts as asleep");
}

TEST(test_voice_no_alloc)
{
    VoiceBlock b;
    CHECK(b.prepare(kTestVoice), "prepare");
    run(b, 0.05, true, samples(0.1), 0);
    CHECK(b.asleep(), "asleep first");
    const long long before = g_news;
    for (int i = 0; i < 1000; ++i) { b.setTrigger(0.05, true); b.setNoise(1e-3); b.step(); }
    CHECK(b.asleep(), "still asleep");
    for (int i = 0; i < samples(0.2); ++i) {
        b.setTrigger(i % 2000 < 1000 ? 12 : 0.05, i % 5000 < 4000);
        b.setNoise(1e-3 * (i % 7));
        b.setSpeed((i % 300) / 300.0);
        b.step();
    }
    CHECK(g_news == before, "no allocation");
}

namespace {
// out()'s 1 kHz amplitude for a 0.1 V 1 kHz sine on setVoice2(v): 50 ms to settle, then 50 whole periods.
double secondAmp(Voice v)
{
    Output o;
    CHECK(o.prepare(), "prepare");
    const int settle = samples(0.05), m = samples(0.05);
    double re = 0, im = 0;
    for (int i = 0; i < settle + m; ++i) {
        const double ph = 2 * kPi * 1000.0 * i / kSimRate;
        o.setVoice2(v, 0.1 * std::sin(ph));
        o.step();
        if (i >= settle) { re += o.out() * std::cos(ph); im += o.out() * std::sin(ph); }
    }
    return 2 * std::sqrt(re * re + im * im) / m;
}
}

TEST(test_output_second_inputs)
{
    const double sn = secondAmp(Snare), rd = secondAmp(RollingDrum), bd = secondAmp(BassDrum);
    std::printf("     output: second inputs SNARE %.4g V, ROLLING DRUM %.4g V, BASS DRUM %.3g V\n", sn, rd, bd);
    CHECK(sn > 1e-3, "R651 reaches the output");
    CHECK(rd > 1e-3, "R743 reaches the output");
    CHECK(bd < 1e-9, "other voices have no second input");
}

TEST(test_voice_reprepare_wakes)
{
    VoiceBlock b;
    CHECK(b.prepare(kTestVoice), "prepare");
    const double rest = b.out();
    run(b, 0.05, true, samples(0.1), rest);
    CHECK(b.asleep(), "asleep at rest");
    CHECK(b.prepare(kTestVoice), "prepare again");
    CHECK(!b.asleep(), "awake");
    CHECK_NEAR(b.out(), rest, 1e-12, "at its rest point");
}

TEST(test_voice_released_ignores_partner)
{
    VoiceBlock b;
    CHECK(b.prepare(kTestVoice), "prepare");
    run(b, 0.05, false, samples(0.1), 0);
    CHECK(b.asleep(), "asleep, released");
    bool woke = false;
    for (int k = 0; k < 6; ++k) {
        for (int i = 0; i < samples(0.02); ++i) {
            b.setTrigger(k % 2 ? 0.05 : 12, false);
            b.step();
            woke |= !b.asleep();
        }
    }
    CHECK(!woke, "the partner's edges don't wake a released voice");
    b.setTrigger(0.05, true);
    CHECK(!b.asleep(), "selecting it does");
}

TEST(test_voice_sleeps_off_its_prepare_point)
{
    VoiceBlock b;
    std::string err;
    CHECK(b.prepare(kDcVoice, {}, &err), err);
    const double dcPoint = b.out();
    int sleptAt = -1;
    for (int i = 0; i < samples(0.5) && sleptAt < 0; ++i) {
        b.setTrigger(0.05, true);
        b.step();
        if (b.asleep()) sleptAt = i;
    }
    const double settled = 0.05 * 47.0 / 57.0;
    std::printf("     voice: prepare point %.3f V, settled %.4f V, asleep after %.1f ms\n", dcPoint, b.out(),
                sleptAt * 1e3 / kSimRate);
    CHECK(sleptAt >= 0, "sleeps away from its prepare-time DC point");
    CHECK_NEAR(b.out(), settled, 1e-3, "holds the settled level");
    CHECK(std::fabs(dcPoint - settled) > 1, "the two levels differ");
}

TEST(test_voice_speed_wakes)
{
    VoiceBlock b;
    std::string err;
    CHECK(b.prepare(kPotVoice, {}, &err), err);
    run(b, 0.05, true, samples(0.2), 0);
    CHECK(b.asleep(), "asleep");
    const double before = b.out();
    b.setSpeed(0.9);
    CHECK(!b.asleep(), "a new speed wakes it");
    int sleptAt = -1;
    for (int i = 0; i < samples(0.5) && sleptAt < 0; ++i) {
        b.setTrigger(0.05, true);
        b.step();
        if (b.asleep()) sleptAt = i;
    }
    std::printf("     voice: speed 0.1 -> 0.9 moves out %.3f -> %.3f V\n", before, b.out());
    CHECK(sleptAt >= 0, "settles and sleeps again");
    CHECK(std::fabs(b.out() - before) > 0.1, "at the new bias");
    b.setSpeed(0.9);
    CHECK(b.asleep(), "the same value doesn't wake it");
}
