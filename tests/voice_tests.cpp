// Voice slot tests: the trigger and noise inputs, sleep, and the output stage's second inputs; the six ringers; the
// three metals and the loaded noise line; SNARE, TRIANGLE and ROLLING DRUM; the whole machine.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "harness.h"
#include "Circuits.h"
#include "Machine.h"
#include "Midi.h"
#include "Noise.h"
#include "Output.h"
#include "Voices.h"
#include "test_util.h"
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

// VoiceBlock::setTrigger as a driver of exact levels calls it: a Step when the level differs from the last one set.
void trig(VoiceBlock& b, double line, bool selected)
{
    const Circuit& c = b.circuit();
    const bool changed = b.loaded() && line != c.sourceValue(c.source("VTRIG"));
    b.setTrigger(line, selected, changed ? Change::Step : Change::Smooth);
}

// Largest |out - rest| over n samples with the given trigger input.
double run(VoiceBlock& b, double line, bool selected, int n, double rest)
{
    double dev = 0;
    for (int i = 0; i < n; ++i) {
        trig(b, line, selected);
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
    trig(b, 12, true);
    CHECK_NEAR(c.resistance(r), 1000, 0, "line high: R505's 1 k");
    trig(b, 0.05, true);
    CHECK_NEAR(c.resistance(r), kLowOhms, 0, "line low: Tr502 saturated");
    trig(b, 12, false);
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
        trig(b, 12, true);
        b.step();
        if (sleptAt < 0 && b.asleep()) sleptAt = i;
    }
    std::printf("     voice: asleep after %.1f ms with the line high\n", sleptAt * 1e3 / kSimRate);
    CHECK(sleptAt >= 0 && b.asleep(), "asleep before 3 s");
    CHECK_NEAR(b.out(), rest, 1e-4, "at rest");
    trig(b, 0.05, true);
    CHECK(!b.asleep(), "the falling edge wakes it");
    trig(b, 0.05, true);
    b.step();
    CHECK(!b.asleep(), "still awake after a step");
}

// A block never loaded is silent and counts as asleep (Machine's golden hash covers the rest).
TEST(test_voice_missing_netlist_is_silent)
{
    VoiceBlock b;
    trig(b, 12, true);
    b.setNoise(0.1);
    b.setSpeed(0.3);
    b.step();
    CHECK(!b.loaded(), "never loaded");
    CHECK(b.out() == 0 && b.out2() == 0, "silent");
    CHECK(b.asleep(), "counts as asleep");
}

// Voices::prepare loads all twelve netlists (a missing one is an error naming it, not a silent voice).
TEST(test_voices_all_load)
{
    auto vs = std::make_unique<Voices>();
    std::string err;
    CHECK(vs->prepare(&err), err);
    for (int v = 0; v < kVoices; ++v) CHECK((*vs)[(Voice)v].loaded(), std::string(kNetlist[v]) + " loaded");
}

TEST(test_voice_no_alloc)
{
    VoiceBlock b;
    CHECK(b.prepare(kTestVoice), "prepare");
    run(b, 0.05, true, samples(0.1), 0);
    CHECK(b.asleep(), "asleep first");
    const long long before = g_news;
    for (int i = 0; i < 1000; ++i) { trig(b, 0.05, true); b.setNoise(1e-3); b.step(); }
    CHECK(b.asleep(), "still asleep");
    for (int i = 0; i < samples(0.2); ++i) {
        trig(b, i % 2000 < 1000 ? 12 : 0.05, i % 5000 < 4000);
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
            trig(b, k % 2 ? 0.05 : 12, false);
            b.step();
            woke |= !b.asleep();
        }
    }
    CHECK(!woke, "the partner's edges don't wake a released voice");
    trig(b, 0.05, true);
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
        trig(b, 0.05, true);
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
        trig(b, 0.05, true);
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
        trig(b, i >= on && i < off ? 12 : 0.05, true);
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

// The block [pos, pos + len)'s share of ev (sorted, offsets absolute host samples), from ev[e] on, into local with
// offsets in the block (process()'s contract); advances e. No allocation once local has room for ev.
void blockEvents(const std::vector<PanelEvent>& ev, size_t& e, int pos, int len, std::vector<PanelEvent>& local)
{
    local.clear();
    for (; e < ev.size() && ev[e].offset < pos + len; ++e) { local.push_back(ev[e]); local.back().offset -= pos; }
}

// The machine at host rate sr in blocks of `block`: controls c, panel events ev (sorted, offsets absolute host samples).
// Triggers at absolute host samples.
struct Strike { long long at; Voice voice; bool operator==(const Strike&) const = default; };
struct MachineRun { std::vector<float> out; std::vector<Strike> fired; int latency = 0; long long caps = 0; };   // caps: every circuit
MachineRun play(double sr, int block, double secs, const Controls& c, const std::vector<PanelEvent>& ev)
{
    auto m = std::make_unique<Machine>();
    m->setControls(c);
    std::string err;
    CHECK(m->prepare(sr, &err), "prepare: " + err);
    MachineRun r;
    const int n = (int)std::lround(secs * sr);
    r.out.resize((size_t)n);
    std::vector<PanelEvent> local;
    size_t e = 0;
    for (int pos = 0; pos < n; pos += block) {
        const int len = std::min(block, n - pos);
        blockEvents(ev, e, pos, len, local);
        m->process(r.out.data() + pos, nullptr, len, local.data(), (int)local.size());
        int count = 0;
        const Fired* f = m->lastTriggers(count);
        for (int i = 0; i < count; ++i) r.fired.push_back({ pos + f[i].offset, f[i].voice });
    }
    r.latency = m->latencySamples();
    r.caps = m->capHits();
    return r;
}

