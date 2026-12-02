// Voice slot tests: the trigger and noise inputs, sleep, and the output stage's second inputs; the six ringers.
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "harness.h"
#include "Circuits.h"
#include "Machine.h"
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

// ---- The six ringers, tuned to the solo runs (round 2) ----

namespace {
struct Ringer { Voice v; const char* tr; double recordedHz; };
// Recorded pitches of the solo runs: `voicecheck.py compare`'s peak (the reference hit's FFT peak in its band,
// 0.67 Hz bins), measured 2026-12-02. BLOCK 1 is 621 Hz and BLOCK 2 1158 Hz, not the hits README's 570 and 1130.
constexpr Ringer kRingers[] = { { BassDrum, "Tr601", 76.7 }, { Timbal1, "Tr602", 168.2 }, { Clave, "Tr603", 2350.5 },
                                { Block1, "Tr615", 621.1 }, { Block2, "Tr616", 1158.1 }, { Timbale2, "Tr619", 375.5 } };
constexpr double kGateMs = 32.677;   // the step line's high time at SPEED 0.904572 (voicesim's kGateMs)
constexpr float kSpeed = 0.904572f;  // the sale video's 164 ms grid

// The voice alone, driven as voicesim drives it: line low for 10 ms, high for kGateMs, then low. out - rest.
std::vector<double> ringAlone(Voice v, double secs, long long& caps)
{
    VoiceBlock b;
    std::string err;
    if (!b.prepare(circuitText(kNetlist[v]), {}, &err)) {
        CHECK(false, std::string(kNetlist[v]) + ": " + err);
        caps = -1;
        return {};
    }
    const int on = samples(0.01), off = on + (int)std::lround(kGateMs * 1e-3 * kSimRate), n = samples(secs);
    std::vector<double> y((size_t)n);
    double rest = 0;
    for (int i = 0; i < n; ++i) {
        b.setTrigger(i >= on && i < off ? 12 : 0.05, true);
        b.step();
        if (i == on - 1) rest = b.out();
        y[(size_t)i] = b.out();
    }
    for (double& s : y) s -= rest;
    caps = b.circuit().capHits();
    return y;
}

// Rising zero crossings of y, through a 2nd-order Butterworth high-pass at hpHz (the slow return to rest, or a
// free-running stage's offset, would hide them), from sample `from`: the mean frequency over the first `periods`
// periods; NaN if fewer.
double ringHz(std::vector<double> y, double hpHz, int from, int periods)
{
    if (y.empty()) return NAN;
    const double w = 2 * kPi * hpHz / kSimRate, cw = std::cos(w), al = std::sin(w) / std::sqrt(2.0), a0 = 1 + al;
    const double b0 = (1 + cw) / 2 / a0, b1 = -(1 + cw) / a0, a1 = -2 * cw / a0, a2 = (1 - al) / a0;
    double x1 = y[0], x2 = y[0], y1 = 0, y2 = 0;   // started at rest on the first sample
    for (double& s : y) {
        const double x = s;
        s = b0 * x + b1 * x1 + b0 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x; y2 = y1; y1 = s;
    }
    std::vector<double> t;
    for (size_t i = (size_t)std::max(from, 1); i < y.size() && (int)t.size() <= periods; ++i)
        if (y[i - 1] < 0 && y[i] >= 0) t.push_back((double)(i - 1) + y[i - 1] / (y[i - 1] - y[i]));
    if ((int)t.size() <= periods) return NAN;
    return periods * kSimRate / (t[(size_t)periods] - t[0]);
}

// The machine at 48 kHz in 512-sample blocks: row `row` step 1 set at 10 ms, START at 0.1 s, the given switches
// pressed. Triggers at absolute host samples.
struct Strike { long long at; Voice voice; };
struct MachineRun { std::vector<float> out; std::vector<Strike> fired; int latency = 0; long long caps = 0; };
MachineRun runMachine(int row, std::initializer_list<Voice> pressed, double secs)
{
    const double sr = 48000;
    auto m = std::make_unique<Machine>();
    Controls c;
    c.speed = kSpeed;
    for (float& l : c.rowLevel) l = 1;
    for (Voice v : pressed) c.select[kPairOf[v]][kLowerOf[v]] = true;
    m->setControls(c);
    std::string err;
    CHECK(m->prepare(sr, &err), "prepare: " + err);
    const int press = (int)std::lround(0.01 * sr);
    const std::vector<PanelEvent> ev = { { press, PanelEvent::Step, row, 0, true },
                                         { press, PanelEvent::Step, row, 0, false },
                                         { (int)std::lround(0.1 * sr), PanelEvent::Start } };
    MachineRun r;
    const int n = (int)std::lround(secs * sr);
    r.out.resize((size_t)n);
    std::vector<PanelEvent> local;
    size_t e = 0;
    for (int pos = 0; pos < n; pos += 512) {
        const int len = std::min(512, n - pos);
        local.clear();
        for (; e < ev.size() && ev[e].offset < pos + len; ++e) { local.push_back(ev[e]); local.back().offset -= pos; }
        m->process(r.out.data() + pos, len, local.data(), (int)local.size());
        int count = 0;
        const Fired* f = m->lastTriggers(count);
        for (int i = 0; i < count; ++i) r.fired.push_back({ pos + f[i].offset, f[i].voice });
    }
    r.latency = m->latencySamples();
    r.caps = m->voiceCapHits();
    return r;
}

long long firstFired(const MachineRun& r, Voice v)
{
    for (const Strike& f : r.fired) if (f.voice == v) return f.at;
    return -1;
}
}

// Each ringer's transistor at its DC point (switch released, as prepare solves it): active.
TEST(test_ringers_dc_op)
{
    for (const Ringer& g : kRingers) {
        VoiceBlock b;
        std::string err;
        CHECK(b.prepare(circuitText(kNetlist[g.v]), {}, &err), std::string(kNetlist[g.v]) + ": " + err);
        const Circuit& c = b.circuit();
        const double vc = c.v(c.node("c")), vb = c.v(c.node("b")), ve = c.v(c.node("e"));
        std::printf("     %-9s %s: Vc %.3f V, Vb %.3f V, Ve %.4f V; Vbe %.3f V, Vce %.3f V\n", kNetlist[g.v], g.tr, vc,
                    vb, ve, vb - ve, vc - ve);
        CHECK(vb - ve > 0.5 && vb - ve < 0.8, std::string(kNetlist[g.v]) + ": Vbe in 0.5-0.8 V");
        CHECK(vc - ve > 0.3, std::string(kNetlist[g.v]) + ": Vce over 0.3 V");
    }
}

// Each ringer through the machine: its switch pressed, its row's step 1 set, SPEED 0.904572. Its trigger fires and
// the output strikes, from quiet, within 2 ms of the audio that trigger starts.
TEST(test_ringers_fire)
{
    for (const Ringer& g : kRingers) {
        const std::string name = kNetlist[g.v];
        const MachineRun r = runMachine(kPairOf[g.v], { g.v }, 0.5), base = runMachine(kPairOf[g.v], {}, 0.5);
        const long long at = firstFired(r, g.v);
        CHECK(at > 2400, name + " fires");
        if (at <= 2400) continue;
        // The voice's part of the output: the run minus the same run with no switch pressed (the machine's own
        // start-up settling is in both).
        auto voice = [&](long long i) { return (double)r.out[(size_t)i] - base.out[(size_t)i]; };
        const long long a = at + r.latency;            // the host sample the trigger's audio starts at
        double before = 0, hit = 0;
        for (long long i = a - 2400; i < a; ++i) before = std::max(before, std::fabs(voice(i)));
        for (long long i = a; i < a + 96; ++i) hit = std::max(hit, std::fabs(voice(i)));   // 2 ms
        std::printf("     %-9s fired at %.2f ms; its output peaks at %.3g in the 50 ms before, %.3g in the 2 ms after\n",
                    name.c_str(), at * 1e3 / 48000, before, hit);
        CHECK(hit > 1e-3 && hit > 10 * before, name + " strikes within 2 ms, from quiet");
        CHECK(r.caps == 0, name + ": no cap hits");
    }
    // Both switches of pairs 1 and 2 (BASS DRUM / BLOCK 1, TIMBAL 1 / BLOCK 2): both fire on the same sample, and
    // the output holds both (both pressed minus the upper alone is the lower's strike).
    for (int pair = 0; pair < 2; ++pair) {
        const Voice up = pair == 0 ? BassDrum : Timbal1, lo = pair == 0 ? Block1 : Block2;
        const MachineRun both = runMachine(pair, { up, lo }, 0.5), u = runMachine(pair, { up }, 0.5),
                         l = runMachine(pair, { lo }, 0.5), base = runMachine(pair, {}, 0.5);
        const long long at = firstFired(both, up);
        CHECK(at > 0 && at == firstFired(both, lo), std::string(kNetlist[up]) + " and " + kNetlist[lo] + " fire together");
        double diff = 0, alone = 0;
        for (size_t i = 0; i < both.out.size(); ++i) {
            diff += std::pow((double)both.out[i] - u.out[i], 2);
            alone += std::pow((double)l.out[i] - base.out[i], 2);
        }
        const double ratio = std::sqrt(diff / alone);
        std::printf("     pair %d: (both pressed - %s alone) = %.3f x %s alone, rms\n", pair + 1, kNetlist[up], ratio,
                    kNetlist[lo]);
        CHECK(ratio > 0.5 && ratio < 2, "both strike");
        CHECK(both.caps == 0, "no cap hits with both pressed");
    }
}

// Each ringer's ring frequency (rising zero crossings, high-passed at half the recording's pitch, over the first 10
// periods from 5 ms after its edge) within 1% of the recording's. And it never free-runs: 1 s after its strike it
// is 60 dB below its peak (the largest |out - rest| over 1.00-1.05 s against the largest over the whole run).
TEST(test_ringers_pitch)
{
    for (const Ringer& g : kRingers) {
        const std::string name = kNetlist[g.v];
        long long caps = 0;
        const std::vector<double> y = ringAlone(g.v, 1.06, caps);
        if (y.empty()) continue;
        const double hz = ringHz(y, g.recordedHz / 2, samples(0.015), 10);
        double peak = 0, late = 0;
        for (size_t i = 0; i < y.size(); ++i) {
            peak = std::max(peak, std::fabs(y[i]));
            if ((int)i >= samples(1.01)) late = std::max(late, std::fabs(y[i]));   // the strike is at 10 ms
        }
        const double lateDb = 20 * std::log10(late / peak + 1e-30);
        std::printf("     %-9s rings at %7.1f Hz, the recording %6.1f Hz (%+.2f%%); 1 s after its strike %.0f dB\n",
                    name.c_str(), hz, g.recordedHz, (hz / g.recordedHz - 1) * 100, lateDb);
        CHECK(std::isfinite(hz) && std::fabs(hz / g.recordedHz - 1) < 0.01, name + ": within 1% of the recording");
        CHECK(lateDb < -60, name + ": 60 dB below its peak 1 s after its strike (doesn't free-run)");
        CHECK(caps == 0, name + ": no cap hits");
    }
}