// The machine at sr (48 kHz unless given) in 512-sample blocks: the rows' step 1 set at 10 ms, START at 0.1 s, the
// given voices on, SPEED kSpeed, levels at 1.
MachineRun runMachine(std::initializer_list<int> rows, std::initializer_list<Voice> pressed, double secs, double sr = 48000)
{
    Controls c;
    c.speed = kSpeed;
    for (float& l : c.level) l = 1;
    for (Voice v : pressed) c.on[v] = true;
    const int press = (int)std::lround(0.01 * sr);
    std::vector<PanelEvent> ev;
    for (int row : rows) {
        ev.push_back({ press, PanelEvent::Step, row, 0, true });
        ev.push_back({ press, PanelEvent::Step, row, 0, false });
    }
    ev.push_back({ (int)std::lround(0.1 * sr), PanelEvent::Start });
    return play(sr, 512, secs, c, ev);
}
MachineRun runMachine(int row, std::initializer_list<Voice> pressed, double secs, double sr = 48000)
{
    return runMachine({ row }, pressed, secs, sr);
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
        const MachineRun r = runMachine(g.v, { g.v }, 0.5), base = runMachine(g.v, {}, 0.5);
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
    // The original's pairs 1 and 2 (BASS DRUM / BLOCK 1, TIMBAL 1 / BLOCK 2), both rows' step 1 set, both on: both fire
    // on the same sample, and the output holds both (both on minus the first alone is the second's strike).
    for (int pair = 0; pair < 2; ++pair) {
        const Voice up = pair == 0 ? BassDrum : Timbal1, lo = pair == 0 ? Block1 : Block2;
        const MachineRun both = runMachine({ up, lo }, { up, lo }, 0.5), u = runMachine({ up, lo }, { up }, 0.5),
                         l = runMachine({ up, lo }, { lo }, 0.5), base = runMachine({ up, lo }, {}, 0.5);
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

// ---- The three metals, as drawn (Task 6) ----

namespace {
// hz: the tank's 1/(2 pi sqrt(LC)) at the tuned L and C (Task 7). Drawn: 17522.4 Hz (L601 25 mH, C621 3.3 nF),
// 14338.9 Hz (L603 56 mH, C636 2.2 nF), 6786.4 Hz (L605 250 mH, C672 2.2 nF); tuned: L601 27.41 mH with C621 2.41 nF
// (the board's 2,2nF) and CYMBAL 1's L603 61.58 mH with C636 2.03 nF (round 9, option B: the level; round 5's option F
// had by-ear coils, 6.89 mH / 3.35 nF, 33127.5 Hz and 9.085 mH / 2.1 nF, 36437.5 Hz, the tanks above the band, before);
// L605 252.4 mH, C672 2.015 nF (round 4, CYMBAL 2's body level; 259.7 mH and 2.05 nF, 6897.7 Hz, before).
struct Metal { Voice v; const char* vca; const char* follower; const char* l; const char* rl; const char* c; double hz; };
constexpr Metal kMetals[] = { { Charleston, "Tr605", "Tr604", "L601", "RL601", "C621", 19582.0 },
                              { Cymbal1, "Tr610", "Tr609", "L603", "RL603", "C636", 14234.8 },
                              { Cymbal2, "Tr621", "Tr620", "L605", "RL605", "C672", 7057.3 } };

// A metal alone with the noise line running (Noise at kNoiseLevel, stepped every sample so two runs see the same
// noise), driven as voicesim drives it: line low, high from `on` for `len` samples (len < 0: high to the end), then
// low. out - rest (rest: the sample before `on`). asleepAt: the first sample it slept at after the strike, or -1.
struct MetalRun { std::vector<double> y; int asleepAt = -1; bool asleepAtRest = false; long long caps = 0; };
MetalRun metalAlone(Voice v, double secs, int on, int len)
{
    MetalRun r;
    VoiceBlock b;
    Noise nz;
    std::string err;
    if (!b.prepare(circuitText(kNetlist[v]), {}, &err) || !nz.prepare(&err)) {
        CHECK(false, std::string(kNetlist[v]) + ": " + err);
        return r;
    }
    nz.setLevel(kNoiseLevel);
    const int n = samples(secs);
    r.y.resize((size_t)n);
    double rest = 0;
    for (int i = 0; i < n; ++i) {
        trig(b, i >= on && (len < 0 || i < on + len) ? 12 : 0.05, true);
        nz.step();
        b.setNoise(nz.ac());
        b.step();
        if (i == on - 1) { rest = b.out(); r.asleepAtRest = b.asleep(); }
        if (i > on && r.asleepAt < 0 && b.asleep()) r.asleepAt = i;
        r.y[(size_t)i] = b.out();
    }
    for (double& s : r.y) s -= rest;
    r.caps = b.circuit().capHits();
    return r;
}

double rms(const std::vector<double>& y, int from, int to)
{
    double s = 0;
    for (int i = from; i < to; ++i) s += y[(size_t)i] * y[(size_t)i];
    return std::sqrt(s / std::max(1, to - from));
}

// Amplitude of y's component at hz over [from, to): one Hann-windowed DFT bin, amplitude-corrected.
double toneAmp(const std::vector<double>& y, int from, int to, double hz)
{
    double re = 0, im = 0, w = 0;
    for (int i = from; i < to; ++i) {
        const double h = 0.5 - 0.5 * std::cos(2 * kPi * (i - from) / (to - from)), ph = 2 * kPi * hz * i / kSimRate;
        re += h * y[(size_t)i] * std::cos(ph);
        im += h * y[(size_t)i] * std::sin(ph);
        w += h;
    }
    return 2 * std::sqrt(re * re + im * im) / w;
}

double db(double v) { return 20 * std::log10(v + 1e-30); }

// The voice's output at rest, never sleeping (its Circuit stepped directly): selected, line low (RTRIG kLowOhms,
// 0.05 V), the noise line running (if it has one), for secs; out + RMIX / RMIX2 x out2 (voicesim's mix; out alone
// without out2), less its mean.
std::vector<double> voiceAtRest(Voice v, double secs)
{
    Circuit c;
    Noise nz;
    std::string err;
    if (!c.load(circuitText(kNetlist[v]), kSimRate, {}, &err) || !nz.prepare(&err)) {
        CHECK(false, std::string(kNetlist[v]) + ": " + err);
        return {};
    }
    nz.setLevel(kNoiseLevel);
    c.setResistance(c.resistor("RTRIG"), kLowOhms, Change::Step);   // (reset() clears the marks)
    c.setSource(c.source("VTRIG"), 0.05, Change::Step);
    c.reset();
    const int vn = c.source("VNOISE"), out = c.node("out"), out2 = c.node("out2");
    const double w2 = out2 >= 0 ? c.value("RMIX") / c.value("RMIX2") : 0;
    std::vector<double> y((size_t)samples(secs));
    double mean = 0;
    for (double& s : y) {
        nz.step();
        if (vn >= 0) c.setSource(vn, nz.ac(), Change::Smooth);
        c.step();
        mean += s = c.v(out) + w2 * c.v(out2);
    }
    mean /= (double)y.size();
    for (double& s : y) s -= mean;
    return y;
}
}

// Each metal at its DC point (switch released, as prepare solves it): the follower and the VCA cut off.
TEST(test_metals_dc_op)
{
    for (const Metal& g : kMetals) {
        VoiceBlock b;
        std::string err;
        CHECK(b.prepare(circuitText(kNetlist[g.v]), {}, &err), std::string(kNetlist[g.v]) + ": " + err);
        const Circuit& c = b.circuit();
        const double vb = c.v(c.node("b")), vc = c.v(c.node("c")), fb = c.v(c.node("fb")), fe = c.v(c.node("fe")),
                     env = c.v(c.node("env"));
        std::printf("     %-10s %s Vbe %.4f V, Vc %.3f V; %s Vbe %.4f V; envelope %.4f V; out %.3g V\n", kNetlist[g.v],
                    g.vca, vb, vc, g.follower, fb - fe, env, b.out());
        CHECK(vb > -0.1 && vb < 0.5, std::string(kNetlist[g.v]) + ": the VCA cut off (Vbe < 0.5 V)");
        CHECK(fb - fe > -0.1 && fb - fe < 0.5, std::string(kNetlist[g.v]) + ": the follower cut off");
        CHECK(vc > 11.9 && vc <= 12, std::string(kNetlist[g.v]) + ": the collector at the rail through the coil");
    }
}

// Each metal through the machine: its switch pressed, its row's step 1 set, SPEED 0.904572. Its trigger fires and
// the output strikes, from quiet, within 2 ms of the audio that trigger starts.
TEST(test_metals_fire)
{
    for (const Metal& g : kMetals) {
        const std::string name = kNetlist[g.v];
        const MachineRun r = runMachine(g.v, { g.v }, 0.5), base = runMachine(g.v, {}, 0.5);
        const long long at = firstFired(r, g.v);
        CHECK(at > 2400, name + " fires");
        if (at <= 2400) continue;
        auto voice = [&](long long i) { return (double)r.out[(size_t)i] - base.out[(size_t)i]; };
        const long long a = at + r.latency;
        double before = 0, hit = 0;
        for (long long i = a - 2400; i < a; ++i) before = std::max(before, std::fabs(voice(i)));
        for (long long i = a; i < a + 96; ++i) hit = std::max(hit, std::fabs(voice(i)));   // 2 ms
        std::printf("     %-10s fired at %.2f ms; its output peaks at %.3g in the 50 ms before, %.3g in the 2 ms after\n",
                    name.c_str(), at * 1e3 / 48000, before, hit);
        CHECK(hit > 1e-3 && hit > 10 * before, name + " strikes within 2 ms, from quiet");
        CHECK(r.caps == 0, name + ": no cap hits");
    }
}

// The select pressed while the line is already high, the voice awake: RTRIG steps from open to 1 k with no source
// moving, and the follower charges the envelope cap within one sample. The envelope stays under the drive (about
// 9.5 V); under the trapezoidal rule it doubled on the next sample (17.9 / 17.0 / 16.0 V). The same for the SNARE's
// envelope (the metals' follower) and the ROLLING DRUM's hold cap C685 (its follower Tr632b, then D624: the drive is
// about 10.6 V, so the bound is 11 V).
TEST(test_metals_select_onto_high_line)
{
    struct Cap { Voice v; const char* node; double drive; };
    constexpr Cap kCaps[] = { { Charleston, "env", 10 }, { Cymbal1, "env", 10 }, { Cymbal2, "env", 10 },
                              { Snare, "env", 10 }, { RollingDrum, "h", 11 } };
    for (const Cap& g : kCaps) {
        const std::string name = kNetlist[g.v];
        VoiceBlock b;
        std::string err;
        CHECK(b.prepare(circuitText(kNetlist[g.v]), {}, &err), name + ": " + err);
        const int env = b.circuit().node(g.node);
        for (int i = 0; i < samples(0.005); ++i) { trig(b, 12, false); b.step(); }   // released, line high
        CHECK(!b.asleep(), name + ": awake when the select is pressed");
        double top = 0;
        for (int i = 0; i < samples(0.005); ++i) { trig(b, 12, true); b.step(); top = std::max(top, b.circuit().v(env)); }
        std::printf("     %-11s select pressed onto a high line: %s peaks at %.2f V\n", name.c_str(), g.node, top);
        CHECK(top > 5 && top < g.drive, name + ": the envelope charges, and no higher than its drive");
    }
}

// Each tank alone (its L, series RL and C, values from the netlist, the coil prewarped as there), let go from a DC
// current through the coil, rings within 0.5% of its pinned 1/(2 pi sqrt(LC)) (Metal::hz): rising zero crossings
// over 20 periods from 1 ms. The metals', then the SNARE's, TRIANGLE's and ROLLING DRUM's (Task 8, as drawn: L602 and
// L606 250 mH with 2.2 nF, L604 25 mH with 22 nF, all 6786.4 Hz; Task 9 tuned the TRIANGLE's to 27.5 mH with 24.2 nF,
// 6169.4 Hz, its RL604 200 ohms pulling the ring 0.4% under it; round 7 tuned the ROLLING DRUM's to 225 mH with
// 1.98 nF, 7540.4 Hz).
TEST(test_tanks_resonance)
{
    std::vector<Metal> tanks(std::begin(kMetals), std::end(kMetals));
    tanks.push_back({ Snare, "", "", "L602", "RL602", "C626", 6786.4 });
    tanks.push_back({ Triangle, "", "", "L604", "RL604", "C656", 6169.4 });
    tanks.push_back({ RollingDrum, "", "", "L606", "RL606", "C676", 7540.4 });
    for (const Metal& g : tanks) {
        Circuit v;
        std::string err;
        CHECK(v.load(circuitText(kNetlist[g.v]), kSimRate, {}, &err), err);
        const double l = v.value(g.l), rl = v.value(g.rl), c = v.value(g.c);
        const double f0 = 1 / (2 * kPi * std::sqrt(l * c));
        char net[256];
        std::snprintf(net, sizeof net, "I1 0 a 1e-3\nR1 a 0 1e9\n%s a m %.9g warp=%s\n%s m 0 %.9g\n%s a 0 %.9g\n", g.l, l,
                      g.c, g.rl, rl, g.c, c);
        Circuit t;
        CHECK(t.load(net, kSimRate, {}, &err), err);
        t.reset();
        t.setSource(t.source("I1"), 0, Change::Step);
        std::vector<double> y((size_t)samples(0.01));
        for (double& s : y) { t.step(); s = t.v(t.node("a")); }
        const double hz = ringHz(y, f0 / 4, samples(0.001), 20);   // from 1 ms: past the high-pass's own start
        std::printf("     %-10s %s %.4g H, %s %.4g F, %s %.0f ohms: pinned %.1f Hz, rings at %.1f Hz (%+.3f%%)\n",
                    kNetlist[g.v], g.l, l, g.c, c, g.rl, rl, g.hz, hz, (hz / g.hz - 1) * 100);
        CHECK(std::fabs(f0 / g.hz - 1) < 1e-4, std::string(kNetlist[g.v]) + ": the netlist's L and C give the pinned tank");
        CHECK(std::isfinite(hz) && std::fabs(hz / g.hz - 1) < 0.005, std::string(kNetlist[g.v]) + ": within 0.5%");
    }
}

// The noise line loaded by the five noise voices' input paths (noise.cir's "; load:" lines, their values through
// Noise::loadValues, as Noise loads them): the load is capacitively coupled, so the DC point doesn't move (piece 1's test_noise_dc_op values hold); the noise line's level
// drops a little (reported, against the unloaded generator driven by the same noise).
TEST(test_noise_loaded_dc_op)
{
    const std::string loaded(circuitText("noise"));
    std::string bare;
    int loads = 0;
    for (size_t p = 0; p < loaded.size();) {
        const size_t e = std::min(loaded.find('\n', p), loaded.size());
        const std::string line = loaded.substr(p, e + 1 - p);
        if (line.find("; load:") == std::string::npos) bare += line; else ++loads;
        p = e + 1;
    }
    for (const char* v : { "CHARLESTON", "SNARE", "CYMBAL 1", "CYMBAL 2", "ROLLING DRUM" })
        CHECK(loaded.find(std::string("; load: ") + v) != std::string::npos, std::string("a load from ") + v);
    Circuit a, b;
    std::string err;
    std::vector<PartOverride> values;
    CHECK(Noise::loadValues(values, &err), err);
    CHECK(a.load(loaded, kSimRate, values, &err), err);
    CHECK(b.load(bare, kSimRate, {}, &err), err);
    a.reset();
    b.reset();
    CHECK(a.dcConverged() && b.dcConverged(), "DC operating points");
    double dmax = 0;
    for (const char* n : { "nj", "c612", "e611", "noise" }) dmax = std::max(dmax, std::fabs(a.v(a.node(n)) - b.v(b.node(n))));
    const int na = a.node("noise"), nb = b.node("noise");
    const double dca = a.v(na), dcb = b.v(nb);
    // The same drive into both, Noise's way (INZ = level x a unit Gaussian); 0.5 s after 0.1 s.
    GaussNoise g;
    g.seed(1);
    const int ia = a.source("INZ"), ib = b.source("INZ");
    double sa = 0, sb = 0;
    for (int i = 0; i < samples(0.6); ++i) {
        const double x = kNoiseLevel * g.next();
        a.setSource(ia, x, Change::Smooth);
        b.setSource(ib, x, Change::Smooth);
        a.step();
        b.step();
        if (i >= samples(0.1)) { sa += std::pow(a.v(na) - dca, 2); sb += std::pow(b.v(nb) - dcb, 2); }
    }
    const double ratio = std::sqrt(sa / sb), m = samples(0.5);
    std::printf("     noise: %d load lines; DC shift %.3g V (noise line %.4f V); %.3f mV rms loaded, %.3f unloaded (%+.2f dB)\n",
                loads, dmax, dca, 1e3 * std::sqrt(sa / m), 1e3 * std::sqrt(sb / m), db(ratio));
    CHECK(loads == 20, "four parts for each of the five voices");
    CHECK(dmax < 1e-6, "the load doesn't move the DC point");
    CHECK(ratio > 0.9 && ratio < 1.0, "the load lowers the noise line a little");
}

// noise.cir's load parts follow the voices' (Noise.h kNoiseLoads): each map entry's voice is the one noise.cir's
// "; load: VOICE" tag names, each loaded value is its voice's part, and a voice's override (voicesim's) reaches its
// load and nothing else. noise.cir's own numbers are documentation: one out of date is a printed warning, not a
// failure.
TEST(test_noise_loads_mirror_voices)
{
    Noise n, o;
    std::string err;
    CHECK(n.prepare(&err), err);
    for (const NoiseLoad& l : kNoiseLoads) {
        const std::string what = std::string(l.load) + " (" + l.voice + ".cir's " + l.part + ")";
        double voice = NAN, copy = NAN;
        CHECK(netlistValue(circuitText(l.voice), l.part, voice), what + ": in the voice");
        CHECK(netlistValue(circuitText("noise"), l.load, copy), what + ": in noise.cir");
        CHECK(n.circuit().value(l.load) == voice, what + ": loaded as the voice's");
        if (copy != voice) std::printf("     WARNING: noise.cir's %s reads %g, the voice's %g (documentation only)\n", l.load, copy, voice);
        // The tag: the text after "; load: " on l.load's line, up to the '.', against the voice's netlist name.
        const std::string text(circuitText("noise"));
        const size_t at = text.find("\n" + std::string(l.load) + " "), tag = text.find("; load: ", at);
        std::string name = tag == std::string::npos ? "" : text.substr(tag + 8, text.find('.', tag) - tag - 8), key;
        for (char ch : name) if (ch != ' ') key += (char)std::tolower((unsigned char)ch);
        CHECK(at != std::string::npos && key == l.voice, what + ": noise.cir tags it \"" + name + "\"");
    }
    CHECK(o.prepare(&err, 1, {}, "cymbal2", { { "C670", 400e-9 }, { "R735", 20e3 } }), err);
    CHECK(o.circuit().value("C670") == 400e-9, "a CYMBAL 2 override reaches its load");
    for (const NoiseLoad& l : kNoiseLoads)
        if (std::string(l.load) != "C670") CHECK(o.circuit().value(l.load) == n.circuit().value(l.load), std::string(l.load) + " unmoved");
}

// Report (round 1 figures, not targets): each metal's leak at rest and its level at 3.4 and 6.8 kHz (the recordings'
// whines; CYMBAL 2's tank is drawn at 6.8 kHz), whether it sleeps after its strike, and its falling edge (the run with
// the step line's usual high time minus the same run with the line held high: what the falling edge adds).
TEST(test_metals_report)
{
    const int on = samples(0.5), len = (int)std::lround(kGateMs * 1e-3 * kSimRate);
    for (const Metal& g : kMetals) {
        const std::string name = kNetlist[g.v];
        const MetalRun a = metalAlone(g.v, 4.5, on, len), h = metalAlone(g.v, 4.5, on, -1);
        if (a.y.empty() || h.y.empty()) continue;
        // At rest, 0.1-0.5 s of voiceAtRest (VoiceBlock would hold out once asleep).
        const std::vector<double> q = voiceAtRest(g.v, 0.5);
        if (q.empty()) continue;
        const int r0 = samples(0.1), r1 = samples(0.5), fall = on + len;
        const double leak = rms(q, r0, r1), t34 = toneAmp(q, r0, r1, 3400), t68 = toneAmp(q, r0, r1, 6800);
        const double strike = rms(a.y, on, on + samples(0.02));
        double peak = 0;
        for (double s : a.y) peak = std::max(peak, std::fabs(s));
        std::vector<double> d(a.y.size());
        for (size_t i = 0; i < d.size(); ++i) d[i] = a.y[i] - h.y[i];
        const double edge = rms(d, fall, fall + samples(0.02));
        const std::string sleep = a.asleepAt < 0 ? "awake 4 s after its strike"
            : "asleep " + std::to_string((int)std::lround((a.asleepAt - on) * 1e3 / kSimRate)) + " ms after its strike";
        std::printf("     %-10s rest: leak %.0f dB re 1 V rms, 3.4 kHz %.0f dB, 6.8 kHz %.0f dB; strike %.3g V rms (peak %.3g V)\n",
                    name.c_str(), db(leak), db(t34), db(t68), strike, peak);
        std::printf("     %-10s falling edge adds %.0f dB re the strike (20 ms each); %s at rest; %s\n", name.c_str(),
                    db(edge / strike), a.asleepAtRest ? "asleep" : "awake", sleep.c_str());
        CHECK(std::isfinite(leak) && leak < 1e-3, name + ": leak at rest finite and under -60 dB");
        CHECK(std::isfinite(strike) && strike > 10 * leak, name + ": the strike stands over the rest");
        CHECK(std::isfinite(edge) && edge < strike * std::pow(10.0, -25 / 20.0),
              name + ": the gate's falling edge adds under -25 dB re the strike (round 5: the click the diode-node step rule removed)");
        CHECK(a.caps == 0 && h.caps == 0, name + ": no cap hits");
    }
}

// Each metal through Machine (its row's step 1, its select pressed; less the same run without it): the body's -20 dB
// time and the spectral centroid below 16 kHz, regression pins within 10% of the tuned voice's (Task 7, measured with
// this test at the commit): they catch a change, not a move away from the recording. Beside each body pin the test
// prints the recording's -20 dB time (the spec: hi-hat 60 ms, CYMBAL 1 216 ms, CYMBAL 2 317 ms) and the gap. CYMBAL 1's
// shortfall (about -12% since round 9; -27% with round 5's option F) is accepted by ear: a documented gap, not checked. Body: the 5 ms RMS's median over 10-30 ms after the strike; the -20 dB time is the last point
// it stands over a tenth of that. Like tools/voicecheck.py's body_measure but on the whole band: without its 1 kHz
// high-pass (our render has no hum) or its 16 kHz low-pass. Centroid: magnitude-weighted, Hann window, 8192 host samples from the strike, 0-16 kHz.
TEST(test_metals_tuned)
{
    struct Pin { Voice v; double bodyMs, centroidHz, recordedMs; };
    // Measured by this test at the tuning commit (2026-12-02, MSVC). CYMBAL 2 re-pinned at round 4 (its body level,
    // the user: too quiet; the body held closer to the recording's from 50 to 300 ms, so the -20 dB time moves out; was 306.5 / 7575).
    // The hi-hat and CYMBAL 1 re-pinned at round 5 (option F: the tanks above the band and less VCA base current, for
    // the recordings' 1-16 kHz 1/3 octaves; was 59.4 / 12273 and 189.9 / 10679). CYMBAL 1's body is now short of the
    // recording's 216 ms (the spec; body_measure gave 214), as option F was when picked, by ear. The hi-hat's centroid re-pinned after the review
    // held C622 to its 10% (0.82n -> 0.9n; was 11183). The hi-hat and CYMBAL 1 re-pinned at round 9 (2026-12-03, option
    // B: the drawn coils back, for the level; was 61.7 / 11146 and 157.7 / 11042).
    constexpr Pin kPins[] = { { Charleston, 63.4, 12763, 60 }, { Cymbal1, 189.9, 10396, 216 }, { Cymbal2, 336.7, 7566, 317 } };
    const double sr = 48000;
    for (const Pin& p : kPins) {
        const std::string name = kNetlist[p.v];
        const MachineRun r = runMachine(p.v, { p.v }, 0.8), base = runMachine(p.v, {}, 0.8);
        const long long at = firstFired(r, p.v);
        CHECK(at > 0, name + " fires");
        if (at <= 0) continue;
        std::vector<double> y;
        for (size_t i = (size_t)(at + r.latency); i < r.out.size(); ++i) y.push_back((double)r.out[i] - base.out[i]);
        const int w = (int)(0.005 * sr);
        std::vector<double> e(y.size());
        double acc = 0;
        for (size_t i = 0; i < y.size(); ++i) {
            acc += y[i] * y[i];
            if (i >= (size_t)w) acc -= y[i - w] * y[i - w];
            e[i] = std::sqrt(std::max(acc, 0.0) / w);
        }
        std::vector<double> mid(e.begin() + (long)(0.010 * sr), e.begin() + (long)(0.030 * sr));
        std::nth_element(mid.begin(), mid.begin() + (long)mid.size() / 2, mid.end());
        const double body = mid[mid.size() / 2];
        size_t last = 0;
        for (size_t i = 0; i < e.size(); ++i) if (e[i] > 0.1 * body) last = i;
        const double bodyMs = last * 1e3 / sr;
        const int n = 8192;
        double num = 0, den = 0;
        for (int k = 1; k * sr / n <= 16000; ++k) {
            double re = 0, im = 0;
            for (int i = 0; i < n && i < (int)y.size(); ++i) {
                const double h = 0.5 - 0.5 * std::cos(2 * kPi * i / n), ph = 2 * kPi * k * i / n;
                re += h * y[(size_t)i] * std::cos(ph);
                im -= h * y[(size_t)i] * std::sin(ph);
            }
            const double mag = std::sqrt(re * re + im * im);
            num += k * sr / n * mag;
            den += mag;
        }
        const double centroid = num / den;
        std::printf("     %-10s body -20 dB at %.1f ms (pinned %.1f; the recording's %.0f ms, %+.0f%%), centroid below 16 kHz %.0f Hz "
                    "(pinned %.0f)\n", name.c_str(), bodyMs, p.bodyMs, p.recordedMs, (bodyMs / p.recordedMs - 1) * 100, centroid,
                    p.centroidHz);
        CHECK(std::fabs(bodyMs / p.bodyMs - 1) <= 0.1, name + ": regression pin: body -20 dB time within 10% of the tuned render's");
        CHECK(std::fabs(centroid / p.centroidHz - 1) <= 0.1, name + ": regression pin: centroid within 10% of the tuned render's");
        CHECK(r.caps == 0, name + ": no cap hits");
    }
}

// Each metal's level through Machine re the SNARE's (round 9). A solo run: its row's odd steps set (steps 1, 3 ... 15,
// then the next bar's 1), its select pressed, row levels at 1, SPEED kSpeed, 48 kHz. Each hit's sample peak over the
// 60 ms from its trigger's audio, the median over the hits, in dB re the SNARE's run the same way. Against the
// recording's solo runs by the same measure (hits/index.csv's hits with a 100 ms gap or more, measured 2026-12-03:
// CHARLESTON +10.7, CYMBAL 1 +3.6, CYMBAL 2 +11.5 dB re the SNARE), within 6 dB: the recording's row faders are
// unknown, and the window absorbs that. Peak-matched A/Bs hide a voice's level: round 5's option F left the hi-hat
// and CYMBAL 1 37.0 and 42.2 dB short by this measure (pk60; Task 10's 2 ms peak gave about 36 and 41), and nobody
// heard it.
TEST(test_metals_level)
{
    struct Want { Voice v; double recordedDb; };
    constexpr Want kWant[] = { { Charleston, 10.7 }, { Cymbal1, 3.6 }, { Cymbal2, 11.5 } };
    const double sr = 48000;
    auto level = [&](Voice v, long long& caps) -> double {
        Controls c;
        c.speed = kSpeed;
        for (float& l : c.level) l = 1;
        c.on[v] = true;
        std::vector<PanelEvent> ev;
        const int press = (int)std::lround(0.01 * sr);
        for (int k = 0; k < 16; k += 2) {
            ev.push_back({ press, PanelEvent::Step, v, k, true });
            ev.push_back({ press, PanelEvent::Step, v, k, false });
        }
        ev.push_back({ (int)std::lround(0.1 * sr), PanelEvent::Start });
        const MachineRun r = play(sr, 512, 2.9, c, ev);
        std::vector<double> peaks;
        for (const Strike& f : r.fired) {
            if (f.voice != v) continue;
            double p = 0;
            const long long a = f.at + r.latency, b = std::min<long long>(a + (long long)(0.06 * sr), (long long)r.out.size());
            for (long long i = a; i < b; ++i) p = std::max(p, (double)std::fabs(r.out[(size_t)i]));
            peaks.push_back(p);
        }
        caps = r.caps;
        CHECK(peaks.size() >= 8, std::string(kNetlist[v]) + ": eight hits or more");
        if (peaks.empty()) return NAN;
        std::nth_element(peaks.begin(), peaks.begin() + (long)peaks.size() / 2, peaks.end());
        return db(peaks[peaks.size() / 2]);
    };
    long long caps = 0;
    const double snare = level(Snare, caps);
    CHECK(caps == 0, "snare: no cap hits");
    for (const Want& w : kWant) {
        const std::string name = kNetlist[w.v];
        const double rel = level(w.v, caps) - snare;
        std::printf("     %-10s %+.1f dB re the SNARE (the recording's %+.1f, gap %+.1f)\n", name.c_str(), rel, w.recordedDb,
                    w.recordedDb - rel);
        CHECK(std::isfinite(rel) && std::fabs(rel - w.recordedDb) <= 6, name + ": its level re the SNARE within 6 dB of the recording's");
        CHECK(caps == 0, name + ": no cap hits");
    }
}

// Machine::prepareVoice (render --set) on a voice that reaches its mixing resistor DC-coupled, with an override that
// moves its rest output: the output stage's DC point and the removed dc follow it, so the stopped machine is as silent
// from its first sample as after prepare() alone (review of 1721a8e: the old DC point stayed, and the output started
// off its rest and settled).
TEST(test_machine_prepare_voice_dc)
{
    struct Case { Voice v; PartOverride ov; };
    const Case kCases[] = { { BassDrum, { "Q601", 420 } }, { Clave, { "R631", 15.75e3 } } };
    auto quiet = [](Machine& m) {
        std::vector<float> y(4800);   // 0.1 s at 48 kHz
        m.process(y.data(), nullptr, (int)y.size(), nullptr, 0);
        double peak = 0;
        for (float s : y) peak = std::max(peak, (double)std::fabs(s));
        return peak;
    };
    Controls c;
    for (float& l : c.level) l = 1;
    c.volume = 1;
    for (const Case& k : kCases) {
        const std::string name = kNetlist[k.v];
        VoiceBlock a, b;
        std::string err;
        CHECK(a.prepare(circuitText(kNetlist[k.v]), {}, &err) && b.prepare(circuitText(kNetlist[k.v]), { k.ov }, &err), err);
        Machine plain, set;
        plain.setControls(c);
        set.setControls(c);
        CHECK(plain.prepare(48000, &err) && set.prepare(48000, &err), "prepare: " + err);
        CHECK(set.prepareVoice(k.v, { k.ov }, &err), "prepareVoice: " + err);
        const double p0 = quiet(plain), p1 = quiet(set);
        std::printf("     %-9s %s %g moves its rest output %+.4f V; stopped machine's peak over 0.1 s: %.3g after prepare(), "
                    "%.3g after prepareVoice()\n", name.c_str(), k.ov.name.c_str(), k.ov.value, b.out() - a.out(), p0, p1);
        CHECK(std::fabs(b.out() - a.out()) > 1e-4, name + ": the override moves the rest output");
        CHECK(p1 <= std::max(1e-6, 2 * p0), name + ": silent from the first sample, as after prepare()");
    }
}

// ---- SNARE, TRIANGLE and ROLLING DRUM, as drawn (Task 8) ----

namespace {
constexpr Voice kTrio[] = { Snare, Triangle, RollingDrum };
const int kGateSamples = (int)std::lround(kGateMs * 1e-3 * kSimRate);

// A trio voice alone with the noise line running (as metalAlone) and SPEED's ganged half at taperA(speed), driven as
// voicesim drives it: line low, high from `on` for `len` samples (len < 0: high to the end), then low. y: out + RMIX /
// RMIX2 x out2 (voicesim's mix); out1, out2: each output alone; each less its level at the sample before `on`. The ROLLING DRUM's
// strikes: its hits (round 7: hits, not clicks), the samples its envelope C674 (node env) starts rising at: tn's
// rise re-fires it through D621 (the noise burst) and kicks the tone; tn's fall only kicks the tone (a click, not
// counted). From `on`. clicks: the samples tn falls through 6 V at (R760 pulls it to 12 V), from `on`. hold: samples
// from the line's fall until
// its hold cap C685 (node h) is under 1 V (-1: never).
struct TrioRun {
    std::vector<double> y, out1, out2;
    std::vector<int> strikes, clicks;
    int hold = -1, asleepAt = -1;
    bool asleepAtRest = false;
    long long caps = 0;
};
TrioRun trioAlone(Voice v, double secs, int on, int len, double speed = kSpeed)
{
    TrioRun r;
    VoiceBlock b;
    Noise nz;
    std::string err;
    if (!b.prepare(circuitText(kNetlist[v]), {}, &err) || !nz.prepare(&err)) {
        CHECK(false, std::string(kNetlist[v]) + ": " + err);
        return r;
    }
    nz.setLevel(kNoiseLevel);
    b.setSpeed(taperA(speed));
    const Circuit& c = b.circuit();
    const double w2 = c.node("out2") >= 0 ? c.value("RMIX") / c.value("RMIX2") : 0;
    const int tn = c.node("tn"), h = c.node("h"), n = samples(secs), off = len < 0 ? n : on + len;
    r.y.resize((size_t)n);
    r.out1.resize((size_t)n);
    r.out2.resize((size_t)n);
    const int env = c.node("env");
    double rest = 0, rest2 = 0, lastEnv = env >= 0 ? c.v(env) : 0, lastD = 0, lastTn = tn >= 0 ? c.v(tn) : 0;
    for (int i = 0; i < n; ++i) {
        trig(b, i >= on && i < off ? 12 : 0.05, true);
        nz.step();
        b.setNoise(nz.ac());
        b.step();
        if (i == on - 1) { rest = b.out(); rest2 = b.out2(); r.asleepAtRest = b.asleep(); }
        if (i > on && r.asleepAt < 0 && b.asleep()) r.asleepAt = i;
        r.y[(size_t)i] = b.out() + w2 * b.out2();
        r.out1[(size_t)i] = b.out();
        r.out2[(size_t)i] = b.out2();
        if (tn >= 0) {
            const double d = c.v(env) - lastEnv;   // the envelope rises only while D621 conducts
            if (i >= on && d > 0.01 && lastD <= 0.01) r.strikes.push_back(i);
            lastD = d;
            lastEnv = c.v(env);
            if (i >= on && lastTn >= 6 && c.v(tn) < 6) r.clicks.push_back(i);
            lastTn = c.v(tn);
            if (i >= off && r.hold < 0 && c.v(h) < 1) r.hold = i - off;
        }
    }
    for (size_t i = 0; i < r.y.size(); ++i) { r.y[i] -= rest + w2 * rest2; r.out1[i] -= rest; r.out2[i] -= rest2; }
    r.caps = c.capHits();
    return r;
}

// The mean re-strike period from the second strike on: the first lands wherever the astable's phase was when the
// gate opened (it is frozen while the voice sleeps), so its interval to the next is a part of a period (round 7's noise tuning: 0.35 ms
// after the edge, against 9.3 ms before, moved the mean at SPEED 0.85 by 2.7%).
double meanPeriodMs(const std::vector<int>& s)
{
    return s.size() < 3 ? NAN : (s.back() - s[1]) * 1e3 / kSimRate / (double)(s.size() - 2);
}

double ms(int n) { return n * 1e3 / kSimRate; }

// y's 5 ms trailing RMS from `from` on: the last time (ms after `from`) it is above `ref` (ref <= 0: its maximum)
// times 10^(dB/20).
double decayMs(const std::vector<double>& y, int from, double dB, double ref = 0)
{
    const int w = samples(0.005);
    std::vector<double> e;
    double acc = 0;
    for (size_t i = (size_t)from; i < y.size(); ++i) {
        acc += y[i] * y[i];
        if (i >= (size_t)(from + w)) acc -= y[i - w] * y[i - w];
        e.push_back(std::sqrt(std::max(acc, 0.0) / w));
    }
    if (ref <= 0) for (double v : e) ref = std::max(ref, v);
    size_t last = 0;
    for (size_t i = 0; i < e.size(); ++i) if (e[i] > ref * std::pow(10.0, dB / 20)) last = i;
    return ms((int)last);
}

// body_measure's body (voicecheck): the median of y's 5 ms trailing RMS over 10-30 ms after `from`.
double bodyLevel(const std::vector<double>& y, int from)
{
    std::vector<double> e;
    const int w = samples(0.005);
    for (int i = from + samples(0.010); i < from + samples(0.030); ++i) e.push_back(rms(y, i - w, i));
    std::nth_element(e.begin(), e.begin() + (long)e.size() / 2, e.end());
    return e[e.size() / 2];
}

// Where in [lo, hi] (step Hz) toneAmp over [from, to) peaks.
double peakHz(const std::vector<double>& y, int from, int to, double lo, double hi, double step)
{
    double best = 0, at = NAN;
    for (double f = lo; f <= hi; f += step) {
        const double a = toneAmp(y, from, to, f);
        if (a > best) { best = a; at = f; }
    }
    return at;
}
}

// Each voice at its DC point (switch released, as prepare solves it): the VCA (and the SNARE's and ROLLING DRUM's
// followers) cut off, its collector at the rail through the coil; each tone transistor active; the ROLLING DRUM's
// re-strike path shut (Tr626 and Tr628 on, the hold cap empty).
TEST(test_trio_dc_op)
{
    for (Voice v : kTrio) {
        const std::string name = kNetlist[v];
        VoiceBlock b;
        std::string err;
        CHECK(b.prepare(circuitText(name), {}, &err), name + ": " + err);
        if (!b.loaded()) continue;
        const Circuit& c = b.circuit();
        auto V = [&](const char* n) { return c.v(c.node(n)); };   // 0 for a node the voice doesn't have
        const double vb = V("b"), vc = V("c"), tbe = V("tb") - V("te"), tce = V("tc") - V("te");
        std::printf("     %-11s VCA Vbe %.4f V, Vc %.3f V; tone Vbe %.3f V, Vce %.3f V", name.c_str(), vb, vc, tbe, tce);
        if (v == Snare) std::printf("; follower Vbe %.4f V", V("fb") - V("fe"));
        if (v == RollingDrum)
            std::printf("; follower Vbe %.4f V; hold %.4f V, Tr626 Vce %.4f V, trigger node %.4f V", V("tin") - V("fr"),
                        V("h"), V("q"), V("tn"));
        std::printf("\n");
        CHECK(vb > -0.1 && vb < 0.5, name + ": the VCA cut off (Vbe < 0.5 V)");
        CHECK(vc > 11.9 && vc <= 12, name + ": the VCA's collector at the rail through the coil");
        CHECK(tbe > 0.5 && tbe < 0.8, name + ": the tone's Vbe in 0.5-0.8 V");
        CHECK(tce > 0.3, name + ": the tone's Vce over 0.3 V");
        if (v == Snare) CHECK(V("fb") - V("fe") < 0.5, name + ": the follower cut off");
        if (v == RollingDrum) {
            CHECK(V("tin") - V("fr") < 0.5, name + ": the follower cut off");
            CHECK(V("h") < 0.1 && V("q") < 0.2 && V("tn") < 0.2, name + ": the re-strike path shut at rest");
        }
    }
}

// Each voice through the machine: its switch pressed, its row's step 1 set, SPEED 0.904572. Its trigger fires and the
// output strikes, from quiet: within 2 ms of the audio that trigger starts, the ROLLING DRUM within 25 ms (its strikes
// come from its astable, which runs free behind the gate, so the first hit lands up to the half tn is low in, 19 ms as
// applied, after the trigger: tn is held low while gated, so the first event is a rise, a hit).
TEST(test_trio_fire)
{
    for (Voice v : kTrio) {
        const std::string name = kNetlist[v];
        const MachineRun r = runMachine(v, { v }, 0.5), base = runMachine(v, {}, 0.5);
        const long long at = firstFired(r, v);
        CHECK(at > 2400, name + " fires");
        if (at <= 2400) continue;
        auto voice = [&](long long i) { return (double)r.out[(size_t)i] - base.out[(size_t)i]; };
        const long long a = at + r.latency, win = v == RollingDrum ? 1200 : 96;
        double before = 0, hit = 0;
        for (long long i = a - 2400; i < a; ++i) before = std::max(before, std::fabs(voice(i)));
        for (long long i = a; i < a + win; ++i) hit = std::max(hit, std::fabs(voice(i)));
        std::printf("     %-11s fired at %.2f ms; its output peaks at %.3g in the 50 ms before, %.3g in the %.0f ms after\n",
                    name.c_str(), at * 1e3 / 48000, before, hit, win / 48.0);
        CHECK(hit > 1e-3 && hit > 10 * before, name + " strikes, from quiet");
        CHECK(r.caps == 0, name + ": no cap hits");
    }
}

// The SNARE's and ROLLING DRUM's second outputs move on a hit: out2 swings over 10 mV. As drawn, each tone reaches
// its second mixing resistor (R651 / R743) through C628 / C678, so out2 carries the tone and out the noise part.
TEST(test_second_outputs)
{
    for (Voice v : { Snare, RollingDrum }) {
        const TrioRun r = trioAlone(v, 0.3, samples(0.01), kGateSamples);
        double peak = 0;
        for (double s : r.out2) peak = std::max(peak, std::fabs(s));
        std::printf("     %-11s out2 swings %.3f V on a hit\n", kNetlist[v], peak);
        CHECK(std::isfinite(peak) && peak > 0.01, std::string(kNetlist[v]) + ": out2 moves over 10 mV");
    }
}

// The ROLLING DRUM at SPEED 0.904572, driven as voicesim drives it (Task 9, round 7), its hits counted by
// trioAlone (the envelope re-fired at tn's rise; tn's fall only kicks the tone, a click). The requirement is the
// recording's, counted the same way (its >4 kHz noise rising at a hit, not at a click): a hit every 43.6 ms within 5%
// (its >4 kHz envelope repeats at 43-44 ms) and 7-9 hits, the last at 307-351 ms. Its events, 21.6-21.9 ms apart,
// alternate hit and tone-only click, so between consecutive hits tn falls once, 35-65% of the way (option F, C683
// 330n, makes the astable about symmetric for it; as applied: 9 hits every 42.1 ms, each click at 55%). The hold (the
// line's fall to C685 under 1 V, within 10% of 349.1 ms, measured by this test, MSVC) is a regression pin of the
// applied state, not a requirement. And the roll is over and the output asleep within 3 s.
TEST(test_roll_restrike)
{
    const TrioRun r = trioAlone(RollingDrum, 3.0, samples(0.01), kGateSamples);
    constexpr double kRecordedMs = 43.6, kHoldMs = 349.1;   // the recording's hit period; the hold's pin (MSVC)
    const double p = meanPeriodMs(r.strikes);
    std::printf("     rollingdrum: %zu hits every %.2f ms (the recording's hits every %.1f ms, %+.1f%%; the first %.2f ms after "
                "the edge); hold %.2f ms after the line falls (pinned %.1f); asleep %.0f ms after the edge\n",
                r.strikes.size(), p, kRecordedMs, (p / kRecordedMs - 1) * 100,
                r.strikes.empty() ? NAN : ms(r.strikes[0] - samples(0.01)), ms(r.hold), kHoldMs, ms(r.asleepAt - samples(0.01)));
    CHECK(std::isfinite(p) && std::fabs(p / kRecordedMs - 1) < 0.05, "the recording's hit period, 43.6 ms within 5%");
    CHECK(r.strikes.size() >= 7 && r.strikes.size() <= 9, "the recording's 7-9 hits");
    for (size_t k = 0; k + 1 < r.strikes.size(); ++k) {
        int n = 0;
        double at = NAN;
        for (int c : r.clicks)
            if (c > r.strikes[k] && c < r.strikes[k + 1]) { ++n; at = double(c - r.strikes[k]) / (r.strikes[k + 1] - r.strikes[k]); }
        std::printf("     hit %zu: %d click(s), at %.0f%% of the way to the next\n", k + 1, n, at * 100);
        CHECK(n == 1 && at >= 0.35 && at <= 0.65, "one tone-only click (tn's fall) 35-65% of the way between hits");
    }
    CHECK(r.hold > 0 && std::fabs(ms(r.hold) / kHoldMs - 1) <= 0.1, "regression pin (option F, not a requirement): the hold within 10% of 349.1 ms");
    CHECK(r.asleepAt >= 0, "the roll stops and the output sleeps within 3 s");
    CHECK(r.caps == 0, "no cap hits");
}

// SPEED's ganged half Dw901/1 sits in the roll's hold circuit (it biases Tr631, the hold cap's sink), not in its
// astable, as drawn: the re-strike period at SPEED 0.95 is the one at 0.85 (within 2%), and the hold, so the roll, is
// longer at 0.95 (round 7's lug order: the roll lengthens as SPEED turns up, the only order that reaches the
// recording's whole-step rolls; the drawing has no lug order). The plan's "the period is shorter at
// 0.95" doesn't hold for the drawing: SPEED's half doesn't reach the astable.
TEST(test_roll_speed_direction)
{
    const TrioRun a = trioAlone(RollingDrum, 1.5, samples(0.01), kGateSamples, 0.85),
                  b = trioAlone(RollingDrum, 1.5, samples(0.01), kGateSamples, 0.95);   // 1.5 s: the tuned roll's hold
    const double pa = meanPeriodMs(a.strikes), pb = meanPeriodMs(b.strikes);
    std::printf("     rollingdrum: SPEED 0.85: %zu strikes every %.2f ms, hold %.2f ms; SPEED 0.95: %zu strikes every %.2f ms, "
                "hold %.2f ms\n", a.strikes.size(), pa, ms(a.hold), b.strikes.size(), pb, ms(b.hold));
    CHECK(std::isfinite(pa) && std::isfinite(pb) && std::fabs(pb / pa - 1) < 0.02, "the period doesn't follow SPEED");
    CHECK(a.hold > 0 && b.hold > 0 && b.hold > a.hold, "the roll is longer at SPEED 0.95 than at 0.85 (round 7's lug order)");
    CHECK(a.caps == 0 && b.caps == 0, "no cap hits");
}

// SPEED at its ends (Dw901/1's halves at 1 ohm and 470 k): the netlist converges with no cap hits, the output stays
// finite, and it strikes.
TEST(test_roll_speed_extremes)
{
    for (double s : { 0.0, 1.0 }) {
        const TrioRun r = trioAlone(RollingDrum, 1.0, samples(0.01), kGateSamples, s);
        bool finite = !r.y.empty();
        for (double y : r.y) finite = finite && std::isfinite(y);
        std::printf("     rollingdrum: SPEED %.0f: %zu strikes, hold %.2f ms, cap hits %lld\n", s, r.strikes.size(), ms(r.hold),
                    r.caps);
        CHECK(finite, "the output stays finite");
        CHECK(r.caps == 0, "no cap hits");
        CHECK(!r.strikes.empty(), "it strikes");
    }
}

// Report (figures, not targets; the regression pins are test_trio_tuned's and test_roll_restrike's), each voice: its leak at rest and its level there at 3.4 and 6.8 kHz (the
// recordings' whines; all three have a 6.8 kHz tank), its tone (the SNARE's and ROLLING DRUM's twin-T rings on out2,
// the ROLLING DRUM's after its last strike; the TRIANGLE's two partials), whether it sleeps after its strike, and its
// falling edge (the run with the step line's usual high time minus the same run with the line held high, over 20 ms
// after the fall), held to the metals' -25 dB re the strike (test_metals_report: the gate click round 5 removed; the SNARE's noise
// part is the metals' topology, and the ROLLING DRUM's hold now lasts about 350 ms past the fall, so its 20 ms are
// all before its gate closes).
TEST(test_trio_report)
{
    const int on = samples(0.5), fall = on + kGateSamples;
    for (Voice v : kTrio) {
        const std::string name = kNetlist[v];
        const TrioRun a = trioAlone(v, 2.0, on, kGateSamples), h = trioAlone(v, 2.0, on, -1);
        const std::vector<double> q = voiceAtRest(v, 0.5);
        if (a.y.empty() || h.y.empty() || q.empty()) continue;
        const int r0 = samples(0.1), r1 = samples(0.5);
        const double leak = rms(q, r0, r1), t34 = toneAmp(q, r0, r1, 3400), t68 = toneAmp(q, r0, r1, 6800);
        const double strike = rms(a.y, on, on + samples(0.02));
        double peak = 0;
        for (double s : a.y) peak = std::max(peak, std::fabs(s));
        std::vector<double> d(a.y.size());
        for (size_t i = 0; i < d.size(); ++i) d[i] = a.y[i] - h.y[i];
        const double edge = rms(d, fall, fall + samples(0.02));
        const std::string sleep = a.asleepAt < 0 ? "awake 1.5 s after its strike"
            : "asleep " + std::to_string((int)std::lround(ms(a.asleepAt - on))) + " ms after its strike";
        std::printf("     %-11s rest: leak %.0f dB re 1 V rms, 3.4 kHz %.0f dB, 6.8 kHz %.0f dB; strike %.3g V rms (peak %.3g V)\n",
                    name.c_str(), db(leak), db(t34), db(t68), strike, peak);
        std::printf("     %-11s falling edge adds %.0f dB re the strike; %s at rest; %s\n", name.c_str(), db(edge / strike),
                    a.asleepAtRest ? "asleep" : "awake", sleep.c_str());
        CHECK(std::isfinite(leak) && leak < 1e-3, name + ": leak at rest finite and under -60 dB");
        CHECK(std::isfinite(strike) && strike > 10 * leak, name + ": the strike stands over the rest");
        CHECK(std::isfinite(edge) && edge < strike * std::pow(10.0, -25 / 20.0),
              name + ": the gate's falling edge adds under -25 dB re the strike (as the metals)");
        CHECK(a.caps == 0 && h.caps == 0, name + ": no cap hits");
        if (v == Triangle) {
            // Tr618 runs on once struck (a twin-T oscillator with no trigger), so sleep, with its 1e-4 V band, is the
            // only thing that stops it costing CPU after a hit.
            CHECK(a.asleepAt >= 0, name + ": asleep after its strike, though Tr618 runs on");
            const double lo = peakHz(a.y, on, on + samples(0.03), 2000, 5000, 5), hi = peakHz(a.y, on, on + samples(0.03), 5000, 9000, 5);
            std::printf("     %-11s partials %.0f Hz (Tr618's twin-T) and %.0f Hz (%.3f x)\n", name.c_str(), lo, hi, hi / lo);
            CHECK(std::isfinite(lo) && std::isfinite(hi) && lo > 2000 && hi > 5000 && std::fabs(hi / lo / 2 - 1) < 0.03,
                  name + ": the tone's partial in 2-5 kHz, the tank's at its second harmonic");
        } else {
            const int from = (v == RollingDrum ? (a.strikes.empty() ? on : a.strikes.back()) : on) + samples(0.005);
            const double hz = ringHz(a.out2, 100, from, 10);
            std::printf("     %-11s tone (out2) rings at %.1f Hz\n", name.c_str(), hz);
            CHECK(std::isfinite(hz) && hz > 150 && hz < 400, name + ": the tone in 150-400 Hz");
        }
    }
}

// SNARE and TRIANGLE as tuned (Task 9, round 7), against the sale video's solo runs. The SNARE's tone (out2, its ring
// from 5 ms on) within 1% of the recording's 224.8 Hz (seven clean hits, the first 100 ms); the TRIANGLE's partials
// (the first 30 ms) within 2% of the recording's 3386 and 6768 Hz (three hits, the first 20 ms). The decays are
// regression pins, within 10% of the tuned renders' (measured by this test at the tuning, MSVC): they catch a change,
// not a move away from the recording. The SNARE's tone (out2) to -20 dB, its noise part (out) to its body less 20 dB
// (body_measure's way), and the TRIANGLE to -20 dB. Beside each the test prints the recording's figure and the gap:
// the SNARE's tone 28.8 ms and body 148 ms (the spec's 29 and 148; Task 9's table), the TRIANGLE's 3.4 kHz partial down
// 20 dB at 17.5-18.3 ms (Task 9, 3 hits; 17.9, the middle, printed). The recordings' are band-passed (voicecheck), the
// pins' whole-band, so a few % of the gap is the measure's.
TEST(test_trio_tuned)
{
    constexpr double kSnareHz = 224.8, kTriLoHz = 3386, kTriHiHz = 6768;
    // The SNARE re-pinned at option B (C625 12n, R649 22K, the user's pick): its noise body over the strike moves,
    // its length barely (was 26.2 / 147.0 ms).
    constexpr double kSnareToneMs = 26.2, kSnareBodyMs = 146.8, kTriMs = 19.9;
    constexpr double kRecToneMs = 28.8, kRecBodyMs = 148, kRecTriMs = 17.9;   // the recording's
    const int on = samples(0.01);
    const TrioRun s = trioAlone(Snare, 0.5, on, kGateSamples), t = trioAlone(Triangle, 0.4, on, kGateSamples);
    if (s.y.empty() || t.y.empty()) return;
    const double hz = ringHz(s.out2, 100, on + samples(0.005), 10);
    const double toneMs = decayMs(s.out2, on, -20), bodyMs = decayMs(s.out1, on, -20, bodyLevel(s.out1, on));
    const double lo = peakHz(t.y, on, on + samples(0.03), 2000, 5000, 2);
    const double hi = peakHz(t.y, on, on + samples(0.03), 5000, 9000, 2);
    const double triMs = decayMs(t.y, on, -20);
    std::printf("     snare: tone %.1f Hz, the recording %.1f Hz (%+.2f%%); tone -20 dB at %.1f ms (pinned %.1f; the recording's "
                "%.1f, %+.0f%%), noise body -20 dB at %.1f ms (pinned %.1f; the recording's %.0f, %+.0f%%)\n", hz, kSnareHz,
                (hz / kSnareHz - 1) * 100, toneMs, kSnareToneMs, kRecToneMs, (toneMs / kRecToneMs - 1) * 100, bodyMs, kSnareBodyMs,
                kRecBodyMs, (bodyMs / kRecBodyMs - 1) * 100);
    std::printf("     triangle: partials %.0f and %.0f Hz, the recording %.0f and %.0f (%+.2f%%, %+.2f%%); -20 dB at %.1f ms "
                "(pinned %.1f; the recording's %.1f, %+.0f%%)\n", lo, hi, kTriLoHz, kTriHiHz, (lo / kTriLoHz - 1) * 100,
                (hi / kTriHiHz - 1) * 100, triMs, kTriMs, kRecTriMs, (triMs / kRecTriMs - 1) * 100);
    CHECK(std::isfinite(hz) && std::fabs(hz / kSnareHz - 1) < 0.01, "snare: the tone within 1% of the recording's");
    CHECK(std::fabs(lo / kTriLoHz - 1) < 0.02 && std::fabs(hi / kTriHiHz - 1) < 0.02,
          "triangle: both partials within 2% of the recording's");
    CHECK(std::fabs(toneMs / kSnareToneMs - 1) <= 0.1, "snare: regression pin: the tone's decay within 10% of the tuned render's");
    CHECK(std::fabs(bodyMs / kSnareBodyMs - 1) <= 0.1, "snare: regression pin: the noise body's decay within 10% of the tuned render's");
    CHECK(std::fabs(triMs / kTriMs - 1) <= 0.1, "triangle: regression pin: the decay within 10% of the tuned render's");
    CHECK(s.caps == 0 && t.caps == 0, "no cap hits");
}

// ---- The whole machine (Task 10) ----

namespace {
// A grid: row v is voice v's.
using Rows = std::array<const char*, kVoices>;
constexpr const char* kEmpty = "................";
constexpr const char* kFull = "xxxxxxxxxxxxxxxx";

// Every row empty but voice v's.
Rows only(Voice v, const char* row)
{
    Rows r;
    r.fill(kEmpty);
    r[v] = row;
    return r;
}

// A busy bar, the sale pattern's density but not its notes: every row, most steps. Each of the original's six rows
// (piece 2) copied into both voices of its pair.
constexpr Rows kBusy = { "x..x..x.x..x..x.", "x..x..x.x..x..x.", "..x...x...x..x.x", "..x...x...x..x.x",
                         "x.x.x.x.x.x.x.x.", "x.x.x.x.x.x.x.x.", ".x..x..x.x..x..x", ".x..x..x.x..x..x",
                         "x...x.xx..x.x..x", "x...x.xx..x.x..x", "..x.x.x..x.x.x.x", "..x.x.x..x.x.x.x" };

// Every cell of rows set ('x') pressed at 10 ms, START at startS.
std::vector<PanelEvent> patternEvents(const Rows& rows, double sr, double startS)
{
    std::vector<PanelEvent> ev;
    const int press = (int)std::lround(0.01 * sr);
    for (int r = 0; r < kVoices; ++r)
        for (int k = 0; k < 16; ++k)
            if (rows[r][k] == 'x') {
                ev.push_back({ press, PanelEvent::Step, r, k, true });
                ev.push_back({ press, PanelEvent::Step, r, k, false });
            }
    ev.push_back({ (int)std::lround(startS * sr), PanelEvent::Start });
    std::stable_sort(ev.begin(), ev.end(), [](const PanelEvent& a, const PanelEvent& b) { return a.offset < b.offset; });
    return ev;
}

// All twelve voices on, every level at 1.
Controls allSelected(float speed)
{
    Controls c;
    c.speed = speed;
    for (int v = 0; v < kVoices; ++v) { c.level[v] = 1; c.on[v] = true; }
    return c;
}

using cd = std::complex<double>;
void fft(std::vector<cd>& a)                     // in place, radix 2; a.size() a power of 2
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const cd w = std::polar(1.0, -2 * kPi / (double)len);
        for (size_t i = 0; i < n; i += len) {
            cd wk = 1;
            for (size_t k = 0; k < len / 2; ++k, wk *= w) {
                const cd u = a[i + k], v = a[i + k + len / 2] * wk;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
        }
    }
}

// y's energy (V^2 s, so comparable across rates) in the 1/3-octave bands centred on 1 kHz x 2^(k/3), k = -16 (25 Hz)
// to 12 (16 kHz, its top edge 17.96 kHz). Each FFT bin counts for the share of its width inside the band, so the
// bands don't step with the bin spacing (which differs from rate to rate).
std::vector<double> thirdOctaves(const std::vector<double>& y, double sr)
{
    size_t n = 1;
    while (n < y.size()) n <<= 1;
    std::vector<cd> a(n);
    std::copy(y.begin(), y.end(), a.begin());
    fft(a);
    const double df = sr / (double)n;
    std::vector<double> e;
    for (int k = -16; k <= 12; ++k) {
        const double fc = 1000 * std::pow(2.0, k / 3.0), lo = fc * std::pow(2.0, -1 / 6.0), hi = fc * std::pow(2.0, 1 / 6.0);
        double s = 0;
        for (size_t b = (size_t)std::floor(lo / df); b * df < hi + df && b < n / 2; ++b) {
            const double w = std::clamp((std::min(hi, (b + 0.5) * df) - std::max(lo, (b - 0.5) * df)) / df, 0.0, 1.0);
            s += w * std::norm(a[b]);
        }
        e.push_back(2 * s / ((double)n * sr));
    }
    return e;
}

// y with everything above hz removed (its FFT's bins zeroed, then back): what every host rate from 44.1 kHz can carry.
std::vector<double> lowPassed(const std::vector<double>& y, double sr, double hz)
{
    size_t n = 1;
    while (n < 2 * y.size()) n <<= 1;              // room for the brick wall's ringing
    std::vector<cd> a(n);
    std::copy(y.begin(), y.end(), a.begin());
    fft(a);
    for (size_t b = 1; b < n; ++b) if (std::min(b, n - b) * sr / (double)n > hz) a[b] = 0;
    for (cd& x : a) x = std::conj(x);
    fft(a);                                        // the inverse: conj(fft(conj(X))) / n
    std::vector<double> out(y.size());
    for (size_t i = 0; i < out.size(); ++i) out[i] = a[i].real() / (double)n;
    return out;
}

// y's 5 ms trailing RMS: the last time (ms) it stands within 20 dB of its maximum.
double smoothedDecayMs(const std::vector<double>& y, double sr)
{
    const size_t w = (size_t)std::lround(0.005 * sr);
    std::vector<double> e(y.size());
    double acc = 0, top = 0;
    for (size_t i = 0; i < y.size(); ++i) {
        acc += y[i] * y[i];
        if (i >= w) acc -= y[i - w] * y[i - w];
        top = std::max(top, e[i] = std::sqrt(std::max(acc, 0.0) / (double)w));
    }
    size_t last = 0;
    for (size_t i = 0; i < e.size(); ++i) if (e[i] > 0.1 * top) last = i;
    return last * 1e3 / sr;
}
}

// Each voice through Machine at 44.1, 48, 96 and 192 kHz (its select pressed, its row's step 1; less the same run with
// no select pressed), from 5 ms before its strike's audio for 1 s: the smoothed -20 dB decay (5 ms RMS, the signal
// low-passed at 18 kHz: above that the rates differ by design) within 2% of the 96 kHz render's, and the 1/3-octave
// bands up to 18 kHz within 0.5 dB of it (bands within 60 dB of its loudest). The simulation runs at 96 kHz whatever
// the host's rate, so this is the resampler's work and the strike landing on the same simulation sample.
TEST(test_voices_same_every_rate)
{
    constexpr double kRates[] = { 96000, 44100, 48000, 192000 };   // the reference first
    std::vector<MachineRun> base;
    for (double sr : kRates) base.push_back(runMachine(0, {}, 1.2, sr));
    for (int v = 0; v < kVoices; ++v) {
        const std::string name = kNetlist[v];
        double refMs = 0, worstMs = 0, worstDb = 0, worstHz = 0;
        std::vector<double> refBands;
        for (size_t k = 0; k < std::size(kRates); ++k) {
            const double sr = kRates[k];
            const MachineRun r = runMachine(v, { (Voice)v }, 1.2, sr);
            const long long at = firstFired(r, (Voice)v), from = at + r.latency - std::llround(0.005 * sr);
            const size_t n = (size_t)sr;
            CHECK(at > 0 && from > 0 && (size_t)from + n <= r.out.size(), name + " fires, with 1 s after it");
            if (at <= 0 || from <= 0 || (size_t)from + n > r.out.size()) break;
            std::vector<double> y(n);
            for (size_t i = 0; i < n; ++i) y[i] = (double)r.out[(size_t)from + i] - base[k].out[(size_t)from + i];
            const double ms = smoothedDecayMs(lowPassed(y, sr, 18000), sr) - 5;
            const std::vector<double> bands = thirdOctaves(y, sr);
            CHECK(r.caps == 0, name + ": no cap hits at " + std::to_string((int)sr));
            if (k == 0) { refMs = ms; refBands = bands; continue; }
            const double top = *std::max_element(refBands.begin(), refBands.end());
            double dB = 0;
            for (size_t b = 0; b < bands.size(); ++b) {
                const double d = std::fabs(10 * std::log10(bands[b] / refBands[b]));
                if (refBands[b] <= top * 1e-6 || d <= dB) continue;   // (a NaN gets through, and fails the CHECK)
                dB = d;
                if (d > worstDb) worstHz = 1000 * std::pow(2.0, ((int)b - 16) / 3.0);
            }
            const double dMs = ms / refMs - 1;
            if (std::fabs(dMs) > std::fabs(worstMs)) worstMs = dMs;
            worstDb = std::max(worstDb, dB);
            CHECK(std::isfinite(ms) && std::fabs(dMs) <= 0.02,
                  name + " at " + std::to_string((int)sr) + " Hz: the -20 dB decay within 2% of 96 kHz's");
            CHECK(std::isfinite(dB) && dB <= 0.5, name + " at " + std::to_string((int)sr) + " Hz: the 1/3 octaves within 0.5 dB");
        }
        std::printf("     %-11s -20 dB at %.1f ms (96 kHz); other rates: worst %+.2f%%; 1/3 octaves worst %.3f dB (%.0f Hz band)\n",
                    name.c_str(), refMs, worstMs * 100, worstDb, worstHz);
    }
}

// Block-size invariance (piece 1's test) with all twelve voices selected and the busy bar on all twelve rows: blocks of
// 7, 64, 512 and 4096 give the triggers and output samples of blocks of 1.
TEST(test_machine_block_size_invariance_all_voices)
{
    const Controls c = allSelected(0.95f);
    const std::vector<PanelEvent> ev = patternEvents(kBusy, 48000, 0.1);
    const MachineRun ref = play(48000, 1, 1.5, c, ev);
    CHECK(ref.fired.size() >= 24, std::to_string(ref.fired.size()) + " triggers in 1.5 s");
    for (int block : { 7, 64, 512, 4096 }) {
        const MachineRun r = play(48000, block, 1.5, c, ev);
        CHECK(r.fired == ref.fired, "block " + std::to_string(block) + ": the same triggers");
        CHECK(r.out == ref.out, "block " + std::to_string(block) + ": the same output samples");
    }
    CHECK(ref.caps == 0, "no cap hits");
}

// No allocation in process() or setControls (piece 1's test) with all twelve voices selected and the busy bar sounding
// on all twelve rows: 1.6 s, voices waking and sleeping, SPEED moving (the roll's ganged half with it).
TEST(test_machine_no_alloc_all_voices)
{
    auto m = std::make_unique<Machine>();
    m->setControls(allSelected(0.95f));
    CHECK(m->prepare(48000), "prepare");
    const std::vector<PanelEvent> ev = patternEvents(kBusy, 48000, 0);
    std::vector<PanelEvent> local;
    local.reserve(ev.size());
    size_t e = 0;
    std::vector<float> out(256);
    const long long before = g_news;
    long long fired = 0;
    for (int i = 0; i < 300; ++i) {
        m->setControls(allSelected(i % 50 < 25 ? 0.95f : 0.9f));
        blockEvents(ev, e, i * 256, 256, local);
        m->process(out.data(), nullptr, (int)out.size(), local.data(), (int)local.size());
        int count = 0;
        m->lastTriggers(count);
        fired += count;
    }
    CHECK(g_news == before, "no allocation in setControls or process");
    CHECK(fired >= 24, std::to_string(fired) + " triggers");
}

// All twelve voices struck on one step (every select pressed, every row's step 1 set), every row level and the volume
// at 1: all twelve fire on the same host sample, no cap hits, the output finite (its peak printed).
TEST(test_all_voices_at_once)
{
    Controls c = allSelected(kSpeed);
    c.volume = 1;
    Rows rows;
    rows.fill("x...............");
    const MachineRun r = play(48000, 512, 1.5, c, patternEvents(rows, 48000, 0.1));
    std::vector<long long> first(kVoices, -1);
    for (const Strike& f : r.fired) if (first[f.voice] < 0) first[f.voice] = f.at;
    bool together = true;
    for (long long at : first) together = together && at > 0 && at == first[0];
    bool finite = true;
    float peak = 0;
    for (float x : r.out) { finite = finite && std::isfinite(x); peak = std::max(peak, std::fabs(x)); }
    std::printf("     all twelve at once: fired at %.2f ms, output peak %.3f (row levels and volume at 1), cap hits %lld\n",
                first[0] * 1e3 / 48000, peak, r.caps);
    CHECK(together, "all twelve fire on the same host sample");
    CHECK(finite && peak > 0.01, "the output finite, and it sounds");
    CHECK(r.caps == 0, "no cap hits");
}

// Four bars of the busy bar at the sale video's 164 ms grid, all twelve voices on: every set cell fires its voice in
// every bar, and no Newton cap hits or jump() fallback commits anywhere (Machine::capHits(), every circuit).
TEST(test_voices_solver_health)
{
    int cells = 0;
    for (const char* row : kBusy) cells += (int)std::count(row, row + 16, 'x');
    // START at 0.3 s; step 1 fires about 55 ms later, so 64 steps end before 10.8 s and the 65th is after it.
    const MachineRun r = play(48000, 512, 10.8, allSelected(kSpeed), patternEvents(kBusy, 48000, 0.3));
    std::printf("     solver health: %zu triggers in four bars (%d cells x 4), cap hits %lld\n", r.fired.size(), cells, r.caps);
    CHECK((int)r.fired.size() == cells * 4, "every set cell fires its voice, four times");
    CHECK(r.caps == 0, "no cap hits");
}

// The ROLLING DRUM alone on the busy bar's row, SPEED 0.90 and 0.91, 6 s: re-struck mid-roll, its astable flips as
// the hold ends with Tr626 half on, where the flip is a fold's ghost (the residual flat, so jump()'s pseudo-time stood
// still at a ratio of 1 and its 400 steps ran out: one cap hit at each speed before jump() halved ptG every step).
TEST(test_roll_flip_at_hold_end)
{
    const Rows rows = only(RollingDrum, kBusy[RollingDrum]);
    for (float s : { 0.90f, 0.91f }) {
        Controls c;
        c.speed = s;
        c.level[RollingDrum] = 1;
        c.on[RollingDrum] = true;
        const MachineRun r = play(48000, 512, 6.0, c, patternEvents(rows, 48000, 0.3));
        std::printf("     roll alone, SPEED %.2f: %zu triggers, cap hits %lld\n", s, r.fired.size(), r.caps);
        CHECK(!r.fired.empty(), "it fires");
        CHECK(r.caps == 0, "no cap hits");
    }
}

// The busy bar for 4 s, all twelve voices selected, across SPEED: no cap hits in any circuit (Machine::capHits():
// clock, trigger amplifiers, noise generator, voices, output stage). 0.3-0.85 caught the clock's failed flips (about
// one a period until jump() stopped only on a plain solve); 0.91 the roll's (before jump()'s schedule fix).
TEST(test_voices_solver_speed_sweep)
{
    long long worst = 0;
    for (float s : { 0.3f, 0.5f, 0.7f, 0.85f, 0.88f, 0.91f, 0.95f, 1.0f }) {
        const MachineRun r = play(48000, 512, 4.0, allSelected(s), patternEvents(kBusy, 48000, 0.3));
        if (r.caps > 0) std::printf("     SPEED %.2f: cap hits %lld\n", s, r.caps);
        worst = std::max(worst, r.caps);
    }
    std::printf("     solver sweep SPEED 0.3-1.0: most cap hits in one run %lld (every circuit)\n", worst);
    CHECK(worst == 0, "no cap hits at any speed");
}

// The noise generator steps only while a noise voice is awake: with the CHARLESTON selected, its row's step 1 set and
// START at 0.5 s, the noise line holds still before the strike (every noise voice asleep), moves after it, and holds
// again once the hi-hat has decayed and slept, before the next bar's strike (16 steps later, about 3.1 s).
TEST(test_machine_noise_sleeps_with_its_voices)
{
    Controls c;
    c.speed = kSpeed;
    c.on[Charleston] = true;
    auto m = std::make_unique<Machine>();
    m->setControls(c);
    CHECK(m->prepare(48000), "prepare");
    const PanelEvent press[] = { { 0, PanelEvent::Step, Charleston, 0, true },
                                 { 0, PanelEvent::Step, Charleston, 0, false } };
    const PanelEvent start { 0, PanelEvent::Start };
    // 10 ms blocks: the cell set in block 1, START in block 50. Each block: did the noise line move in it?
    std::vector<float> out(480);
    std::vector<bool> moved;
    long long strike = -1;
    for (int b = 0; b < 300; ++b) {
        const double before = m->noiseVolts();
        m->process(out.data(), nullptr, 480, b == 1 ? press : b == 50 ? &start : nullptr, b == 1 ? 2 : b == 50);
        int count = 0;
        const Fired* f = m->lastTriggers(count);
        if (strike < 0 && count > 0 && f[0].voice == Charleston) strike = b;
        moved.push_back(m->noiseVolts() != before);
    }
    CHECK(strike >= 50 && strike < 70, "struck within a step of START: block " + std::to_string(strike));
    if (strike < 50 || strike >= 70) return;
    auto any = [&](int a, int z) { return std::find(moved.begin() + a, moved.begin() + z, true) != moved.begin() + z; };
    int lastMove = -1;
    for (int b = (int)strike; b < 300; ++b) if (moved[(size_t)b]) lastMove = b;
    std::printf("     noise: struck in block %lld (10 ms each); the line moves until block %d, then holds\n", strike, lastMove);
    CHECK(!any(30, (int)strike), "the noise line holds while every noise voice sleeps (0.3 s to the strike)");
    CHECK(any((int)strike, (int)strike + 5), "it moves once the hi-hat is struck");
    CHECK(lastMove > 0 && lastMove < 250 && !any(lastMove + 1, 300), "it holds again once the hi-hat sleeps");
}

namespace {
// netlist b appended to a, b's parts and nodes renamed (suffix _2) but for ground, vcc and the input node tin, and
// b's VCC, VTRIG and RTRIG dropped: both voices on one trigger line behind one RTRIG. Comments dropped.
std::string joinPair(std::string_view a, std::string_view b)
{
    std::string out(a);
    out += '\n';
    std::istringstream in { std::string(b) };
    for (std::string line; std::getline(in, line);) {
        std::istringstream s(line.substr(0, line.find(';')));
        std::vector<std::string> t;
        for (std::string w; s >> w;) t.push_back(w);
        if (t.empty() || t[0][0] == '*' || t[0] == "VCC" || t[0] == "VTRIG" || t[0] == "RTRIG") continue;
        const size_t nodes = std::toupper((unsigned char)t[0][0]) == 'Q' ? 3 : 2;
        t[0] += "_2";
        for (size_t i = 1; i <= nodes && i < t.size(); ++i)
            if (t[i] != "0" && t[i] != "vcc" && t[i] != "tin") t[i] += "_2";
        for (std::string& w : t) if (w.rfind("warp=", 0) == 0) w += "_2";
        for (const std::string& w : t) out += w + ' ';
        out += '\n';
    }
    return out;
}

// c driven as voicesim drives a voice (selected; line low, high for kGateMs from 10 ms, then low; RTRIG as VoiceBlock
// sets it) for secs: each named output node's deviation from its rest.
std::vector<std::vector<double>> drivePair(Circuit& c, std::initializer_list<const char*> outs, double secs)
{
    const int rt = c.resistor("RTRIG"), vt = c.source("VTRIG"), on = samples(0.01), off = on + kGateSamples;
    c.setResistance(rt, kLowOhms, Change::Step);
    c.setSource(vt, 0.05, Change::Step);
    c.reset();
    std::vector<std::vector<double>> y;
    std::vector<int> nodes;
    std::vector<double> rest;
    for (const char* o : outs) { nodes.push_back(c.node(o)); rest.push_back(c.v(nodes.back())); y.emplace_back(); }
    for (int i = 0; i < samples(secs); ++i) {
        if (i == on || i == off) {
            c.setResistance(rt, i == on ? 1e3 : kLowOhms, Change::Step);
            c.setSource(vt, i == on ? 12 : 0.05, Change::Step);
        }
        c.step();
        for (size_t k = 0; k < nodes.size(); ++k) y[k].push_back(c.v(nodes[k]) - rest[k]);
    }
    return y;
}
}

// Report (the spec asks for it printed; bounded only for sanity, so it can fail): a pair's mutual loading, left out of the model (each voice
// sees its line alone). Pair 1, BASS DRUM and BLOCK 1, as one netlist on one trigger line (one VTRIG and RTRIG, both
// input networks on tin) against each alone, driven the same: the peak of joined - alone, in dB re the voice's peak.
TEST(test_pair_mutual_loading_report)
{
    Circuit a, b, j;
    std::string err;
    const std::string joined = joinPair(circuitText("bassdrum"), circuitText("block1"));
    CHECK(a.load(circuitText("bassdrum"), kSimRate, {}, &err), err);
    CHECK(b.load(circuitText("block1"), kSimRate, {}, &err), err);
    CHECK(j.load(joined, kSimRate, {}, &err), "joined: " + err);
    if (!err.empty()) return;
    const auto ya = drivePair(a, { "out" }, 0.5), yb = drivePair(b, { "out" }, 0.5), yj = drivePair(j, { "out", "out_2" }, 0.5);
    for (int k = 0; k < 2; ++k) {
        const std::vector<double>& alone = k ? yb[0] : ya[0];
        double peak = 0, diff = 0;
        for (size_t i = 0; i < alone.size(); ++i) {
            peak = std::max(peak, std::fabs(alone[i]));
            diff = std::max(diff, std::fabs(yj[(size_t)k][i] - alone[i]));
        }
        const double dB = db(diff / peak);
        std::printf("     pair 1 joined: %-8s peak %.3f V alone; joined - alone peaks at %.4f V (%.1f dB re its peak)\n",
                    k ? "block1" : "bassdrum", peak, diff, dB);
        CHECK(peak > 1e-3 && std::isfinite(dB) && dB < 0, std::string(k ? "block1" : "bassdrum") + ": strikes, the difference finite");
    }
    CHECK(a.capHits() == 0 && b.capHits() == 0 && j.capHits() == 0, "no cap hits");
}

// The machine at 48 kHz in blocks of `block`: 1 s run untimed (events placed), then each block of the next timedS
// seconds timed, in ms.
std::vector<double> blockTimes(const Controls& c, const std::vector<PanelEvent>& ev, int block, double timedS)
{
    auto m = std::make_unique<Machine>();
    m->setControls(c);
    CHECK(m->prepare(48000), "prepare");
    std::vector<float> out((size_t)block);
    std::vector<PanelEvent> local;
    size_t e = 0;
    const int warm = 48000 / block, n = (int)(timedS * 48000 / block);
    for (int i = 0; i < warm; ++i) {
        blockEvents(ev, e, i * block, block, local);
        m->process(out.data(), nullptr, block, local.data(), (int)local.size());
    }
    std::vector<double> ms((size_t)n);
    for (int i = 0; i < n; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        m->process(out.data(), nullptr, block, nullptr, 0);
        ms[(size_t)i] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    return ms;
}

// The CPU piece's figures (spec 2026-12-09-cpu): busy and idle as times real time (render time / audio time), each the
// best of three runs; the slowest block in ms, each block's minimum over three deterministic runs (an OS interrupt
// can't make a block slow in all three), then the maximum over blocks. Busy: every select pressed, every cell set, the
// 164 ms grid, so all twelve are struck every step (3 s timed after 1 s; clock flips and trigger edges fall inside).
// Idle: nothing selected or set, stopped (the clock and trigger lines still run).
struct CpuFigures { double busy, idle, worst512Ms, worst64Ms; };
CpuFigures measureCpu()
{
    Rows full;
    full.fill(kFull);
    const Controls busyC = allSelected(kSpeed);
    const std::vector<PanelEvent> busyEv = patternEvents(full, 48000, 0.05);
    // ratio: best total of three runs / audio time; worst: max over blocks of each block's min over the runs.
    auto runs = [](const Controls& c, const std::vector<PanelEvent>& ev, int block, double secs, double& ratio, double& worst) {
        std::vector<double> best;
        ratio = 1e300;
        for (int r = 0; r < 3; ++r) {
            const std::vector<double> ms = blockTimes(c, ev, block, secs);
            double total = 0;
            for (double t : ms) total += t;
            ratio = std::min(ratio, total / (ms.size() * block / 48.0));
            if (best.empty()) best = ms;
            else for (size_t i = 0; i < ms.size(); ++i) best[i] = std::min(best[i], ms[i]);
        }
        worst = *std::max_element(best.begin(), best.end());
    };
    CpuFigures f {};
    double unused;
    runs(busyC, busyEv, 512, 3.0, f.busy, f.worst512Ms);
    runs(Controls {}, {}, 512, 3.0, f.idle, unused);
    runs(busyC, busyEv, 64, 1.0, unused, f.worst64Ms);
    return f;
}

TEST(test_voices_cpu_report)
{
    const CpuFigures f = measureCpu();
    std::printf("     CPU at 48 kHz: busy %.3f x real time, idle %.3f; slowest block 512: %.2f ms of 10.67, 64: %.3f ms of 1.33\n",
                f.busy, f.idle, f.worst512Ms, f.worst64Ms);
    CHECK(std::isfinite(f.busy) && f.busy > 0 && std::isfinite(f.idle) && f.idle > 0, "the timings are positive");
    CHECK(f.worst512Ms > 0 && f.worst64Ms > 0, "the slowest blocks are positive");
#ifdef NDEBUG
    // The CPU piece's goals that were met (spec 2026-12-09-cpu). Busy <= 0.5 was missed (0.61 on Windows after Task 6):
    // the user's call, the reduced-netlist design, so it has no check here.
    std::printf("     (busy <= 0.5 not checked: missed in the CPU piece, left to the reduced-netlist design)\n");
    CHECK(f.worst512Ms < 10.67, "the slowest 512-sample block fits its 10.67 ms");
    CHECK(f.idle <= 0.1, "idle within a tenth of a core");
#endif
}

// Reference mode (spec 2026-12-09-cpu): every one of the machine's 16 circuits runs with the speed-ups off, set before
// prepare() and kept through prepare() and prepareVoice() (else the null tests would compare optimised with optimised).
TEST(test_reference_survives_prepare)
{
    auto a = std::make_unique<Machine>(), b = std::make_unique<Machine>();
    a->setReference(true);
    CHECK(a->prepare(48000) && b->prepare(48000), "prepare");
    CHECK(a->prepareVoice(Snare, {}), "prepareVoice");
    int n = 0, off = 0, on = 0;
    a->forEachCircuit([&](Circuit& c) { ++n; off += !c.generated() && !c.shortcuts(); });
    b->forEachCircuit([&](Circuit& c) { on += c.shortcuts(); });
    CHECK(n == 16, "16 circuits, got " + std::to_string(n));
    CHECK(off == 16, "reference: every circuit generic and without shortcuts, got " + std::to_string(off));
    CHECK(on == 16 && a->reference() && !b->reference(), "default: every circuit with shortcuts");
}

// The machine at 48 kHz in 512-sample blocks, optimised or in reference mode.
std::vector<float> renderMachine(const Controls& c, const std::vector<PanelEvent>& ev, double secs, bool reference)
{
    auto m = std::make_unique<Machine>();
    m->setReference(reference);
    m->setControls(c);
    CHECK(m->prepare(48000), "prepare");
    const int n = (int)std::lround(secs * 48000);
    std::vector<float> out((size_t)n);
    std::vector<PanelEvent> local;
    size_t e = 0;
    for (int pos = 0; pos < n; pos += 512) {
        const int len = std::min(512, n - pos);
        blockEvents(ev, e, pos, len, local);
        m->process(out.data() + pos, nullptr, len, local.data(), (int)local.size());
    }
    return out;
}

// The speed-ups hold the sound: the busy pattern without the ROLLING DRUM and TRIANGLE (free-running oscillators, judged
// by test_cpu_roll / test_cpu_triangle and by ear) and the golden pattern, each within -60 dB of the reference render.
TEST(test_cpu_null)
{
    Rows full;
    full.fill(kFull);
    Controls busy = allSelected(kSpeed);
    busy.on[RollingDrum] = false;
    busy.on[Triangle] = false;
    const std::vector<PanelEvent> busyEv = patternEvents(full, 48000, 0.05);
    const double dBusy = nullDb(renderMachine(busy, busyEv, 4.0, false), renderMachine(busy, busyEv, 4.0, true));
    // test_machine_golden's pattern: BASS DRUM steps 1, 5, 9, 13, SNARE steps 3, 11, START at 0.3 s, both on.
    Rows goldRows = only(BassDrum, "x...x...x...x...");
    goldRows[Snare] = "..x.......x.....";
    Controls gold;
    gold.speed = 0.95f;
    gold.on[BassDrum] = gold.on[Snare] = true;
    for (float& l : gold.level) l = 1;
    const std::vector<PanelEvent> goldEv = patternEvents(goldRows, 48000, 0.3);
    const double dGold = nullDb(renderMachine(gold, goldEv, 4.0, false), renderMachine(gold, goldEv, 4.0, true));
    std::printf("     null re the reference: busy without the roll and triangle %.1f dB, golden pattern %.1f dB\n", dBusy, dGold);
    CHECK(dBusy <= -60 && dGold <= -60, "within -60 dB of the reference");
}

// The ROLLING DRUM alone (its row every step, 164 ms grid, 4 s), optimised vs reference: its free-running timer moves with
// last bits, so it's held to its structure: hits (upward crossings of half the peak by the 1 ms moving maximum of
// |x|, 5 ms hold-off) within 1, mean hit period within 1%, peak within 0.5 dB.
TEST(test_cpu_roll)
{
    const auto stats = [](const std::vector<float>& x) { return rollStats(x); };
    const Rows rowF = only(RollingDrum, kFull);
    Controls c;
    c.speed = kSpeed;
    for (float& l : c.level) l = 1;
    c.on[RollingDrum] = true;
    const std::vector<PanelEvent> ev = patternEvents(rowF, 48000, 0.05);
    const RollStats o = stats(renderMachine(c, ev, 4.0, false)), r = stats(renderMachine(c, ev, 4.0, true));
    std::printf("     roll: hits %d vs %d, mean period %.3f vs %.3f ms, peak %.4f vs %.4f\n", o.hits, r.hits, o.period,
                r.period, o.peak, r.peak);
    CHECK(r.hits > 10, "the roll hits");
    CHECK(std::abs(o.hits - r.hits) <= 1, "hits within 1");
    CHECK(std::fabs(o.period / r.period - 1) <= 0.01, "mean hit period within 1%");
    CHECK(std::fabs(20 * std::log10(o.peak / r.peak)) <= 0.5, "peak within 0.5 dB");
}

// Each voice alone (its row every step, 164 ms grid, 2 s), optimised vs reference, within -60 dB of its own peak: the
// mix null (test_cpu_null) measures against the loudest voice, so a quiet voice's drift would hide there. The
// free-running ROLLING DRUM and TRIANGLE are judged by test_cpu_roll and test_cpu_triangle instead.
TEST(test_cpu_null_each_voice)
{
    double worst = -1000;
    int worstV = -1;
    for (int v = 0; v < kVoices; ++v) {
        if (v == RollingDrum || v == Triangle) continue;
        const Rows rows = only((Voice)v, kFull);
        Controls c;
        c.speed = kSpeed;
        for (float& l : c.level) l = 1;
        c.on[v] = true;
        const std::vector<PanelEvent> ev = patternEvents(rows, 48000, 0.05);
        const double d = nullDb(renderMachine(c, ev, 2.0, false), renderMachine(c, ev, 2.0, true));
        if (d > worst) { worst = d; worstV = v; }
        CHECK(d <= -60, std::string(kNetlist[v]) + " alone within -60 dB of the reference: " + std::to_string(d));
    }
    std::printf("     each voice alone re the reference: worst %.1f dB (%s)\n", worst, worstV >= 0 ? kNetlist[worstV] : "-");
}

// TRIANGLE alone (its row every step, 164 ms grid, 4 s), optimised vs reference: its tone oscillator runs free (the
// envelope gates it), so like the roll it's held to its structure: peak and RMS each within 0.5 dB.
TEST(test_cpu_triangle)
{
    const Rows rowC = only(Triangle, kFull);
    Controls c;
    c.speed = kSpeed;
    for (float& l : c.level) l = 1;
    c.on[Triangle] = true;
    const std::vector<PanelEvent> ev = patternEvents(rowC, 48000, 0.05);
    auto stats = [](const std::vector<float>& x, double& peak, double& rms) {
        peak = rms = 0;
        for (float v : x) { peak = std::max(peak, (double)std::fabs(v)); rms += (double)v * v; }
        rms = std::sqrt(rms / x.size());
    };
    double po, ro, pr, rr;
    stats(renderMachine(c, ev, 4.0, false), po, ro);
    stats(renderMachine(c, ev, 4.0, true), pr, rr);
    std::printf("     triangle: peak %.4f vs %.4f, RMS %.5f vs %.5f\n", po, pr, ro, rr);
    CHECK(pr > 1e-3, "the triangle sounds");
    CHECK(std::fabs(20 * std::log10(po / pr)) <= 0.5 && std::fabs(20 * std::log10(ro / rr)) <= 0.5, "peak and RMS within 0.5 dB");
}

// The machine's current tolerances (CPU piece, Task 6): the voices, noise and output take kVoiceITol, the free-running
// ROLLING DRUM and TRIANGLE kFreeRunITol, the clock and trigger lines stay at the strict default (the clock sets every
// step's timing). A looser tolerance cuts a noise-fed metal's second Newton passes.
TEST(test_fast_tolerance)
{
    auto m = std::make_unique<Machine>();
    CHECK(m->prepare(48000), "prepare");
    int k = 0, ok = 0;
    m->forEachCircuit([&](Circuit& c) {
        const int v = k - 3;                     // clock, triggers, noise, the twelve voices, output
        const double want = k < 2 ? kStrictITol : v == RollingDrum || v == Triangle ? kFreeRunITol : kVoiceITol;
        ok += c.fastTolerance() == want;
        ++k;
    });
    CHECK(ok == 16, "every circuit's tolerance as set, got " + std::to_string(ok));
    long long it[2];
    for (int loose = 0; loose < 2; ++loose) {
        VoiceBlock b;
        b.circuit().setFastTolerance(loose ? kVoiceITol : kStrictITol);
        CHECK(b.prepare(circuitText("cymbal1")), "prepare");
        uint32_t r = 1;
        for (int i = 0; i < 48000; ++i) {
            r = r * 1664525u + 1013904223u;
            b.setTrigger(i < 960 ? 12.0 : 0.05, true, i == 0 || i == 960 ? Change::Step : Change::Smooth);
            b.setNoise(0.1 * ((r >> 8) / 16777216.0 - 0.5));
            b.step();
        }
        it[loose] = b.circuit().iterations();
    }
    std::printf("     CYMBAL 1 struck with noise, 0.5 s: %lld Newton passes strict, %lld at kVoiceITol\n", it[0], it[1]);
    CHECK(it[1] < 0.95 * it[0], "the looser tolerance cuts the passes");
}

// Every circuit of the machine runs its build-time generated elimination; a value override keeps it (same plan); a
// netlist whose structure differs from the generated plan falls back to the generic path and still strikes.
TEST(test_kernels_generated)
{
    auto m = std::make_unique<Machine>();
    CHECK(m->prepare(48000), "prepare");
    int gen = 0;
    m->forEachCircuit([&](Circuit& c) { gen += c.generated(); });
    CHECK(gen == 16, "every circuit generated, got " + std::to_string(gen));
    CHECK(m->prepareVoice(Snare, { { "R649", 10e3 } }), "prepareVoice");
    gen = 0;
    m->forEachCircuit([&](Circuit& c) { gen += c.generated(); });
    CHECK(gen == 16, "a value override keeps the snare generated");
    VoiceBlock b;
    std::string err;
    CHECK(b.prepare(std::string(circuitText("snare")) + "\nRXTRA out vcc 100meg\n", {}, &err), "prepare: " + err);
    CHECK(b.circuit().hasPlan() && !b.circuit().generated(), "a changed structure falls back to the generic path");
    double peak = 0;
    for (int i = 0; i < 9600; ++i) {
        b.setTrigger(i < 960 ? 12.0 : 0.05, true, i == 0 || i == 960 ? Change::Step : Change::Smooth);
        b.setNoise(0);
        b.step();
        peak = std::max(peak, std::fabs(b.out()));
    }
    CHECK(std::isfinite(peak) && peak > 0, "and still strikes");
}

// The generated elimination does the generic one's arithmetic: every node bit for bit, each netlist driven for 0.1 s
// (a trigger line step where it has one).
TEST(test_kernels_match_generic)
{
    std::vector<std::string> names(std::begin(kNetlist), std::end(kNetlist));
    for (const char* n : { "clock", "triggers", "noise", "output" }) names.push_back(n);
    for (const std::string& n : names) {
        Circuit a, g;
        g.setGenerated(false);
        CHECK(a.load(circuitText(n)) && g.load(circuitText(n)), n + ": load");
        for (Circuit* c : { &a, &g }) {
            if (const int r = c->resistor("RTRIG"); r >= 0) c->setResistance(r, 1e3, Change::Step);
            c->reset();
        }
        const int drive = a.source("VTRIG") >= 0 ? a.source("VTRIG") : a.source("VQ1");
        bool same = true;
        for (int i = 0; i < 9600 && same; ++i) {
            if (drive >= 0 && i == 100) for (Circuit* c : { &a, &g }) c->setSource(drive, n == "triggers" ? 3.4 : 12.0, Change::Step);
            a.step();
            g.step();
            for (int k = 1; k < a.nodeCount(); ++k) same = same && a.v(k) == g.v(k);
        }
        CHECK(same, n + ": generated and generic agree bit for bit");
    }
}

// MIDI in: the twelve voices on one octave, 36-47 (C3-B3 in FL Studio), each on the nearest General MIDI slot (the
// user's call at the try-out, 2026-12-10: the GM notes were "too far apart"); anything else is no voice.
TEST(test_midi_note_map)
{
    const std::pair<int, Voice> map[] = { { 36, BassDrum }, { 37, Clave }, { 38, Snare }, { 39, Block2 },
                                          { 40, RollingDrum }, { 41, Timbal1 }, { 42, Charleston }, { 43, Timbale2 },
                                          { 44, Triangle }, { 45, Block1 }, { 46, Cymbal2 }, { 47, Cymbal1 } };
    for (const auto& [note, v] : map) CHECK(voiceForNote(note) == v, "note " + std::to_string(note));
    for (int note : { 35, 48, 49, 51, 60, 75, 81, -1, 128 })
        CHECK(voiceForNote(note) == -1, "note " + std::to_string(note) + ": no voice");
}

namespace {
PanelEvent hit(int offset, int voice)
{
    PanelEvent e { offset, PanelEvent::Hit };
    e.voice = voice;
    return e;
}
std::vector<float> slice(const std::vector<float>& x, long long from, long long n)
{
    return { x.begin() + from, x.begin() + std::min((long long)x.size(), from + n) };
}
} // namespace

// A Hit is the voice's own trigger pulse: at 96 kHz (one simulation sample per host sample, so the edges align) it
// nulls against the same voice fired once by the sequencer at the same step length (SPEED on a table row and between
// rows, where the table interpolates the clock: step 2 of row r, so the pulse is a whole CK low, not one cut short by
// START). ROLLING DRUM and TRIANGLE run free, so they're held to their structure as test_cpu_roll / test_cpu_triangle
// judge them.
TEST(test_midi_hit_matches_sequencer)
{
    const double sr = 96000;
    const int secs = 1;
    double worst = -1000;
    for (const float speed : { 0.90625f, 0.9046f }) // a row of the speed table (162.53 ms), and between rows
        for (int v = 0; v < kVoices; ++v) {
            Controls c;
            c.speed = speed;
            for (float& l : c.level) l = 1;
            c.on[v] = true;
            const int press = (int)std::lround(0.01 * sr);
            const MachineRun a = play(sr, 512, 1.5, c, { { press, PanelEvent::Step, v, 1, true },
                                                         { press, PanelEvent::Step, v, 1, false },
                                                         { (int)std::lround(0.1 * sr), PanelEvent::Start } });
            CHECK(a.fired.size() == 1 && a.fired[0].voice == (Voice)v, std::string(kNetlist[v]) + ": fired once");
            if (a.fired.empty()) continue;
            const long long at = a.fired[0].at;
            const MachineRun b = play(sr, 512, 1.5, c, { hit((int)at, v) });
            CHECK(b.fired.empty(), "a Hit isn't reported as a sequencer trigger");
            const std::vector<float> ra = slice(a.out, at, secs * (long long)sr), rb = slice(b.out, at, secs * (long long)sr);
            if (v == RollingDrum) {
                const RollStats sa = rollStats(ra, sr), sb = rollStats(rb, sr);
                std::printf("     rolling drum: hits %d vs %d, peak %.4f vs %.4f\n", sb.hits, sa.hits, sb.peak, sa.peak);
                CHECK(sa.hits > 1 && sb.hits == sa.hits, "roll: hit count equal");
                CHECK(std::fabs(20 * std::log10(sb.peak / sa.peak)) <= 0.5, "roll: peak within 0.5 dB");
            } else if (v == Triangle) {
                double pa = 0, pb = 0, qa = 0, qb = 0;
                for (size_t i = 0; i < ra.size(); ++i) {
                    pa = std::max(pa, (double)std::fabs(ra[i])); qa += (double)ra[i] * ra[i];
                    pb = std::max(pb, (double)std::fabs(rb[i])); qb += (double)rb[i] * rb[i];
                }
                std::printf("     triangle: peak %.4f vs %.4f, RMS %.5f vs %.5f\n", pb, pa, std::sqrt(qb / ra.size()), std::sqrt(qa / ra.size()));
                CHECK(pa > 1e-3, "the triangle sounds");
                CHECK(std::fabs(20 * std::log10(pb / pa)) <= 0.5 && std::fabs(10 * std::log10(qb / qa)) <= 0.5, "triangle: peak and RMS within 0.5 dB");
            } else {
                const double d = nullDb(rb, ra);
                std::printf("     %-12s SPEED %.5f: hit vs sequencer %.1f dB\n", kNetlist[v], speed, d);
                worst = std::max(worst, d);
                CHECK(d <= -60, std::string(kNetlist[v]) + ": hit within -60 dB of the sequencer's: " + std::to_string(d));
            }
        }
    std::printf("     worst null %.1f dB\n", worst);
}

// Off means off (user's call, 2026-12-09: "Off mutes MIDI too"): a Hit on a voice that is off is ignored. The output is
// bit for bit the run without the Hit, and the voice, asleep at rest 0.21 s after prepare, stays asleep. On, the same Hit
// wakes it and it sounds.
TEST(test_off_mutes_hit)
{
    constexpr int kAt = 512 * 20, kN = 512 * 57;   // the Hit at 0.21 s; 0.61 s in all
    for (int v = 0; v < kVoices; ++v) {
        Controls off;
        for (float& l : off.level) l = 1;
        Controls on = off;
        on.on[v] = true;
        const std::string name = kNetlist[v];
        bool asleepBefore = false;
        const auto render = [&](const Controls& c, bool withHit, bool& awake) {
            auto m = std::make_unique<Machine>();
            m->setControls(c);
            CHECK(m->prepare(48000), "prepare");
            std::vector<float> out(kN);
            awake = false;
            const PanelEvent ev[] = { hit(0, v) };
            for (int pos = 0; pos < kN; pos += 512) {
                if (pos == kAt) asleepBefore = m->voiceAsleep((Voice)v);
                m->process(out.data() + pos, nullptr, 512, ev, withHit && pos == kAt ? 1 : 0);
                if (pos >= kAt) awake = awake || !m->voiceAsleep((Voice)v);
            }
            return out;
        };
        bool awakeOff = false, awakeNone = false, awakeOn = false;
        const std::vector<float> a = render(off, true, awakeOff), b = render(off, false, awakeNone);
        CHECK(asleepBefore, name + ": asleep at rest before the Hit");
        CHECK(a == b, name + ": off, the Hit is silent");
        CHECK(!awakeOff, name + ": off, the voice stays asleep");
        const std::vector<float> c = render(on, true, awakeOn);
        double diff = 0;
        for (size_t i = 0; i < c.size(); ++i) diff = std::max(diff, (double)std::fabs(c[i] - b[i]));
        CHECK(awakeOn && diff > 1e-3, name + ": on, the Hit wakes it and sounds (" + std::to_string(diff) + ")");
    }
}

// Switched off during a Hit's pulse, the pulse ends there: switched back on before it would have ended, the voice's
// line isn't forced high for the rest (a shortened strike).
TEST(test_off_ends_hit_pulse)
{
    Controls on;
    for (float& l : on.level) l = 1;
    on.on[BassDrum] = true;
    Controls off = on;
    off.on[BassDrum] = false;
    auto m = std::make_unique<Machine>();
    m->setControls(on);
    CHECK(m->prepare(48000), "prepare");
    std::vector<float> out(512);
    const PanelEvent ev[] = { hit(0, BassDrum) };
    m->process(out.data(), nullptr, 512, ev, 1);
    CHECK(m->hitPulsing(BassDrum), "the Hit's pulse runs past one block");
    m->setControls(off);
    m->process(out.data(), nullptr, 512, nullptr, 0);
    m->setControls(on);
    CHECK(!m->hitPulsing(BassDrum), "switched off and back on: no forced line remains");
}

// A MIDI flood: 1000 Hits in one block, alongside a running pattern, cost the sequencer nothing: every set cell still
// fires, at the same samples.
TEST(test_midi_flood_keeps_steps)
{
    const Controls c = allSelected(kSpeed);
    const std::vector<PanelEvent> pat = patternEvents(kBusy, 48000, 0.05);
    std::vector<PanelEvent> flood = pat;
    for (int i = 0; i < 1000; ++i) flood.push_back(hit(512 * 20 + i % 512, i % kVoices));
    std::stable_sort(flood.begin(), flood.end(), [](const PanelEvent& a, const PanelEvent& b) { return a.offset < b.offset; });
    const MachineRun a = play(48000, 512, 2.0, c, pat), b = play(48000, 512, 2.0, c, flood);
    CHECK(a.fired.size() > 20, "the pattern plays");
    CHECK(b.fired == a.fired, "every step fires as without the flood: " + std::to_string(b.fired.size()) + " vs "
                                  + std::to_string(a.fired.size()));
    CHECK(nullDb(b.out, a.out) > -20, "the flood sounds");
}

// ---- OWN outputs (app piece, Task 6): a voice through its own tap (sections, Task 2; before: its own copy of the output stage), out of Main ----

namespace {
// The machine at 48 kHz in 512-sample blocks: Main, and for each voice in ownMask (bit v) its own output, until host
// sample offAt (a block boundary; -1: never), from which every voice is back in Main (own entries nullptr).
struct OwnRun { std::vector<float> main; std::vector<std::vector<float>> own; long long caps = 0; };
OwnRun renderOwn(const Controls& c, const std::vector<PanelEvent>& ev, double secs, unsigned ownMask, int offAt = -1,
                 double sr = 48000)
{
    auto m = std::make_unique<Machine>();
    m->setControls(c);
    CHECK(m->prepare(sr), "prepare");
    const int n = (int)std::lround(secs * sr);
    OwnRun r { std::vector<float>((size_t)n), std::vector<std::vector<float>>(kVoices) };
    for (int v = 0; v < kVoices; ++v) if (ownMask >> v & 1) r.own[(size_t)v].assign((size_t)n, 0.0f);
    std::vector<PanelEvent> local;
    size_t e = 0;
    for (int pos = 0; pos < n; pos += 512) {
        const int len = std::min(512, n - pos);
        float* own[kVoices] {};
        for (int v = 0; v < kVoices; ++v)
            if (!r.own[(size_t)v].empty() && (offAt < 0 || pos < offAt)) own[v] = r.own[(size_t)v].data() + pos;
        blockEvents(ev, e, pos, len, local);
        m->process(r.main.data() + pos, own, len, local.data(), (int)local.size());
    }
    r.caps = m->capHits();
    return r;
}

// Every row level at 1, SPEED kSpeed, only the given voices' selects pressed.
Controls selecting(std::initializer_list<Voice> vs)
{
    Controls c;
    c.speed = kSpeed;
    for (float& l : c.level) l = 1;
    for (Voice v : vs) c.on[v] = true;
    return c;
}
} // namespace

// Nothing OWN (own given, every entry nullptr): Main bit for bit the render without own (test_machine_golden pins that).
TEST(test_own_none_is_main)
{
    const Controls c = allSelected(kSpeed);
    const std::vector<PanelEvent> ev = patternEvents(kBusy, 48000, 0.05);
    const OwnRun r = renderOwn(c, ev, 2.0, 0);
    CHECK(r.main == renderMachine(c, ev, 2.0, false), "Main bit-identical with every own entry nullptr");
}

// The busy bar, BASS DRUM OWN: Main nulls within -60 dB against Main with BASS DRUM's select released. SNARE the same,
// with no other noise voice selected (the noise steps only while a noise voice is awake).
TEST(test_own_leaves_main)
{
    const std::vector<PanelEvent> ev = patternEvents(kBusy, 48000, 0.05);
    Controls without = allSelected(kSpeed);
    without.on[BassDrum] = false;
    const double dBd = nullDb(renderOwn(allSelected(kSpeed), ev, 3.0, 1u << BassDrum).main, renderMachine(without, ev, 3.0, false));
    Controls sn = allSelected(kSpeed);
    for (Voice v : { Charleston, Cymbal1, Cymbal2, RollingDrum }) sn.on[v] = false;
    Controls snOff = sn;
    snOff.on[Snare] = false;
    const OwnRun s = renderOwn(sn, ev, 3.0, 1u << Snare);
    const double dSn = nullDb(s.main, renderMachine(snOff, ev, 3.0, false));
    double peak = 0;
    for (float x : s.own[Snare]) peak = std::max(peak, (double)std::fabs(x));
    std::printf("     Main with OWN vs Main with its select released: BASS DRUM %.1f dB, SNARE %.1f dB (its own output peaks at %.3f)\n",
                dBd, dSn, peak);
    CHECK(dBd <= -60, "BASS DRUM leaves Main: " + std::to_string(dBd));
    CHECK(dSn <= -60, "SNARE leaves Main: " + std::to_string(dSn));
    CHECK(peak > 0.01, "the SNARE sounds on its own output");
}

// BASS DRUM OWN for the first second, then nullptr: before the switch Main is without it (within -60 dB of Main with its
// select released); from the switch's block it is in Main again: Main within -60 dB of the render that never had it OWN
// (Main with it released is printed, to show the null tells them apart).
TEST(test_own_switch_back)
{
    const std::vector<PanelEvent> ev = patternEvents(kBusy, 48000, 0.05);
    const int sw = 512 * 94;                     // the first block boundary past 1 s
    const OwnRun r = renderOwn(allSelected(kSpeed), ev, 3.0, 1u << BassDrum, sw);
    const std::vector<float> all = renderMachine(allSelected(kSpeed), ev, 3.0, false);
    Controls without = allSelected(kSpeed);
    without.on[BassDrum] = false;
    const std::vector<float> off = renderMachine(without, ev, 3.0, false);
    const double before = nullDb(slice(r.main, 0, sw), slice(off, 0, sw));
    const double after = nullDb(slice(r.main, sw, 2 * 48000), slice(all, sw, 2 * 48000));
    const double afterOff = nullDb(slice(off, sw, 2 * 48000), slice(all, sw, 2 * 48000));
    std::printf("     switch back: before %.1f dB re BASS DRUM released; after %.1f dB re never OWN (released: %.1f dB)\n",
                before, after, afterOff);
    CHECK(before <= -60, "before the switch Main is without the BASS DRUM: " + std::to_string(before));
    CHECK(after <= -60 && afterOff > -40, "after it the BASS DRUM is back in Main: " + std::to_string(after));
}

// No allocation in process() or setControls with four voices OWN (BASS DRUM, BLOCK 2, HI-HAT, SNARE) and the busy bar
// on all twelve rows, every voice on, the four going OWN and back every 25 blocks (as test_machine_no_alloc_all_voices).
TEST(test_own_no_alloc)
{
    auto m = std::make_unique<Machine>();
    m->setControls(allSelected(0.95f));
    CHECK(m->prepare(48000), "prepare");
    const std::vector<PanelEvent> ev = patternEvents(kBusy, 48000, 0);
    std::vector<PanelEvent> local;
    local.reserve(ev.size());
    size_t e = 0;
    std::vector<float> out(256);
    std::vector<std::vector<float>> bufs(kVoices, std::vector<float>(256));
    const long long before = g_news;
    long long fired = 0;
    double peak = 0;
    for (int i = 0; i < 300; ++i) {
        m->setControls(allSelected(i % 50 < 25 ? 0.95f : 0.9f));
        float* own[kVoices] {};
        if (i % 50 < 25) for (Voice v : { BassDrum, Block2, Charleston, Snare }) own[v] = bufs[(size_t)v].data();
        blockEvents(ev, e, i * 256, 256, local);
        m->process(out.data(), own, (int)out.size(), local.data(), (int)local.size());
        int count = 0;
        m->lastTriggers(count);
        fired += count;
        if (own[BassDrum]) for (float x : bufs[BassDrum]) peak = std::max(peak, (double)std::fabs(x));
    }
    CHECK(g_news == before, "no allocation in setControls or process");
    CHECK(fired >= 24, std::to_string(fired) + " triggers");
    CHECK(peak > 0.01, "the BASS DRUM sounds on its own output");
}

// ---- Taps (sections, Task 2): an OWN voice through a linear model of the output stage ----

namespace {
// The four settings the taps are checked at: faders 1, faders 0.5, VOLUME 0.3, and another voice's fader at 0 (the
// voice after v).
const char* const kTapSetting[4] = { "faders 1 vol 1", "faders 0.5", "vol 0.3", "next fader 0" };
Controls tapControls(int setting, Voice v, Controls c)
{
    for (float& l : c.level) l = setting == 1 ? 0.5f : 1.0f;
    c.volume = setting == 2 ? 0.3f : 1.0f;
    if (setting == 3) c.level[(v + 1) % kVoices] = 0;
    return c;
}

// The closed form's response at hz for a coefficient a (a[v] or a2[v]).
cd tapResponse(const Output::TapModel& m, double a, double hz)
{
    const cd jw(0, 2 * kPi * hz);
    return a * m.k1 * m.k2 * (jw * m.tau1 / (1.0 + jw * m.tau1)) * (jw * m.tau2 / (1.0 + jw * m.tau2));
}

// The real stage's response at hz to a 10 mV sine on voice v's output (second: its second output), every other
// input at 0 V: 0.15 s to settle, then a lock-in over 0.1 s (whole cycles at 60 Hz and 1 kHz). m: the closed form.
cd probeResponse(const Controls& c, Voice v, bool second, double hz, Output::TapModel& m)
{
    Output o;
    for (int k = 0; k < kVoices; ++k) o.setLevel((Voice)k, c.level[k]);
    o.setVolume(c.volume);
    CHECK(o.prepare(), "the output stage prepares");
    CHECK(o.tapModel(m), "the tap model after prepare");
    const double amp = 0.01;
    const int settle = (int)(0.15 * kSimRate), len = (int)(0.1 * kSimRate);
    cd acc = 0;
    for (int i = 0; i < settle + len; ++i) {
        const double ph = 2 * kPi * hz * i / kSimRate;
        if (second) o.setVoice2(v, amp * std::sin(ph));
        else o.setVoice(v, amp * std::sin(ph));
        o.step();
        if (i >= settle) acc += o.out() * cd(std::sin(ph), std::cos(ph));
    }
    return acc * (2.0 / (len * amp));
}

double peakOf(const std::vector<float>& y)
{
    double p = 0;
    for (float x : y) p = std::max(p, (double)std::fabs(x));
    return p;
}
double rmsOf(const std::vector<float>& y)
{
    double s = 0;
    for (float x : y) s += (double)x * x;
    return std::sqrt(s / (double)std::max<size_t>(1, y.size()));
}
} // namespace

// The closed form against a probe of the real stage: each voice's input (and SNARE's and ROLLING DRUM's second
// inputs), at 60 Hz and 1 kHz, at the four settings: within 0.2 dB, and within 1e-3 as a complex number (so in phase,
// and C640's corner shows at 60 Hz: tau2 off by 2x moves it 7e-3).
TEST(test_tap_gain_matches_probe)
{
    double worstDb = 0, worstErr = 0;
    std::printf("     setting           voice       60 Hz: cf dB  probe dB   1 kHz: cf dB  probe dB   (tau1 ms, tau2 ms)\n");
    for (int s = 0; s < 4; ++s)
        for (int k = 0; k < kVoices + 2; ++k) {
            const bool second = k >= kVoices;
            const Voice v = second ? (k == kVoices ? Snare : RollingDrum) : (Voice)k;
            const Controls c = tapControls(s, v, Controls {});
            double row[4] {};
            Output::TapModel m {};
            for (int f = 0; f < 2; ++f) {
                const double hz = f ? 1000 : 60;
                const cd p = probeResponse(c, v, second, hz, m);
                const cd cf = tapResponse(m, second ? m.a2[v] : m.a[v], hz);
                const double dDb = 20 * std::log10(std::abs(p) / std::abs(cf)), err = std::abs(p - cf) / std::abs(cf);
                worstDb = std::max(worstDb, std::fabs(dDb));
                worstErr = std::max(worstErr, err);
                row[2 * f] = 20 * std::log10(std::abs(cf));
                row[2 * f + 1] = 20 * std::log10(std::abs(p));
                CHECK(std::fabs(dDb) <= 0.2 && err <= 1e-3,
                      std::string(kTapSetting[s]) + " " + kNetlist[v] + (second ? "2" : "") + " at " + std::to_string(hz)
                          + " Hz: " + std::to_string(dDb) + " dB, complex error " + std::to_string(err));
            }
            std::printf("     %-16s  %-11s %12.3f %9.3f %14.3f %9.3f   (%.3f, %.1f)\n", kTapSetting[s],
                        (std::string(kNetlist[v]) + (second ? "2" : "")).c_str(), row[0], row[1], row[2], row[3],
                        1e3 * m.tau1, 1e3 * m.tau2);
        }
    std::printf("     worst: %.2e dB, complex error %.2e\n", worstDb, worstErr);
}

// Each voice alone (only it on), the busy bar: its OWN output against Main without OWN, peak and RMS within 1 dB and
// the waveform nulling within -30 dB (what's left is Tr634's nonlinearity), at the four settings; no cap hits.
TEST(test_tap_level)
{
    const std::vector<PanelEvent> ev = patternEvents(kBusy, 48000, 0.05);
    double worst = 0, worstNull = -300;
    std::printf("     setting           voice        peak own/main dB  rms own/main dB  null dB\n");
    for (int s = 0; s < 4; ++s)
        for (int v = 0; v < kVoices; ++v) {
            const Controls c = tapControls(s, (Voice)v, selecting({ (Voice)v }));
            const OwnRun r = renderOwn(c, ev, 1.2, 1u << v);
            const std::vector<float>& own = r.own[(size_t)v];
            const std::vector<float> main = renderMachine(c, ev, 1.2, false);
            const double dp = 20 * std::log10(peakOf(own) / peakOf(main)), dr = 20 * std::log10(rmsOf(own) / rmsOf(main));
            const double nd = nullDb(own, main);
            worst = std::max({ worst, std::fabs(dp), std::fabs(dr) });
            worstNull = std::max(worstNull, nd);
            std::printf("     %-16s  %-11s %16.3f %16.3f %8.1f\n", kTapSetting[s], kNetlist[v], dp, dr, nd);
            CHECK(r.caps == 0, std::string(kNetlist[v]) + ": no cap hits");
            CHECK(nd <= -30, std::string(kTapSetting[s]) + " " + kNetlist[v] + ": the tap nulls against Main: "
                                 + std::to_string(nd) + " dB");
            CHECK(peakOf(main) > 1e-3, std::string(kNetlist[v]) + " sounds through Main");
            CHECK(std::fabs(dp) <= 1 && std::fabs(dr) <= 1, std::string(kTapSetting[s]) + " " + kNetlist[v] + ": peak "
                                                              + std::to_string(dp) + " dB, rms " + std::to_string(dr));
        }
    std::printf("     worst: %.3f dB, null %.1f dB\n", worst, worstNull);
}

// test_tap_level at other host rates (the taps go through the same resampler as Main): two voices a rate, faders 1 and
// VOLUME 1, each alone; its OWN output against Main without OWN, peak and RMS within 1 dB, nulling within -30 dB.
TEST(test_tap_level_rates)
{
    const struct { double sr; Voice v[2]; } runs[] = { { 44100, { BassDrum, Cymbal1 } }, { 96000, { Snare, Triangle } },
                                                       { 192000, { Block2, Charleston } } };
    std::printf("     rate    voice        peak own/main dB  rms own/main dB  null dB\n");
    for (const auto& run : runs) {
        const std::vector<PanelEvent> ev = patternEvents(kBusy, run.sr, 0.05);
        for (Voice v : run.v) {
            const Controls c = selecting({ v });
            const OwnRun r = renderOwn(c, ev, 1.2, 1u << v, -1, run.sr);
            const std::vector<float>& own = r.own[(size_t)v];
            const std::vector<float> main = renderOwn(c, ev, 1.2, 0, -1, run.sr).main;
            const double dp = 20 * std::log10(peakOf(own) / peakOf(main)), dr = 20 * std::log10(rmsOf(own) / rmsOf(main));
            const double nd = nullDb(own, main);
            const std::string name = std::to_string((int)run.sr) + " Hz " + kNetlist[v];
            std::printf("     %-6d  %-11s %16.3f %16.3f %8.1f\n", (int)run.sr, kNetlist[v], dp, dr, nd);
            CHECK(r.caps == 0, name + ": no cap hits");
            CHECK(peakOf(main) > 1e-3, name + " sounds through Main");
            CHECK(nd <= -30, name + ": the tap nulls against Main: " + std::to_string(nd) + " dB");
            CHECK(std::fabs(dp) <= 1 && std::fabs(dr) <= 1, name + ": peak " + std::to_string(dp) + " dB, rms "
                                                              + std::to_string(dr));
        }
    }
}

// The BASS DRUM's tap and its Main render are in phase (Tr634's inversion carried): correlation above 0.95.
TEST(test_tap_in_phase)
{
    const std::vector<PanelEvent> ev = patternEvents(kBusy, 48000, 0.05);
    const Controls c = selecting({ BassDrum });
    const std::vector<float> own = renderOwn(c, ev, 1.2, 1u << BassDrum).own[BassDrum];
    const std::vector<float> main = renderMachine(c, ev, 1.2, false);
    double xy = 0, xx = 0, yy = 0;
    for (size_t i = 0; i < own.size(); ++i) { xy += (double)own[i] * main[i]; xx += (double)own[i] * own[i]; yy += (double)main[i] * main[i]; }
    const double r = xy / std::sqrt(xx * yy);
    std::printf("     BASS DRUM tap vs Main: correlation %.4f\n", r);
    CHECK(r > 0.95, "the tap and Main in phase: " + std::to_string(r));
}

namespace {
// The fader-move automation: block i sets each fader on its own triangle, 0.2-1 over 40 blocks (voice v 3v blocks
// along it), and VOLUME on one 0.3-1 over 30.
double tri(int i, int period)
{
    const double p = (double)(i % period) / period;
    return p < 0.5 ? 2 * p : 2 - 2 * p;
}
Controls moved(Controls c, int i)
{
    for (int v = 0; v < kVoices; ++v) c.level[v] = (float)(0.2 + 0.8 * tri(i + 3 * v, 40));
    c.volume = (float)(0.3 + 0.7 * tri(i, 30));
    return c;
}
} // namespace

// Twelve OWN, the busy bar on every row, the faders and VOLUME moved every block: no allocation in setControls or
// process. Then each voice alone, the same automation, its tap against Main: at each move (where it comes out, the
// block's start plus the resampler's latency, and 4 samples either side) the tap's sample step is no larger than
// Main's own by over 0.5% of Main's peak, and the tap nulls against Main within -30 dB through the moves. Main here is
// Main less the same automation with no hits (the bus's DC thump at each move, below).
TEST(test_tap_fader_move_no_alloc)
{
    const std::vector<PanelEvent> ev = patternEvents(kBusy, 48000, 0.05);
    const int bs = 512;
    std::vector<PanelEvent> local;
    local.reserve(ev.size());
    std::vector<float> out(bs);
    {
        auto m = std::make_unique<Machine>();
        m->setControls(allSelected(kSpeed));
        CHECK(m->prepare(48000), "prepare");
        std::vector<std::vector<float>> bufs(kVoices, std::vector<float>(bs));
        size_t e = 0;
        const long long before = g_news;
        for (int i = 0; i < 200; ++i) {
            m->setControls(moved(allSelected(kSpeed), i));
            float* own[kVoices] {};
            for (int v = 0; v < kVoices; ++v) own[v] = bufs[(size_t)v].data();
            blockEvents(ev, e, i * bs, bs, local);
            m->process(out.data(), own, bs, local.data(), (int)local.size());
        }
        CHECK(g_news == before, "no allocation in setControls or process");
    }
    const int blocks = 120;
    // Voice v alone through Main (own false) or OWN, with the automation; silent: no cells, START alone.
    const std::vector<PanelEvent> none = { { (int)std::lround(0.05 * 48000), PanelEvent::Start } };
    const auto render = [&](Voice v, bool ownIt, int& latency, bool silent = false) {
        const std::vector<PanelEvent>& evs = silent ? none : ev;
        auto m = std::make_unique<Machine>();
        m->setControls(moved(selecting({ v }), 0));
        CHECK(m->prepare(48000), "prepare");
        latency = m->latencySamples();
        std::vector<float> mainOut((size_t)(blocks * bs)), tapOut((size_t)(blocks * bs));
        size_t e = 0;
        for (int i = 0; i < blocks; ++i) {
            m->setControls(moved(selecting({ v }), i));
            float* own[kVoices] {};
            if (ownIt) own[v] = tapOut.data() + i * bs;
            blockEvents(evs, e, i * bs, bs, local);
            m->process(mainOut.data() + i * bs, own, bs, local.data(), (int)local.size());
        }
        CHECK(m->capHits() == 0, std::string(kNetlist[v]) + ": no cap hits");
        return ownIt ? tapOut : mainOut;
    };
    double worstExcess = 0, worstNull = -300, smallestPeak = 1;
    std::printf("     voice        main peak  worst tap step - main step (re main peak)  null dB\n");
    for (int v = 0; v < kVoices; ++v) {
        int lat = 0;
        const std::vector<float> tap = render((Voice)v, true, lat), withDc = render((Voice)v, false, lat),
                                 dcOnly = render((Voice)v, false, lat, true);
        // Main's moves also step the bus's DC (the voices' rest voltages through the moving pots) into C669: a
        // thump the tap, built on the voices' deviations from rest, leaves out. Main less its render with no hits
        // (the same automation) is the voice's own part, to the stage's nonlinearity.
        std::vector<float> main(withDc.size());
        for (size_t k = 0; k < main.size(); ++k) main[k] = withDc[k] - dcOnly[k];
        std::printf("     %-11s  DC thump alone peaks at %.4f\n", kNetlist[v], peakOf(dcOnly));
        const double peak = peakOf(main);
        smallestPeak = std::min(smallestPeak, peak);
        double excess = -1;
        for (int i = 1; i < blocks; ++i)
            for (int k = i * bs + lat - 4; k <= i * bs + lat + 4 && k < blocks * bs; ++k) {
                const double t = std::fabs(tap[(size_t)k] - tap[(size_t)k - 1]), mn = std::fabs(main[(size_t)k] - main[(size_t)k - 1]);
                excess = std::max(excess, (t - mn) / peak);
            }
        const double nd = nullDb(tap, main);
        worstExcess = std::max(worstExcess, excess);
        worstNull = std::max(worstNull, nd);
        std::printf("     %-11s  %9.4f  %+12.5f  %8.1f\n", kNetlist[v], peak, excess, nd);
        CHECK(excess <= 0.005, std::string(kNetlist[v]) + ": the tap steps at a move beyond Main's own by "
                                  + std::to_string(excess) + " of Main's peak");
        CHECK(nd <= -30, std::string(kNetlist[v]) + ": the tap nulls against Main through the moves: " + std::to_string(nd));
    }
    std::printf("     worst: step excess %+.5f of Main's peak, null %.1f dB (smallest Main peak %.4f)\n", worstExcess,
                worstNull, smallestPeak);
    CHECK(smallestPeak > 0.01, "every voice sounds");
}
