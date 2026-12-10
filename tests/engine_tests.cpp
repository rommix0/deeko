// Deeko engine tests. Plain C++: prints ALL PASS and exits 0, or lists failures and exits 1.
// Usage: engine_tests [name-filter]
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "harness.h"
#include "Circuit.h"
#include "Circuits.h"
#include "Clock.h"
#include "Logic.h"
#include "Machine.h"
#include "Noise.h"
#include "Output.h"
#include "Pots.h"
#include "Resampler.h"
#include "Triggers.h"
using namespace deeko;

TEST(harness_runs) { CHECK(true, ""); }

// Counting allocator, for the no-allocation tests later.
void* operator new(std::size_t n)
{
    ++g_news;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }


namespace {
// Diode drop for V through R into a Shockley diode, by bisection.
double shockleyVd(double V, double R, double is, double n)
{
    const double vt = 0.02585;
    double lo = 0, hi = V;
    for (int i = 0; i < 200; ++i) {
        const double m = 0.5 * (lo + hi);
        if ((V - m) / R - is * (std::exp(m / (n * vt)) - 1) > 0) lo = m; else hi = m;
    }
    return 0.5 * (lo + hi);
}

// Solver tests against closed forms run at 192 kHz, where the discretisation error is under their tolerances.
constexpr double kUnitRate = 192000.0;

// Magnitude response at node `out` from a one-sample impulse on source `src` (amplitude amp): DFT over n samples.
std::vector<double> impulseMag(Circuit& c, int src, int out, double amp, int n, const std::vector<double>& hz)
{
    c.reset();
    const double v0 = c.v(out);
    std::vector<double> y(n);
    for (int i = 0; i < n; ++i) {
        c.setSource(src, i == 0 ? amp : 0.0, i < 2 ? Change::Step : Change::Smooth);   // the impulse's two edges
        c.step();
        y[i] = c.v(out) - v0;
    }
    std::vector<double> mag;
    for (double f : hz) {
        double re = 0, im = 0;
        for (int i = 0; i < n; ++i) { re += y[i] * std::cos(2 * kPi * f * i / kUnitRate); im -= y[i] * std::sin(2 * kPi * f * i / kUnitRate); }
        mag.push_back(std::sqrt(re * re + im * im) / amp);
    }
    return mag;
}
}

TEST(test_circuit_parse_error)
{
    Circuit c;
    std::string err;
    CHECK(!c.load("R1 a 0 1k\nZ9 a b 3\n", kSimRate, {}, &err), "unknown element rejected");
    CHECK(err.find("line 2") != std::string::npos, "error names the line: " + err);
    Circuit d;
    CHECK(!d.load("R1 a 0 2.2m\n", kSimRate, {}, &err), "bare m suffix rejected (use meg): " + err);
    double pv = 0;   // the parser netlists and voicesim share: suffixes in any case
    CHECK(parseValue("10K", pv) && pv == 1e4 && parseValue("2.2MEG", pv) && std::fabs(pv - 2.2e6) < 1e-6
          && parseValue("4.7n", pv) && std::fabs(pv - 4.7e-9) < 1e-21 && !parseValue("2.2M", pv) && !parseValue("x", pv),
          "parseValue: SPICE suffixes, any case; a bare m rejected");
    Circuit e;
    CHECK(!e.load("R1 a 0 1k\n", kSimRate, { { "R9", 1.0 } }, &err), "override of a missing part rejected: " + err);
    Circuit f;
    CHECK(f.load("Q1 c b 0 NPN bf=450\nR1 c 0 1k\nR2 b 0 1k\n") && std::fabs(f.value("Q1") - 450) < 1e-9, "per-transistor bf");
    Circuit g;
    CHECK(!g.load("R1 a 0 1k\nL1 a 0\n", kSimRate, {}, &err) && err.find("line 2") != std::string::npos, "L without a value rejected: " + err);
    Circuit h;
    CHECK(!h.load("I1 a\n", kSimRate, {}, &err) && err.find("line 1") != std::string::npos, "I with one node rejected: " + err);
}

// V 0 -> 1 V at t = 0 into 1k / 1u: v(1 ms) = 1 - e^-1. At kUnitRate: at 96 kHz the step's half-sample offset
// alone is 0.2%.
TEST(test_circuit_rc_step)
{
    Circuit c;
    CHECK(c.load("V1 in 0 0\nR1 in out 1k\nC1 out 0 1u\n", kUnitRate), "load");
    c.reset();
    c.setSource(c.source("V1"), 1.0, Change::Step);
    for (int i = 0; i < (int)(0.001 * kUnitRate); ++i) c.step();
    CHECK_NEAR(c.v(c.node("out")), 1.0 - std::exp(-1.0), 0.001, "RC step at one tau");
    CHECK_NEAR(c.value("R1"), 1000.0, 1e-9, "value() reads a part");
}

// A 10 V step charges 100 nF through a diode within one sample, then the diode turns off. The cap can't rise above
// the source (less the diode's drop): under the trapezoidal rule the charging current was carried into the next
// sample and doubled it (about 18 V); set as a Change::Step, Circuit solves its sample and the next by backward
// Euler. Set as Smooth, the trapezoidal rule's doubling shows (printed): why every caller says which it is.
TEST(test_circuit_step_no_trapezoidal_doubling)
{
    auto top = [](bool mark) {
        Circuit c;
        CHECK(c.load("V1 in 0 0\nD1 in a\nC1 a 0 100n\nR1 a 0 500k\n"), "load");
        c.reset();
        c.setSource(c.source("V1"), 10.0, mark ? Change::Step : Change::Smooth);
        double t = 0;
        for (int i = 0; i < 100; ++i) { c.step(); t = std::max(t, c.v(c.node("a"))); }
        return t;
    };
    const double marked = top(true), unmarked = top(false);
    std::printf("     diode-C step: the cap peaks at %.3f V from a 10 V step (%.3f V set as Smooth)\n", marked, unmarked);
    CHECK(marked < 10.0 && marked > 9.0, "the cap charges to the source less a diode drop, no higher");
}

// A step (a breakpoint) elsewhere in the circuit leaves a ringing high-Q tank alone (round 5's fix): only the capacitors at a
// diode take a breakpoint's two backward-Euler samples, so a 30 kHz ring loses nothing; whole-circuit backward Euler (Task 7's first rule)
// took 20 dB off it at once.
TEST(test_circuit_step_spares_a_ringing_tank)
{
    auto run = [](bool step) {
        Circuit c;
        CHECK(c.load("I1 0 a 1e-3\nR1 a 0 1e9\nL1 a m 10e-3 warp=C1\nRL m 0 1\nC1 a 0 2.8n\nV2 b 0 0\nR2 b 0 1k\n"), "load");
        c.reset();
        c.setSource(c.source("I1"), 0, Change::Step); // the inductor's 1 mA now rings the tank (30.1 kHz, Q ~1900)
        double after = 0;
        for (int i = 0; i < 400; ++i) {
            if (step && i == 200) c.setSource(c.source("V2"), 12.0, Change::Step);
            c.step();
            if (i > 200) after = std::max(after, std::fabs(c.v(c.node("a"))));
        }
        return after;
    };
    const double with = run(true), without = run(false);
    const double loss = 20 * std::log10(without / with);
    std::printf("     30 kHz tank, a 12 V step elsewhere: the ring's peak after it %.4f V, without the step %.4f V (%.3f dB)\n",
                with, without, loss);
    CHECK(std::isfinite(loss) && std::fabs(loss) < 0.5, "a step elsewhere costs a ringing tank under 0.5 dB");
}

TEST(test_circuit_diode_dc)
{
    Circuit c;
    CHECK(c.load("V1 a 0 5\nR1 a k 1k\nD1 k 0\n"), "load");
    c.reset();
    CHECK(c.dcConverged(), "DC converged");
    CHECK_NEAR(c.v(c.node("k")), shockleyVd(5.0, 1000.0, 2.5e-9, 1.75), 1e-4, "diode drop");
}

// Vcc 9 V, divider 47k / 10k, Rc 4.7k, Re 1k (unbypassed), input through 10u from an ideal source.
// Bias: solve Vth - Ib Rth - Vbe(Ic) - Ie Re = 0 with Vbe = Vt ln(Ic / Is), Ib = Ic / bf.
// Gain: alpha Rc / (re + Re), re = Vt / Ie.
TEST(test_circuit_ce_amp)
{
    Circuit c;
    CHECK(c.load("V1 vcc 0 9\nR1 vcc b 47k\nR2 b 0 10k\nRC vcc c 4.7k\nRE e 0 1k\nQ1 c b e NPN\nVIN in 0 0\nCIN in b 10u\n"), "load");
    c.reset();
    CHECK(c.dcConverged(), "DC converged");
    const double vt = 0.02585, is = 1e-14, bf = 200, vth = 9.0 * 10 / 57, rth = 47e3 * 10e3 / 57e3;
    double lo = 1e-6, hi = 5e-3;
    for (int i = 0; i < 200; ++i) {
        const double ic = 0.5 * (lo + hi);
        const double f = vth - ic / bf * rth - vt * std::log(ic / is) - ic * (1 + 1 / bf) * 1e3;
        if (f > 0) lo = ic; else hi = ic;
    }
    const double ic = 0.5 * (lo + hi);
    const double icMeas = (9.0 - c.v(c.node("c"))) / 4.7e3;
    std::printf("     ce amp: Ic %.4f mA (closed form %.4f)\n", icMeas * 1e3, ic * 1e3);
    CHECK_NEAR(icMeas, ic, 0.02 * ic, "bias within 2%");
    const double ie = ic * (1 + 1 / bf), gain = bf / (bf + 1) * 4.7e3 / (vt / ie + 1e3);
    // 1 mV, 1 kHz for 20 ms; amplitude over the last 10 ms.
    const int src = c.source("VIN"), out = c.node("c");
    const double vc0 = c.v(out);
    double pk = 0;
    for (int i = 0; i < (int)(0.02 * kSimRate); ++i) {
        c.setSource(src, 1e-3 * std::sin(2 * kPi * 1000.0 * i / kSimRate), Change::Smooth);
        c.step();
        if (i >= (int)(0.01 * kSimRate)) pk = std::max(pk, std::fabs(c.v(out) - vc0));
    }
    std::printf("     ce amp: gain %.3f (closed form %.3f)\n", pk / 1e-3, gain);
    CHECK_NEAR(pk / 1e-3, gain, 0.02 * gain, "small-signal gain within 2%");
}

// IC5a's multiple-feedback band-pass: R8 22k in, R12 560 to ground, R11 82k feedback, C4 = C5 = 3.3n.
// Equal C: f0 = 1 / (2 pi C) sqrt((R1 + R2) / (R1 R2 R3)), Q = 0.5 sqrt(R3 (R1 + R2) / (R1 R2)).
TEST(test_circuit_mfb_bandpass)
{
    Circuit c;
    // A near-ideal op-amp, so the closed form applies (the NJM4558 model's 3 MHz GBW pulls the centre
    // about 2% lower; that shift is the real part's and stays in the voices). At kUnitRate: the trapezoidal
    // rule's frequency warping lowers a 7.2 kHz centre 0.5% at 192 kHz, 1.8% at 96 kHz.
    CHECK(c.load(".model OPAMP a0=1e7 gbw=1e12 vlo=-10 vhi=10\nVIN in 0 0\nR8 in a 22k\nR12 a 0 560\nC4 a out 3.3n\nC5 a inv 3.3n\n"
                 "R11 inv out 82k\nX1 0 inv out OPAMP\n", kUnitRate), "load");
    const double r1 = 22e3, r2 = 560, r3 = 82e3, cc = 3.3e-9;
    const double f0 = 1 / (2 * kPi * cc) * std::sqrt((r1 + r2) / (r1 * r2 * r3)), q = 0.5 * std::sqrt(r3 * (r1 + r2) / (r1 * r2));
    std::vector<double> hz;
    for (double f = 4000; f <= 11000; f += 5) hz.push_back(f);
    const auto m = impulseMag(c, c.source("VIN"), c.node("out"), 1e-3, 19200, hz);
    size_t k = 0;
    for (size_t i = 0; i < m.size(); ++i) if (m[i] > m[k]) k = i;
    const double half = m[k] / std::sqrt(2.0);
    size_t a = k, b = k;
    while (a > 0 && m[a] > half) --a;
    while (b + 1 < m.size() && m[b] > half) ++b;
    const double qMeas = hz[k] / (hz[b] - hz[a]);
    std::printf("     mfb: centre %.0f Hz (closed form %.0f), Q %.2f (%.2f)\n", hz[k], f0, qMeas, q);
    CHECK_NEAR(hz[k], f0, 0.01 * f0, "centre within 1%");
    CHECK_NEAR(qMeas, q, 0.05 * q, "Q within 5%");
}

// A 6 V step through 1k into two anti-parallel diodes: Newton never hits its cap.
TEST(test_circuit_newton_cap)
{
    Circuit c;
    CHECK(c.load("V1 in 0 0\nR1 in a 1k\nD1 a 0\nD2 0 a\nC1 a 0 10n\n"), "load");
    c.reset();
    for (int i = 0; i < 1000; ++i) {
        c.setSource(c.source("V1"), (i / 100) % 2 ? -6.0 : 6.0, i % 100 == 0 ? Change::Step : Change::Smooth);   // each edge
        c.step();
    }
    CHECK(c.capHits() == 0, "no Newton cap hits (" + std::to_string(c.capHits()) + ")");
    CHECK(std::isfinite(c.v(c.node("a"))) && std::fabs(c.v(c.node("a"))) < 1.0, "clipped below 1 V");
}

namespace {
// An emitter-coupled Schmitt trigger with no capacitors: a fold with nothing for the sub-steps to resolve, so its
// flip goes through jump(). Q2 conducts (c2 low) until VIN passes the upper fold.
const char* kSchmitt = "V1 vcc 0 12\nVIN in 0 0\nRB in b1 100\nQ1 c1 b1 e NPN\nRC1 vcc c1 470\nR1 c1 b2 1k\n"
                       "R2 b2 0 1k\nQ2 c2 b2 e NPN\nRC2 vcc c2 220\nRE e 0 100\n";

// Loads it at VIN 0 (one state: Q2 on), then ramps VIN to v in 2000 samples; true if Q2 still conducts and no
// sample hit the cap.
bool schmittLowAt(Circuit& c, double v)
{
    c.load(kSchmitt);
    c.reset();
    const int s = c.source("VIN");
    for (int i = 1; i <= 2000; ++i) { c.setSource(s, v * i / 2000.0, Change::Smooth); c.step(); }
    return c.v(c.node("c2")) < 6 && c.capHits() == 0;
}

// The upper fold: the highest VIN a ramp leaves Q2 conducting at with no cap hit (bisection).
double schmittFold()
{
    double lo = 0, hi = 12;
    for (int i = 0; i < 60; ++i) {
        Circuit c;
        const double m = 0.5 * (lo + hi);
        if (schmittLowAt(c, m)) lo = m; else hi = m;
    }
    return lo;
}

// One sample stepping VIN from the fold to past volts beyond it: its pseudo-steps, cap hits, and the largest node
// difference from the high state reached from far above (DC at VIN 6 V, its only state, ramped down).
struct FoldCross { long long steps, caps; double err; bool ok; };
FoldCross crossSchmittFold(double fold, double past)
{
    Circuit c;
    const bool low = schmittLowAt(c, fold);
    const long long steps0 = c.jumpSteps();
    c.setSource(c.source("VIN"), fold + past, Change::Smooth);
    c.step();
    Circuit ref;
    ref.load(kSchmitt);
    const int rs = ref.source("VIN");
    ref.setSource(rs, 6.0, Change::Smooth);
    ref.reset();
    for (int i = 1; i <= 2000; ++i) { ref.setSource(rs, 6.0 + (fold + past - 6.0) * i / 2000.0, Change::Smooth); ref.step(); }
    double err = 0;
    for (int n = 1; n < c.nodeCount(); ++n) err = std::max(err, std::fabs(c.v(n) - ref.v(n)));
    return { c.jumpSteps() - steps0, c.capHits(), err,
             low && ref.dcConverged() && ref.capHits() == 0 && ref.v(ref.node("c2")) > 6 };
}
}

// jump() across a fold: the Schmitt trigger ramped to just below its upper fold, then VIN steps 50 uV past it, into
// the ghost (the old state's root has only just vanished, the residual is flat). The sample lands on the only root
// there (the one reached from far above, every node within 1 uV), with no cap hit, within 60 pseudo-steps: 37 (MSVC),
// 40 (GCC). The bound separates the schedules: from 15 to 100 uV past, halving ptG every step took 28-58 on both
// platforms, SER capped at 1 (min(1.0, f/fPrev), before a968fdc) 61-136 up to 85 uV, and 88 at 50 uV on both. The
// count moves a few steps with the start point (a 3e-12 V shift of the bisected fold moved it from 34 to 37).
TEST(test_circuit_jump_crosses_a_fold)
{
    const double fold = schmittFold();
    const FoldCross r = crossSchmittFold(fold, 50e-6);
    std::printf("     fold at VIN %.9f V; 50 uV past it: %lld pseudo-steps, largest node difference from the high state "
                "%.2g V, cap hits %lld\n", fold, r.steps, r.err, r.caps);
    CHECK(r.ok, "low just below the fold; the reference sits on the high state");
    CHECK(r.err < 1e-6, "lands on the root reached from above");
    CHECK(r.caps == 0, "no cap hit");
    CHECK(r.steps > 0 && r.steps <= 60, "jump() crossed, within 60 pseudo-steps");
}

// jump() on a shallow ghost: VIN 1-10 uV past the fold. There a large ptG pins the nodes, so a pseudo-step falls under
// kTol at once although the plain circuit has no root nearby; jump() used to stop there, the plain solve failed and
// the sample took a cap hit (every offset here). It now stops only when the plain circuit solves: the right root,
// no cap hit, within 100 pseudo-steps (MSVC 43-67, GCC 23-64).
TEST(test_circuit_jump_shallow_ghost)
{
    const double fold = schmittFold();
    for (double uv : { 1.0, 2.0, 3.0, 5.0, 7.0, 10.0 }) {
        const FoldCross r = crossSchmittFold(fold, uv * 1e-6);
        std::printf("     %2.0f uV past the fold: %lld pseudo-steps, largest node difference %.2g V, cap hits %lld\n", uv,
                    r.steps, r.err, r.caps);
        CHECK(r.ok, "low just below the fold; the reference sits on the high state");
        CHECK(r.err < 1e-6, "lands on the root reached from above");
        CHECK(r.caps == 0, "no cap hit");
        CHECK(r.steps > 0 && r.steps <= 100, "jump() crossed, within 100 pseudo-steps");
    }
}

namespace {
// Time (in samples, interpolated) at which v(node) first rises through level.
double crossing(const std::vector<double>& y, double level)
{
    for (size_t i = 1; i < y.size(); ++i)
        if (y[i - 1] < level && y[i] >= level) return (double)(i - 1) + (level - y[i - 1]) / (y[i] - y[i - 1]);
    return -1;
}
}

// A NOISE step 0 -> 1 V into 1k / 100n (slow, so the timing reads as the step's first moment): a step that happened half a sample earlier (frac 0.5) reaches
// half-value half a sample earlier.
TEST(test_noise_step_fraction)
{
    double t[2];
    for (int k = 0; k < 2; ++k) {
        Circuit c;
        CHECK(c.load("NOISE N1 n 0\nR1 n out 1k\nC1 out 0 100n\n"), "load");
        c.reset();
        c.setSource(c.source("N1"), 1.0, Change::Smooth, k == 0 ? 0.0 : 0.5);   // band-limited: its own polyBLEP
        std::vector<double> y;
        for (int i = 0; i < 200; ++i) { c.step(); y.push_back(c.v(c.node("out"))); }
        t[k] = crossing(y, 0.5);
    }
    std::printf("     noise step: half-value at %.3f (frac 0) and %.3f (frac 0.5) samples\n", t[0], t[1]);
    CHECK_NEAR(t[0] - t[1], 0.5, 0.05, "frac 0.5 is half a sample earlier");
}

// The classic two-gate 4069 astable (R 100k, C 10n, no input clamps, threshold vdd/2, rout ~0): period 2 R C ln 3.
TEST(test_inv_astable_period)
{
    Circuit c;
    CHECK(c.load("INV U1 x a vdd=6 rout=1\nINV U2 a b vdd=6 rout=1\nC1 b x 10n\nR1 a x 100k\n"), "load");
    c.reset();
    std::vector<double> y;
    for (int i = 0; i < (int)(0.06 * kSimRate); ++i) { c.step(); y.push_back(c.v(c.node("b"))); }
    std::vector<double> rises;
    for (size_t i = 1; i < y.size(); ++i)
        if (y[i - 1] < 3.0 && y[i] >= 3.0) rises.push_back((double)(i - 1) + (3.0 - y[i - 1]) / (y[i] - y[i - 1]));
    CHECK(rises.size() >= 22, "oscillates (" + std::to_string(rises.size()) + " cycles)");
    if (rises.size() >= 22) {
        const double period = (rises[21] - rises[1]) / 20.0 / kSimRate, want = 2 * 100e3 * 10e-9 * std::log(3.0);
        std::printf("     astable: period %.4f ms (2 R C ln 3 = %.4f ms)\n", period * 1e3, want * 1e3);
        CHECK_NEAR(period, want, 0.015 * want, "period within 1.5%");
    }
}

TEST(test_trig_idle_and_pulse)
{
    Circuit c;
    CHECK(c.load("TRIG T1 t 0 6\nR1 t 0 1k\n"), "load");
    c.reset();
    CHECK_NEAR(c.v(c.node("t")), 6.0, 1e-9, "idle at 6 V");
    c.setSource(c.source("T1"), 0.0, Change::Step);
    c.step();
    CHECK_NEAR(c.v(c.node("t")), 0.0, 1e-9, "pulse reads 0 V on the next step");
}

// A parallel RLC rung by a one-sample current pulse: rings at 1 / (2 pi sqrt(L C)), envelope decays with tau = 2 R C.
// On both solver paths (sparse planned, dense reference).
TEST(test_circuit_lc_ring)
{
    for (const bool ref : { false, true }) {
        Circuit c;
        // L1 is 100 mH, written 0.1 (a bare m is rejected).
        CHECK(c.load("I1 0 a 0\nL1 a 0 0.1\nC1 a 0 100n\nR1 a 0 100k\n"), "load");
        CHECK(ref || c.hasPlan(), "sparse plan built");
        c.setReference(ref);
        c.reset();
        const int src = c.source("I1"), out = c.node("a");
        std::vector<double> y;
        for (int i = 0; i < (int)(0.2 * kSimRate); ++i) {
            c.setSource(src, i == 0 ? 1e-3 : 0.0, i < 2 ? Change::Step : Change::Smooth);
            c.step();
            y.push_back(c.v(out));
        }
        CHECK(c.checkAssembly(), "sparse assembly equals the full one");
        CHECK(ref || c.factorisations() == c.iterations(), "sparse path never fell back to dense");
        // Zero crossings (interpolated) and half-cycle peaks over the first 0.1 s.
        std::vector<double> zc;
        double sx = 0, sy = 0, sxx = 0, sxy = 0, pk = 0;
        int pkAt = 0, n = 0;
        for (int i = 1; i < (int)(0.1 * kSimRate); ++i) {
            if (std::fabs(y[i]) > pk) { pk = std::fabs(y[i]); pkAt = i; }
            if ((y[i - 1] < 0) != (y[i] < 0)) {
                zc.push_back(i - 1 + y[i - 1] / (y[i - 1] - y[i]));
                if (zc.size() > 1) { const double t = pkAt / kSimRate, l = std::log(pk); sx += t; sy += l; sxx += t * t; sxy += t * l; ++n; }
                pk = 0;
            }
        }
        CHECK(zc.size() > 100, "rings (" + std::to_string(zc.size()) + " zero crossings)");
        if (zc.size() < 2 || n < 2) continue;
        const double f = (zc.size() - 1) / 2.0 / ((zc.back() - zc.front()) / kSimRate), fWant = 1 / (2 * kPi * std::sqrt(0.1 * 100e-9));
        const double tau = -1 / ((n * sxy - sx * sy) / (n * sxx - sx * sx)), tauWant = 2 * 100e3 * 100e-9;
        std::printf("     lc ring (%s): %.2f Hz (closed form %.2f), tau %.3f ms (%.3f)\n", ref ? "dense" : "sparse", f, fWant, tau * 1e3, tauWant * 1e3);
        CHECK_NEAR(f, fWant, 0.005 * fWant, "frequency within 0.5%");
        CHECK_NEAR(tau, tauWant, 0.05 * tauWant, "decay within 5%");
    }
}

// Ring frequency of a 25 mH / 3.3 nF tank kicked by a 1 us current pulse, from zero crossings over 20 periods.
static double tankRing(const char* l1Line, const std::vector<PartOverride>& ov = {})
{
    Circuit c;
    const std::string net = std::string("I1 0 a 0\n") + l1Line + "\nC1 a 0 3.3n\nR1 a 0 1meg\n";
    if (!c.load(net, kSimRate, ov)) return -1;
    c.reset();
    const int src = c.source("I1"), out = c.node("a");
    std::vector<double> zc;
    double prev = 0;
    for (int i = 0; i < (int)(0.01 * kSimRate) && zc.size() < 41; ++i) {
        c.setSource(src, i == 0 ? 1e-3 : 0.0, i < 2 ? Change::Step : Change::Smooth);
        c.step();
        const double y = c.v(out);
        if (i > 1 && (prev < 0) != (y < 0)) zc.push_back(i - 1 + prev / (prev - y));
        prev = y;
    }
    if (zc.size() < 41) return -2;
    return 20.0 / ((zc.back() - zc.front()) / kSimRate);
}

TEST(test_circuit_lc_prewarp)
{
    const double want = 1 / (2 * kPi * std::sqrt(25e-3 * 3.3e-9));
    const double f = tankRing("L1 a 0 25e-3 warp=C1");
    std::printf("     prewarped tank: %.1f Hz (drawn %.1f)\n", f, want);
    CHECK_NEAR(f, want, 0.005 * want, "rings at the drawn frequency");
}

TEST(test_circuit_lc_unwarped_is_flat)
{
    const double want = (kSimRate / kPi) * std::atan(kPi * 17.52e3 / kSimRate);
    const double f = tankRing("L1 a 0 25e-3");
    std::printf("     unwarped tank: %.1f Hz (expected %.1f)\n", f, want);
    CHECK_NEAR(f, want, 0.01 * want, "the trapezoidal rule pulls it flat");
}

TEST(test_circuit_prewarp_keeps_override)
{
    const double want = 1 / (2 * kPi * std::sqrt(25e-3 * 3.3e-9)) / std::sqrt(1.1);
    const double f = tankRing("L1 a 0 25e-3 warp=C1", { { "L1", 27.5e-3 } });
    CHECK_NEAR(f, want, 0.005 * want, "overridden coil rings at its own frequency");
    const double wantC = 1 / (2 * kPi * std::sqrt(25e-3 * 3.63e-9));
    const double fc = tankRing("L1 a 0 25e-3 warp=C1", { { "C1", 3.63e-9 } });
    CHECK_NEAR(fc, wantC, 0.005 * wantC, "overridden capacitor: rings at its own frequency");
    Circuit c;
    CHECK(c.load("L1 a 0 25e-3 warp=C1\nC1 a 0 3.3n\n", kSimRate, { { "L1", 27.5e-3 } }), "load");
    CHECK_NEAR(c.value("L1"), 27.5e-3, 1e-12, "value() stays unwarped");
}

TEST(test_circuit_prewarp_bad_cap)
{
    Circuit c;
    std::string err;
    CHECK(!c.load("L1 a 0 25e-3 warp=C9\nC1 a 0 3.3n\n", kSimRate, {}, &err), "missing cap rejected");
    CHECK(err.find("warp") != std::string::npos, "error names warp: " + err);
    CHECK(!c.load("L1 a 0 25e-3 warp=R1\nR1 a 0 3.3n\n", kSimRate, {}, &err), "non-cap rejected");
    CHECK(!c.load("L1 a 0 25e-3 warp=\nC1 a 0 3.3n\n", kSimRate, {}, &err) && err.find("line 1") != std::string::npos,
          "an empty warp= rejected at its line: " + err);
    CHECK(!c.load("L1 a 0 25e-3\nL2 b 0 25e-3 warp=C1\nC1 a 0 3.3n\nL3 b 0 25e-3 warp=C9\n", kSimRate, {}, &err)
          && err.find("line 4") != std::string::npos, "a later coil's warp error names its own line: " + err);
}

// An R, C or L override of 0 or less is rejected, naming the part (an L or C of 0 put a warp's f0 at infinity).
TEST(test_circuit_override_not_positive)
{
    const char* net = "R1 a 0 1k\nL1 a 0 25e-3 warp=C1\nC1 a 0 3.3n\nQ1 a a 0 NPN\n";
    for (const char* part : { "R1", "L1", "C1" })
        for (double v : { 0.0, -1.0 }) {
            Circuit c;
            std::string err;
            CHECK(!c.load(net, kSimRate, { { part, v } }, &err) && err.find(part) != std::string::npos,
                  std::string(part) + " = " + std::to_string(v) + " rejected: " + err);
        }
    Circuit ok;
    CHECK(ok.load(net, kSimRate, { { "L1", 27.5e-3 }, { "C1", 3.0e-9 }, { "R1", 2e3 } }), "positive overrides load");
}

// A warp= tank at or above half the sim rate is rejected, naming the coil: a 33.1 kHz tank (round 5's hi-hat, option F) loads at 96 kHz,
// not at 48 kHz (and 50 kHz is out at 96 kHz too).
TEST(test_circuit_prewarp_above_nyquist)
{
    Circuit c;
    std::string err;
    const char* hihat = "L601 a 0 6.89e-3 warp=C621\nC621 a 0 3.35n\n";   // 33.1 kHz
    CHECK(c.load(hihat, 96000, {}, &err), "33.1 kHz at 96 kHz: " + err);
    CHECK(!c.load(hihat, 48000, {}, &err), "33.1 kHz at 48 kHz rejected");
    CHECK(err.find("L601") != std::string::npos && err.find("line 1") != std::string::npos, "error names the coil: " + err);
    CHECK(!c.load("L1 a 0 1e-3 warp=C1\nC1 a 0 10.13n\n", 96000, {}, &err), "50.0 kHz at 96 kHz rejected");
    CHECK(err.find("L1") != std::string::npos, "error names the coil: " + err);
}

// DC: an inductor is a short.
TEST(test_circuit_inductor_dc)
{
    Circuit c;
    CHECK(c.load("V1 a 0 5\nR1 a b 1k\nL1 b 0 0.01\n"), "load");   // 10 mH
    c.reset();
    CHECK(c.dcConverged(), "DC converged");
    CHECK_NEAR(c.v(c.node("b")), 0.0, 1e-6, "no volts across the inductor");
}

// The closed forms below include the solver's 1e-12 S from every node to ground (a few nV here).
constexpr double kGminTest = 1e-12;

TEST(test_circuit_current_source)
{
    Circuit c;
    CHECK(c.load("I1 0 a 2e-3\nR1 a 0 1k\n"), "load");   // 2 mA (a bare m is rejected)
    c.reset();
    CHECK_NEAR(c.v(c.node("a")), 2e-3 / (1e-3 + kGminTest), 1e-9, "2 mA into 1k");
    c.setSource(c.source("I1"), 1e-3, Change::Step);
    c.step();
    CHECK_NEAR(c.v(c.node("a")), 1e-3 / (1e-3 + kGminTest), 1e-9, "1 mA on the next step");
}

TEST(test_circuit_set_resistance)
{
    Circuit c;
    CHECK(c.load("V1 a 0 10\nR1 a b 1k\nR2 b 0 1k\n"), "load");
    c.reset();
    CHECK_NEAR(c.v(c.node("b")), 10 * 1e-3 / (2e-3 + kGminTest), 1e-9, "divider at 5 V");
    CHECK(c.resistor("R9") == -1, "absent resistor is -1");
    const int r2 = c.resistor("R2");
    const long long before = g_news;
    c.setResistance(r2, 3e3, Change::Step);
    c.step();
    CHECK(g_news == before, "no allocation in setResistance or step");
    CHECK_NEAR(c.v(c.node("b")), 10 * 1e-3 / (1e-3 + 1 / 3e3 + kGminTest), 1e-9, "divider at 7.5 V after R2 = 3k");
    CHECK(c.checkAssembly(), "sparse assembly equals the full one");
}

// Nodes touched only by V sources (va, vb) still get a planned diagonal: jump()'s pseudo-step conductance stamps
// every node's. The clock's flips go through jump(), so its CK edges must land on the same samples with or
// without the extra sources.
TEST(test_circuit_vsource_only_node_diagonal)
{
    const std::string clock(circuitText("clock"));
    Circuit plain, extra;
    CHECK(plain.load(clock), "load clock");
    CHECK(extra.load(clock + "VA va 0 1\nVB vb va 2\n"), "load clock + V-only nodes");
    CHECK(extra.hasPlan(), "sparse path");
    const int ck = plain.node("ck"), vb = extra.node("vb");
    int same = 0, n = (int)(0.5 * kSimRate);
    for (int i = 0; i < n; ++i) {
        plain.step();
        extra.step();
        same += std::fabs(plain.v(ck) - extra.v(ck)) < 1e-6;
    }
    CHECK(same == n, std::to_string(n - same) + " samples where CK differs");
    CHECK_NEAR(extra.v(vb), 3.0, 1e-9, "VB on VA");
    CHECK(extra.checkAssembly(), "sparse assembly equals the full one");
}

// ---------------------------------------------------------------- Pots

TEST(test_pot_tapers)
{
    CHECK(taperA(0) == 0, "taperA(0)");
    CHECK(taperA(1) == 1, "taperA(1)");
    CHECK_NEAR(taperA(0.5), 0.1, 1e-12, "taperA(0.5) = 10%");
    bool mono = true;
    for (int i = 0; i < 100; ++i) mono = mono && taperA((i + 1) / 100.0) > taperA(i / 100.0);
    CHECK(mono, "taperA monotonic");
    CHECK(taperLin(0.25) == 0.25, "taperLin(0.25)");
    CHECK(taperA(-1) == 0 && taperLin(-1) == 0, "clamp low");
    CHECK(taperA(2) == 1 && taperLin(2) == 1, "clamp high");
}

TEST(test_set_pot)
{
    Circuit c;
    CHECK(c.load("V1 a 0 10\nRt a w 1\nRb w 0 1\n"), "load");
    c.reset();
    const Pot pot { c.resistor("Rt"), c.resistor("Rb"), 10000 };
    setPot(c, pot, 0.3);
    c.step();
    CHECK_NEAR(c.v(c.node("w")), 3.0, 1e-6, "wiper at 30%");
    for (double f : { 0.0, 1.0 }) {
        setPot(c, pot, f);
        c.step();
        CHECK(std::isfinite(c.v(c.node("w"))), "finite at the ends");
    }
}

// ---------------------------------------------------------------- Resampler

namespace {
// Resample `seconds` of a kSimRate sine (amplitude 1) to hostSr; Hann-windowed amplitude at hz over the
// last half of the output.
double resampledAmp(double hostSr, double hz, double seconds, double inHz = -1)
{
    Resampler r;
    r.prepare(hostSr);
    long long n = 0;
    const int outN = (int)(seconds * hostSr);
    std::vector<double> y(outN);
    const double fin = inHz > 0 ? inHz : hz;
    for (int k = 0; k < outN; ++k) {
        for (int i = r.need(); i > 0; --i, ++n) r.push((float)std::sin(2 * kPi * fin * n / kSimRate));
        y[k] = r.pop();
    }
    const int a = outN / 2, len = outN - a;
    double re = 0, im = 0, ws = 0;
    for (int i = 0; i < len; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2 * kPi * i / (len - 1));
        re += w * y[a + i] * std::cos(2 * kPi * hz * i / hostSr);
        im -= w * y[a + i] * std::sin(2 * kPi * hz * i / hostSr);
        ws += w;
    }
    return 2 * std::sqrt(re * re + im * im) / ws;
}
}

TEST(test_resampler_passband)
{
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (double hz : { 100.0, 1000.0, 5000.0, 10000.0, 15000.0, 18000.0 }) {
            const double db = 20 * std::log10(resampledAmp(sr, hz, 0.4));
            if (std::fabs(db) > 0.05) std::printf("     resampler @%.0f: %.0f Hz %+.3f dB\n", sr, hz, db);
            CHECK(std::fabs(db) <= 0.1, "passband within 0.1 dB at " + std::to_string((int)sr) + " / " + std::to_string((int)hz));
        }
}

// A 30 kHz tone would alias to 14.1 kHz at 44.1 kHz: at least 80 dB down.
TEST(test_resampler_alias)
{
    const double db = 20 * std::log10(resampledAmp(44100, 44100 - 30000, 0.4, 30000) + 1e-30);
    std::printf("     resampler: 30 kHz -> %.1f dB at 14.1 kHz\n", db);
    CHECK(db <= -80, "alias at least 80 dB down");
}

// Host rates under 44.1 kHz: the band follows the host (passband to 0.4535 of its rate, as 20 kHz is of 44.1):
// whatever lies above its Nyquist is at least 80 dB down, and the passband stays within 0.1 dB.
TEST(test_resampler_low_host_rates)
{
    for (double sr : { 22050.0, 32000.0 }) {
        const double in = 0.6 * sr, out = sr - in;     // 0.6 of the host rate folds to 0.4
        const double db = 20 * std::log10(resampledAmp(sr, out, 0.4, in) + 1e-30);
        std::printf("     resampler @%.0f: %.0f Hz -> %.1f dB at %.0f Hz\n", sr, in, db, out);
        CHECK(db <= -80, "alias at least 80 dB down at " + std::to_string((int)sr));
        for (double f : { 100.0, 1000.0, 0.3 * sr, 0.45 * sr }) {
            const double p = 20 * std::log10(resampledAmp(sr, f, 0.4));
            CHECK(std::fabs(p) <= 0.1, "passband within 0.1 dB at " + std::to_string((int)sr) + " / " + std::to_string((int)f));
        }
    }
}

TEST(test_resampler_latency)
{
    for (double sr : { 44100.0, 48000.0, 96000.0 }) {
        Resampler r;
        r.prepare(sr);
        long long n = 0;
        std::vector<float> y;
        for (int k = 0; k < (int)(0.01 * sr); ++k) {
            for (int i = r.need(); i > 0; --i, ++n) r.push(n == 0 ? 1.0f : 0.0f);
            y.push_back(r.pop());
        }
        int at = 0;
        for (size_t i = 0; i < y.size(); ++i) if (std::fabs(y[i]) > std::fabs(y[at])) at = (int)i;
        std::printf("     resampler @%.0f: impulse peak at %d, latency %.2f host samples (%.3f ms)\n", sr, at, r.latencySeconds() * sr, r.latencySeconds() * 1e3);
        CHECK(std::fabs(at - r.latencySeconds() * sr) <= 1.0, "peak at the stated latency");
        CHECK(std::abs(r.latencyHost() - (int)std::lround(r.latencySeconds() * sr)) == 0, "latencyHost rounds latencySeconds");
    }
}

// The internal/host ratio is not an integer at 44.1 kHz; counting is exact, so a minute shows no drift.
TEST(test_resampler_no_drift)
{
    Resampler r;
    r.prepare(44100);
    long long pushed = 0;
    const long long pops = 60LL * 44100;
    for (long long k = 0; k < pops; ++k) {
        for (int i = r.need(); i > 0; --i, ++pushed) r.push(0.0f);
        r.pop();
    }
    const long long want = (pops - 1) * (long long)kSimRate / 44100 + 1;
    CHECK(std::llabs(pushed - want) <= 1, "pushes " + std::to_string(pushed) + " vs " + std::to_string(want));
}

TEST(test_resampler_odd_rates)
{
    for (double sr : { 22050.0, 384000.0 }) {
        const double a = resampledAmp(sr, 1000, 0.2);
        std::printf("     resampler @%.0f: 1 kHz at %+.3f dB\n", sr, 20 * std::log10(a));
        CHECK(std::isfinite(a) && std::fabs(20 * std::log10(a)) <= 0.5, "1 kHz level within 0.5 dB at " + std::to_string((int)sr));
    }
}
TEST(test_circuits_embedded)
{
    CHECK(!circuitText("rc").empty(), "rc netlist compiled in");
    CHECK(circuitText("nope").empty(), "unknown name is empty");
}

TEST(test_sn7493_counts)
{
    SN7493 c;
    for (int i = 1; i <= 16; ++i) {
        c.clockA(true);
        CHECK(c.q == (i - 1) % 16, "rising edge changes nothing");
        const bool qaBefore = c.qa();
        c.clockA(false);
        if (qaBefore && !c.qa()) { c.clockB(true); c.clockB(false); } // QA falling clocks B
        else c.clockB(c.qa());
        CHECK(c.q == i % 16, "count " + std::to_string(i));
    }
}

TEST(test_sn7493_reset_dominates)
{
    auto pulseA = [](SN7493& c) { c.clockA(true); c.clockA(false); };
    for (int one = 0; one < 2; ++one) {
        SN7493 c;
        c.q = 2;
        c.reset(one == 0, one == 1);
        pulseA(c);
        CHECK(c.q == 3, "one R0 high is not a reset (count continues 2 -> 3)");
    }
    SN7493 c;
    c.q = 7;
    c.reset(true, true);
    CHECK(c.q == 0, "reset");
    pulseA(c); c.clockB(true); c.clockB(false);
    CHECK(c.q == 0, "reset holds through clocks");
    c.q = 6;
    c.reset(false, true);
    pulseA(c);
    CHECK(c.q == 7, "counts on from nonzero after release");
    c.q = 6; // B rising edge changes nothing
    c.clockB(true);
    CHECK(c.q == 6, "rising edge on B leaves QB-QD unchanged");
}

TEST(test_sn74154_truth_table)
{
    for (int g = 0; g < 4; ++g)
        for (int n = 0; n < 16; ++n) {
            const bool g1 = g & 1, g2 = g & 2;
            const uint16_t want = (!g1 && !g2) ? (uint16_t)~(1u << n) : 0xFFFF;
            CHECK(sn74154((uint8_t)n, g1, g2) == want, "n=" + std::to_string(n) + " g=" + std::to_string(g));
        }
}

TEST(test_sn7420_truth_table)
{
    for (int i = 0; i < 16; ++i)
        CHECK(sn7420(i & 1, i & 2, i & 4, i & 8) == (i != 15), "in=" + std::to_string(i));
}

TEST(test_sn7474_truth_table)
{
    SN7474Half f;
    f.set(false, true, true, true);
    CHECK(!f.q && f.qn(), "D not captured without an edge");
    f.set(true, true, true, true);
    CHECK(f.q && !f.qn(), "rising edge captures D=1");
    f.set(true, false, true, true);
    f.set(false, false, true, true);
    CHECK(f.q, "falling edge and D changes do nothing");
    f.set(true, false, true, true);
    CHECK(!f.q, "rising edge captures D=0");
    f.set(false, false, false, true);
    CHECK(f.q && !f.both, "preset");
    f.set(true, false, false, true);
    CHECK(f.q, "preset overrides clock");
    f.set(false, true, true, false);
    CHECK(!f.q && f.qn() && !f.both, "clear");
    f.set(true, true, true, false);
    CHECK(!f.q, "clear overrides clock");
    f.set(false, true, false, false);
    CHECK(f.both && f.qn(), "both low: Q-bar high");
    CHECK(f.q, "both low: Q high");
    f.set(false, false, true, true);
    CHECK(!f.both, "both clears on release");
    f.set(false, true, false, false);
    f.set(true, false, false, false);
    CHECK(f.q && f.both, "rising clock while PRE and CLR both low leaves Q high");
    f.set(true, false, true, true); // release with clock already high: no edge
    CHECK(f.q && !f.both, "releasing PRE/CLR with clock high captures nothing");
}

// ---------------------------------------------------------------- Clock

namespace {
struct ClockPeriod { double mean = -1, shortest = 0, longest = 0; }; // ms; mean -1: it doesn't oscillate

// CK period over n periods (rising crossings, 8 by default) after 100 ms of settling.
ClockPeriod clockPeriod(double rot, int n = 8)
{
    Clock k;
    k.setSpeed(rot);
    ClockPeriod p;
    if (!k.prepare()) return p;
    std::vector<double> rises;
    const long long settle = (long long)(0.1 * kSimRate), limit = (long long)(std::max(6.0, 0.1 + 0.4 * (n + 1)) * kSimRate);
    for (long long t = 0; t < limit && (int)rises.size() < n + 1; ++t)
        if (k.step() && k.ck() && t >= settle) rises.push_back(t - 1 + k.edgeFrac());
    if ((int)rises.size() < n + 1) return p;
    const double ms = 1e3 / kSimRate;
    p.mean = (rises[(size_t)n] - rises[0]) / n * ms;
    p.shortest = p.longest = (rises[1] - rises[0]) * ms;
    for (int i = 2; i <= n; ++i) {
        p.shortest = std::min(p.shortest, (rises[i] - rises[i - 1]) * ms);
        p.longest = std::max(p.longest, (rises[i] - rises[i - 1]) * ms);
    }
    return p;
}
}

TEST(test_clock_dc_op)
{
    Clock k;
    std::string err;
    // prepare() is false unless the DC operating point at +5 V converged. It then powers up from 0 V, so
    // circuit().dcConverged() afterwards describes that 0 V state, not the +5 V one.
    CHECK(k.prepare(&err), err);
    const int ck = k.circuit().node("ck");
    for (int n = 0; n < (int)(0.05 * kSimRate); ++n) k.step();
    const double v = k.circuit().v(ck);
    std::printf("     clock: CK at %.3f V after 50 ms\n", v);
    CHECK(v < 0.8 || v > 2.0, "CK at a TTL level after 50 ms");
    CHECK(k.ck() == (v > 1.4), "ck() matches the node");
}

TEST(test_clock_period_vs_speed)
{
    double prev = 1e9;
    bool falling = true;
    for (int i = 0; i <= 10; ++i) {
        const ClockPeriod p = clockPeriod(i / 10.0);
        std::printf("     clock: speed %.1f -> %.1f ms (single periods %.2f-%.2f)\n", i / 10.0, p.mean, p.shortest, p.longest);
        falling = falling && p.mean > 0 && p.mean < prev;
        prev = p.mean;
    }
    CHECK(falling, "period falls strictly as speed rises");
}

// A fixed-step astable repeats itself: over 12 s, single periods within 0.05 ms of each other and each edge
// within 0.1 ms of k x the mean period, with no failed solver samples. 0.94 is about the demo video's 122 ms; 0.5
// (render's default) took a cap hit about once a period before jump() stopped only on a plain solve (0.3-0.85 did).
TEST(test_clock_period_steady)
{
    for (double rot : { 0.0, 0.5, 0.94, 1.0 }) {
        Clock k;
        k.setSpeed(rot);
        CHECK(k.prepare(), "prepare");
        std::vector<double> rises; // ms
        for (long long n = 0; n < (long long)(12 * kSimRate); ++n)
            if (k.step() && k.ck() && n >= (long long)(0.1 * kSimRate)) rises.push_back((n - 1 + k.edgeFrac()) * 1e3 / kSimRate);
        if (rises.size() < 20) { CHECK(false, "too few periods at " + std::to_string(rot)); continue; }
        const double mean = (rises.back() - rises.front()) / (double)(rises.size() - 1);
        double shortest = 1e9, longest = 0, drift = 0;
        for (size_t i = 1; i < rises.size(); ++i) {
            shortest = std::min(shortest, rises[i] - rises[i - 1]);
            longest = std::max(longest, rises[i] - rises[i - 1]);
            drift = std::max(drift, std::fabs(rises[i] - rises.front() - (double)i * mean));
        }
        std::printf("     clock: speed %.2f, %d periods of %.4f ms: spread %.4f ms, drift %.4f ms, failed samples %lld\n",
                    rot, (int)rises.size() - 1, mean, longest - shortest, drift, k.circuit().capHits());
        CHECK(longest - shortest < 0.05, "period spread at " + std::to_string(rot));
        CHECK(drift < 0.1, "drift from k x mean at " + std::to_string(rot));
        CHECK(k.circuit().capHits() == 0, "no failed solver samples at " + std::to_string(rot));
    }
}

// One step is one CK period (the SN7493 counts -CK on CK1, its QA clocks CK2). The videos' grids are 122 and
// 164 ms; with 10% margin the range must reach 110 and 180 ms.
TEST(test_clock_covers_recordings)
{
    const double slow = clockPeriod(0).mean, fast = clockPeriod(1).mean;
    std::printf("     clock: %.1f ms (speed 0) to %.1f ms (speed 1)\n", slow, fast);
    CHECK(fast > 0 && fast <= 110, "fastest step at most 110 ms");
    CHECK(slow >= 180, "slowest step at least 180 ms");
}

TEST(test_clock_speed_extremes)
{
    for (double rot : { 0.0, 1.0 }) {
        Clock k;
        k.setSpeed(rot);
        CHECK(k.prepare(), "prepare (false unless the DC operating point at +5 V converged) at " + std::to_string(rot));
        int edges = 0;
        for (int n = 0; n < (int)(4 * kSimRate); ++n) edges += k.step();
        CHECK(edges >= 4, std::to_string(edges) + " edges in 4 s at " + std::to_string(rot));
    }
}

// ---------------------------------------------------------------- Triggers, noise, output

TEST(test_triggers_dc_op)
{
    Triggers t;
    std::string err;
    CHECK(t.prepare(&err), err);
    CHECK(t.circuit().dcConverged(), "DC operating point");
    for (int v = 0; v < kVoices; ++v) t.setOn((Voice)v, true);
    double worst = 0;
    for (int v = 0; v < kVoices; ++v) worst = std::max(worst, std::fabs(t.voiceVolts((Voice)v)));
    std::printf("     triggers: row lines low, every voice on: highest voice input %.3f V\n", worst);
    CHECK(worst < 0.3, "every trigger near 0 V with the row lines low");
}

namespace {
// 20 ms low, 20 ms high on the given row lines (bit v: voice v's), 20 ms low: each voice's rose() count, and the pulse
// at `probe` and on its E line.
struct TriggerPulse { int rises[kVoices] {}; int total = 0; double widthMs = 0, peak = 0, eHigh = 0; };
TriggerPulse rowPulse(Triggers& t, uint16_t rows, Voice probe)
{
    TriggerPulse p;
    const int n20 = (int)(0.02 * kSimRate), e = t.circuit().node("e" + std::to_string(probe + 1));
    int above = 0;
    for (int i = 0; i < 3 * n20; ++i) {
        t.setRowLines(i >= n20 && i < 2 * n20 ? rows : 0);
        t.step();
        for (int v = 0; v < kVoices; ++v) { p.rises[v] += t.rose() >> v & 1; p.total += t.rose() >> v & 1; }
        above += t.voiceVolts(probe) > 6.0;
        p.peak = std::max(p.peak, t.voiceVolts(probe));
        p.eHigh = std::max(p.eHigh, t.circuit().v(e));
    }
    p.widthMs = above * 1e3 / kSimRate;
    return p;
}
}

// CLAVE and TRIANGLE (the original's pair 3, E3), each on its own copy of the stage.
TEST(test_triggers_one_edge_per_selected_voice)
{
    Triggers t;
    CHECK(t.prepare(), "prepare");
    const long long before = g_news;
    t.setOn(Clave, true);
    TriggerPulse p = rowPulse(t, 1u << Clave | 1u << Triangle, Clave);
    CHECK(g_news == before, "no allocation in setOn, setRowLines or step");
    std::printf("     triggers: 20 ms high on CLAVE's E line (%.3f V) -> its input above 6 V for %.3f ms, peak %.3f V\n",
                p.eHigh, p.widthMs, p.peak);
    CHECK(p.rises[Clave] == 1, std::to_string(p.rises[Clave]) + " CLAVE edges");
    CHECK(p.total == 1, std::to_string(p.total) + " edges in all: TRIANGLE is off");
    CHECK_NEAR(p.widthMs, 20.0, 0.05, "the trigger follows its E line");
    CHECK(p.peak > 11.0, "the trigger line reaches +12 V through its R516");
    t.setOn(Triangle, true);
    p = rowPulse(t, 1u << Clave | 1u << Triangle, Triangle);
    std::printf("     triggers: both on -> TRIANGLE input above 6 V for %.3f ms, peak %.3f V\n", p.widthMs, p.peak);
    CHECK(p.rises[Clave] == 1 && p.rises[Triangle] == 1, "one edge each");
    CHECK(p.total == 2, std::to_string(p.total) + " edges in all");
    p = rowPulse(t, 1u << Triangle, Triangle);
    CHECK(p.rises[Triangle] == 1 && p.total == 1, "TRIANGLE's row alone fires TRIANGLE alone");
}

namespace {
// In-place radix-2 FFT; a.size() a power of two.
void fft(std::vector<std::complex<double>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const std::complex<double> w1 = std::polar(1.0, -2 * kPi / (double)len);
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w = 1;
            for (size_t k = 0; k < len / 2; ++k, w *= w1) {
                const std::complex<double> u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
        }
    }
}
}

// The generator alone. A single 2 s record's 20 Hz band holds only 9 FFT bins, so its level scatters by about
// 1.2 dB whatever the generator; the bands are averaged over 16 independent 2 s records (seeds 1-16), which
// brings that to about 0.3 dB.
TEST(test_noise_source_flat)
{
    const int n = (int)(2 * kSimRate), nfft = 1 << 18, records = 16;
    std::vector<double> centre, band;
    for (int k = -17; k <= 13; ++k) centre.push_back(1000 * std::pow(2.0, k / 3.0)); // 19.7 Hz - 20.2 kHz
    band.assign(centre.size(), 0.0);
    std::vector<std::complex<double>> x(nfft);
    double sumSq = 0;
    for (int s = 1; s <= records; ++s) {
        GaussNoise g;
        g.seed((uint64_t)s);
        std::fill(x.begin(), x.end(), std::complex<double>());
        for (int i = 0; i < n; ++i) { x[i] = g.next(); sumSq += std::norm(x[i]); }
        fft(x);
        for (size_t b = 0; b < centre.size(); ++b) {
            const int lo = (int)std::ceil(centre[b] * std::pow(2.0, -1.0 / 6) * nfft / kSimRate);
            const int hi = (int)std::floor(centre[b] * std::pow(2.0, 1.0 / 6) * nfft / kSimRate);
            double e = 0;
            for (int k = lo; k <= hi; ++k) e += std::norm(x[k]);
            band[b] += e / (hi - lo + 1);
        }
    }
    double mean = 0, lo = 1e9, hi = -1e9;
    for (double& b : band) { b = 10 * std::log10(b); mean += b / band.size(); }
    for (double b : band) { lo = std::min(lo, b - mean); hi = std::max(hi, b - mean); }
    const double rms = std::sqrt(sumSq / ((double)n * records));
    std::printf("     noise: %d third-octave bands 20 Hz-20 kHz within %+.2f / %+.2f dB of their mean; RMS %.4f\n",
                (int)band.size(), lo, hi, rms);
    CHECK(lo >= -1 && hi <= 1, "bands within 1 dB of their mean");
    CHECK_NEAR(rms, 1.0, 0.01, "unit variance");

    // Seeding: the same seed repeats, another seed doesn't.
    GaussNoise a, b, d;
    a.seed(1); b.seed(1); d.seed(2);
    bool same = true, differ = false;
    for (int i = 0; i < 10000; ++i) { const double va = a.next(); same = same && va == b.next(); differ = differ || va != d.next(); }
    CHECK(same, "same seed, same samples");
    CHECK(differ, "different seed, different samples");

    // Level: the junction current's RMS doubles with setLevel (same seed).
    auto driveRms = [](double level) {
        Noise nz;
        CHECK(nz.prepare(nullptr, 7), "prepare");
        nz.setLevel(level);
        const int src = nz.circuit().source("INZ");
        double s = 0;
        const int m = (int)(0.25 * kSimRate);
        for (int i = 0; i < m; ++i) { nz.step(); s += nz.circuit().sourceValue(src) * nz.circuit().sourceValue(src); }
        return std::sqrt(s / m);
    };
    const double r1 = driveRms(1e-9), r2 = driveRms(2e-9);
    std::printf("     noise: drive RMS %.4g A at level 1e-9, %.4g A at 2e-9\n", r1, r2);
    CHECK_NEAR(r2 / r1, 2.0, 0.02, "RMS doubles with the level");
    CHECK_NEAR(r1, 1e-9, 0.05e-9, "RMS is the level");
}

TEST(test_noise_dc_op)
{
    Noise nz;
    std::string err;
    CHECK(nz.prepare(&err), err);
    const Circuit& c = nz.circuit();
    CHECK(c.dcConverged(), "DC operating point");
    const double c612 = c.v(c.node("c612")), e611 = c.v(c.node("e611")), nj = c.v(c.node("nj"));
    std::printf("     noise: junction %.3f V, Tr612 collector %.3f V, Tr611 emitter %.3f V, noise line %.3f V\n",
                nj, c612, e611, nz.volts());
    CHECK(c612 > 1 && c612 < 11, "Tr612's collector between 1 and 11 V");
    CHECK(e611 > 1 && e611 < 11, "Tr611's emitter between 1 and 11 V");
    // Running: the noise line moves, and stepping doesn't allocate.
    nz.setLevel(1e-8);
    const double dc = nz.volts();
    double s = 0;
    const int m = (int)(0.2 * kSimRate);
    const long long before = g_news;
    for (int i = 0; i < m; ++i) { nz.step(); s += (nz.volts() - dc) * (nz.volts() - dc); }
    CHECK(g_news == before, "no allocation in step");
    std::printf("     noise: level 1e-8 A -> %.3f mV RMS on the noise line\n", 1e3 * std::sqrt(s / m));
    CHECK(s > 0, "the noise line moves");
}

namespace {
// out()'s 1 kHz amplitude for a 0.1 V 1 kHz sine on BASS DRUM: 50 ms to settle, then 50 whole periods.
double outputAmp(double level, double volume)
{
    Output o;
    o.setLevel(BassDrum, level);
    o.setVolume(volume);
    CHECK(o.prepare(), "prepare");
    const int settle = (int)(0.05 * kSimRate), m = (int)(0.05 * kSimRate);
    double re = 0, im = 0;
    for (int i = 0; i < settle + m; ++i) {
        const double ph = 2 * kPi * 1000.0 * i / kSimRate;
        o.setVoice(BassDrum, 0.1 * std::sin(ph));
        o.step();
        if (i >= settle) { re += o.out() * std::cos(ph); im += o.out() * std::sin(ph); }
    }
    return 2 * std::sqrt(re * re + im * im) / m;
}
}

TEST(test_output_dc_and_gain)
{
    Output o;
    std::string err;
    CHECK(o.prepare(&err), err);
    CHECK(o.circuit().dcConverged(), "DC operating point");
    const long long before = g_news;
    o.setLevel(Charleston, 0.5);
    o.setVolume(0.7);
    o.setVoice(Snare, 0.0);
    double prev = 0, change = 0;
    for (int i = 0; i < (int)(0.5 * kSimRate); ++i) {
        o.step();
        if (i >= (int)(0.4 * kSimRate)) change = std::max(change, std::fabs(o.out() - prev));
        prev = o.out();
    }
    CHECK(g_news == before, "no allocation in the setters or step");
    std::printf("     output: zero inputs -> %.6f V, largest step over the last 100 ms %.2g V\n", o.out(), change);
    CHECK(change < 1e-9, "settles to a constant");

    double last = 1e9;
    bool falling = true;
    for (double lv : { 1.0, 0.75, 0.5, 0.25, 0.0 }) {
        const double a = outputAmp(lv, 1.0);
        std::printf("     output: level %.2f -> %.4g V\n", lv, a);
        falling = falling && a < last;
        last = a;
    }
    CHECK(falling, "falls as the level goes 1 -> 0");
    const double full = outputAmp(1.0, 1.0);
    CHECK(full > 0.01, "a 0.1 V input reaches the output");
    last = 1e9;
    falling = true;
    for (double vol : { 1.0, 0.75, 0.5, 0.25, 0.0 }) {
        const double a = outputAmp(1.0, vol);
        std::printf("     output: volume %.2f -> %.4g V (%.1f dB)\n", vol, a, 20 * std::log10(a / full));
        falling = falling && a < last;
        last = a;
    }
    CHECK(falling, "falls as the volume goes 1 -> 0");
    CHECK(last < full * 1e-4, "volume 0 is more than 80 dB down");
}

// ---------------------------------------------------------------- Machine

namespace {
// The SPEED rotation (a float, as Controls holds it) whose steady CK period is within 0.5 ms of targetMs, by
// bisection on the clock alone (the period falls as speed rises); periodMs: its measured period.
float speedFor(double targetMs, double& periodMs)
{
    double lo = 0, hi = 1;
    float mid = 0.5f;
    for (int i = 0; i < 30; ++i) {
        mid = (float)(0.5 * (lo + hi));
        periodMs = clockPeriod(mid).mean;
        if (std::fabs(periodMs - targetMs) <= 0.5) break;
        (periodMs > targetMs ? lo : hi) = mid;
    }
    return mid;
}

struct FiredAt { long long at; Voice voice; bool operator==(const FiredAt&) const = default; }; // at: host sample
struct Render { std::vector<FiredAt> fired; std::vector<float> out; };

PanelEvent stepPress(long long at, int row, int step, bool down) { return { (int)at, PanelEvent::Step, row, step, down }; }

// The test pattern at host rate sr: x16, BASS DRUM's row steps 1, 5, 9, 13 and SNARE's steps 3, 11 pressed at 10 ms,
// START at 0.3 s (whole host samples at 44.1-192 kHz), BASS DRUM and SNARE on.
std::vector<PanelEvent> patternEvents(double sr)
{
    std::vector<PanelEvent> ev;
    const long long press = std::llround(0.01 * sr);
    for (auto [row, step] : { std::pair { (int)BassDrum, 0 }, { BassDrum, 4 }, { BassDrum, 8 }, { BassDrum, 12 },
                              { Snare, 2 }, { Snare, 10 } }) {
        ev.push_back(stepPress(press, row, step, true));
        ev.push_back(stepPress(press, row, step, false));
    }
    ev.push_back({ (int)std::llround(0.3 * sr), PanelEvent::Start });
    return ev;
}

Controls patternControls(float speed)
{
    Controls c;
    c.speed = speed;
    c.on[BassDrum] = c.on[Snare] = true;
    for (float& l : c.level) l = 1;
    return c;
}

// Renders the pattern in blocks of `block`, events and triggers at absolute host samples.
Render renderPattern(double sr, int block, double seconds, float speed)
{
    auto m = std::make_unique<Machine>();
    m->setControls(patternControls(speed));
    std::string err;
    CHECK(m->prepare(sr, &err), "prepare: " + err);
    const std::vector<PanelEvent> ev = patternEvents(sr);
    const long long n = std::llround(seconds * sr);
    Render r;
    r.out.resize((size_t)n);
    std::vector<PanelEvent> local;
    size_t e = 0;
    for (long long pos = 0; pos < n; pos += block) {
        const int len = (int)std::min<long long>(block, n - pos);
        local.clear();
        for (; e < ev.size() && ev[e].offset < pos + len; ++e) {
            local.push_back(ev[e]);
            local.back().offset -= (int)pos;
        }
        m->process(r.out.data() + pos, nullptr, len, local.data(), (int)local.size());
        int count = 0;
        const Fired* f = m->lastTriggers(count);
        for (int i = 0; i < count; ++i) r.fired.push_back({ pos + f[i].offset, f[i].voice });
    }
    return r;
}

struct Speed { float rot; double ms; };
const Speed& speed164()
{
    static const Speed s = [] { Speed v {}; v.rot = speedFor(164, v.ms); return v; }();
    return s;
}
}

// Two bars at 164 ms a step (the sale pattern's grid): every trigger on its step x the clock period from the
// first, within one host sample, with the right voice.
TEST(test_machine_plays_a_pattern)
{
    const Speed s = speed164();
    // The grid's period over 256 clock periods. Single periods jitter by about one sim sample (0.0104 ms), so a mean
    // over n of them is good to about 0.0104 / n ms a step, or 0.3 / n ms over the 30 steps checked: speed164()'s 8
    // periods left about +-1.9 host samples at 48 kHz, more than the 1-sample tolerance; 256 leave about 0.06.
    const double ms = clockPeriod(s.rot, 256).mean;
    std::printf("     machine: SPEED %.6f gives %.4f ms a step (%.4f over 8 periods)\n", s.rot, ms, s.ms);
    const double sr = 48000, period = ms * 1e-3 * sr; // host samples a step
    const Render r = renderPattern(sr, 512, 0.3 + 33 * s.ms * 1e-3, s.rot);
    CHECK(!r.fired.empty(), "something fired");
    if (r.fired.empty()) return;
    std::vector<std::pair<int, Voice>> expected; // step, voice
    for (int k = 0; k < 32; ++k) {
        if (k % 4 == 0) expected.push_back({ k, BassDrum });
        if (k % 8 == 2) expected.push_back({ k, Snare });
    }
    const double t0 = (double)r.fired[0].at;
    std::vector<FiredAt> inBars;
    for (const FiredAt& f : r.fired) if (f.at < t0 + 31.5 * period) inBars.push_back(f);
    CHECK(inBars.size() == expected.size(), std::to_string(inBars.size()) + " triggers in two bars");
    double worst = 0;
    for (size_t i = 0; i < std::min(inBars.size(), expected.size()); ++i) {
        const double err = inBars[i].at - (t0 + expected[i].first * period);
        worst = std::max(worst, std::fabs(err));
        CHECK(inBars[i].voice == expected[i].second, "voice of trigger " + std::to_string(i));
        CHECK(std::fabs(err) <= 1.0, "trigger " + std::to_string(i) + " off by " + std::to_string(err) + " host samples");
    }
    std::printf("     machine: %d triggers in two bars, worst %.3f host samples off the step grid\n", (int)inBars.size(), worst);
}

TEST(test_machine_block_size_invariance)
{
    const Render ref = renderPattern(48000, 1, 1.5, 0.95f);
    CHECK(ref.fired.size() >= 4, std::to_string(ref.fired.size()) + " triggers in 1.5 s");
    for (int block : { 7, 64, 512, 4096 }) {
        const Render r = renderPattern(48000, block, 1.5, 0.95f);
        CHECK(r.fired == ref.fired, "block " + std::to_string(block) + ": the same triggers");
        CHECK(r.out == ref.out, "block " + std::to_string(block) + ": the same output samples");
    }
}

// The clock runs at the simulation rate whatever the host's, so each trigger lands in the same simulation sample;
// the host sample that pulls it in is at most one host sample later.
TEST(test_machine_same_timing_every_rate)
{
    const Render ref = renderPattern(96000, 512, 2.0, 0.95f);
    CHECK(ref.fired.size() >= 6, std::to_string(ref.fired.size()) + " triggers in 2 s");
    for (double sr : { 44100.0, 48000.0, 192000.0 }) {
        const Render r = renderPattern(sr, 512, 2.0, 0.95f);
        CHECK(r.fired.size() == ref.fired.size(), std::to_string(r.fired.size()) + " triggers at " + std::to_string(sr));
        double worst = 0;
        bool voices = true;
        for (size_t i = 0; i < std::min(r.fired.size(), ref.fired.size()); ++i) {
            worst = std::max(worst, std::fabs(r.fired[i].at / sr - ref.fired[i].at / 96000.0));
            voices = voices && r.fired[i].voice == ref.fired[i].voice;
        }
        std::printf("     machine: %.0f Hz host, worst %.2f us from the 96 kHz render\n", sr, worst * 1e6);
        CHECK(voices, "the same voices at " + std::to_string(sr));
        CHECK(worst <= 1 / 96000.0 + 1 / sr + 1e-12, "timing at " + std::to_string(sr));
    }
}

TEST(test_machine_no_alloc_in_process)
{
    auto m = std::make_unique<Machine>();
    m->setControls(patternControls(0.95f));
    CHECK(m->prepare(48000), "prepare");
    std::vector<float> out(256);
    std::array<PanelEvent, 9> ev { stepPress(0, 0, 0, true), stepPress(10, 0, 0, false), PanelEvent { 20, PanelEvent::Start },
                                   stepPress(100, Snare, 2, true), stepPress(120, Snare, 2, false), PanelEvent { 200, PanelEvent::RowCancel, 1 },
                                   PanelEvent { .offset = 210, .kind = PanelEvent::SelectSlot, .slot = 1 },
                                   PanelEvent { .offset = 220, .kind = PanelEvent::CopySlot, .slot = 0, .to = 2 },
                                   PanelEvent { .offset = 230, .kind = PanelEvent::SelectSlot, .slot = 0 } };
    const long long before = g_news;
    for (int i = 0; i < 100; ++i) {
        m->setControls(patternControls(i % 2 ? 0.95f : 0.9f));
        m->process(out.data(), nullptr, (int)out.size(), ev.data(), (int)ev.size());
    }
    CHECK(g_news == before, "no allocation in setControls or process");
}

// HOLD puts every step line high, stopped too, so a row fires the moment one of its cells is set: the trigger's
// host sample shows where the event was applied.
TEST(test_machine_event_offsets_clamped)
{
    auto m = std::make_unique<Machine>();
    Controls c = patternControls(0.5f);
    c.hold = true;
    m->setControls(c);
    CHECK(m->prepare(48000), "prepare");
    const int n = 64;
    std::vector<float> out(n);
    m->process(out.data(), nullptr, n, nullptr, 0);
    const PanelEvent early[] = { stepPress(-5, 0, 3, true), stepPress(-5, 0, 3, false),
                                 stepPress(0, 12, 0, false), stepPress(0, 0, 16, false), stepPress(0, -1, 0, false),
                                 { 0, PanelEvent::RowCancel, 12 }, { 0, PanelEvent::RowCancel, -1 } };
    m->process(out.data(), nullptr, n, early, (int)std::size(early));
    int count = 0;
    const Fired* f = m->lastTriggers(count);
    CHECK(count == 1 && f[0].offset == 0 && f[0].voice == BassDrum, "offset -5 applied at 0");
    const PanelEvent late[] = { stepPress(n + 10, Snare, 7, true), stepPress(n + 10, Snare, 7, false) };
    m->process(out.data(), nullptr, n, late, 2);
    f = m->lastTriggers(count);
    CHECK(count == 1 && f[0].offset == n - 1 && f[0].voice == Snare, "offset n+10 applied at n-1");
    CHECK(m->storedSteps(BassDrum) == 1u << 3 && m->storedSteps(Snare) == 1u << 7, "both cells set");
    for (int r = 0; r < kVoices; ++r)
        if (r != BassDrum && r != Snare) CHECK(m->storedSteps(r) == 0, "out-of-range events ignored, row " + std::to_string(r));
    CHECK(m->stepLamps(0) == 1u << 3, "HOLD lights the set lamps");
}

TEST(test_machine_reprepare_keeps_state)
{
    auto m = std::make_unique<Machine>();
    Controls c;
    c.speed = 1.0f;
    c.timeSig = 12;
    c.on[Block2] = c.on[Cymbal1] = true;
    m->setControls(c);
    CHECK(m->prepare(96000), "prepare");
    std::vector<float> out(9600);
    const PanelEvent ev[] = { stepPress(0, Block2, 2, true), stepPress(0, Block2, 2, false), stepPress(0, Block2, 7, true),
                              stepPress(0, Block2, 7, false), stepPress(0, Cymbal1, 9, true), stepPress(0, Cymbal1, 9, false) };
    m->process(out.data(), nullptr, (int)out.size(), ev, (int)std::size(ev));
    CHECK(m->prepare(96000), "prepare again");
    CHECK(m->storedSteps(Block2) == ((1u << 2) | (1u << 7)) && m->storedSteps(Cymbal1) == 1u << 9, "cells kept");
    CHECK(!m->running(), "still stopped");
    const PanelEvent start { 0, PanelEvent::Start };
    int highest = -1;
    bool block2 = false, cymbal1 = false, others = false;
    for (int b = 0; b < 15; ++b) { // 1.5 s at about 46 ms a step: two x12 bars at least
        m->process(out.data(), nullptr, 960 * 10, b == 0 ? &start : nullptr, b == 0);
        highest = std::max(highest, m->currentStep());
        int count = 0;
        const Fired* f = m->lastTriggers(count);
        for (int i = 0; i < count; ++i) {
            block2 |= f[i].voice == Block2;
            cymbal1 |= f[i].voice == Cymbal1;
            others |= f[i].voice != Block2 && f[i].voice != Cymbal1;
        }
    }
    CHECK(m->running(), "running");
    CHECK(highest == 11, "x12 kept: highest step " + std::to_string(highest));
    CHECK(block2 && cymbal1 && !others, "on/off kept: BLOCK 2 and CYMBAL 1 only");
}

// The machine's exact output and triggers, pinned: the test pattern for 4 s at 48 kHz in 512-sample blocks, as an
// FNV-1a hash of the output's float bytes, then each trigger's host sample (int64) and voice (int32). Captured on
// the first green run (2026-12-01); any change to the circuits, the logic or their order shows up here.
// The maths libraries may round differently, so the value is pinned per platform; GCC x64 (Linux) captured
// 2026-12-01 and came out the same as MSVC x64. Re-pinned 2026-12-01 (piece 2, voice slots): R651 and R743 in
// output.cir change the silent output's round-off residue (peak 7.7e-13 -> 1.6e-12 V); without those two lines the
// voice wiring leaves the old 0x848648df2e641bdc. Both platforms again agree. Re-pinned 2026-12-02 (the six ringers'
// netlists): the pattern's BASS DRUM now sounds (output peak 0.352); MSVC and GCC no longer agree bit for bit, as
// expected once a Newton-solved transistor reaches the output (was 0x27828e2fe8294ee9 on both). Re-pinned 2026-12-02
// (the CLAVE's round-1 trimmer): at mid-track the CLAVE free-ran, unselected, under the whole pattern (output peak
// 0.352); with R627 at 0.11 it is silent until struck (peak 0.194). Was 0x66d1b58b260c8d12 / 0xae12904ff5eb7889.
// Re-pinned 2026-12-02 (the ringers tuned to the solo runs, round 2: trimmers and twin-T parts, the CLAVE's R631):
// output peak 0.194 -> 0.181. Was 0x7324ad4c05318747 / 0xf55e78729fdfdcae.
// Re-pinned 2026-12-02 (the three metals' netlists): unselected, they sit at rest under the pattern, and their outputs
// carry a round-off residue (their leak at rest is under -250 dB re 1 V); with their outputs held at 0 the old hash
// comes back. Output peak 0.181 unchanged. Was 0x703e268d9ee92c58 / 0x288ed5dfffb36951.
// Re-pinned 2026-12-02 (the solver: backward Euler on a source step's sample and the next): the clock's power-up and
// every trigger edge into the voices now take two backward-Euler samples, so the sounding BASS DRUM's strike and the
// clock's start move slightly. Output peak 0.181 unchanged. Was 0x40423cf4edd1e55e / 0xf58e271a01623237.
// Re-pinned 2026-12-02 (the metals and the noise level tuned, Task 7): the unselected metals sit at rest under the
// pattern, and their junction capacitances now pass a little of the noise line through to their outputs (leak about
// -157 dB re 1 V rms); Rt663 and the noise generator's capacitances change that line. Output peak 0.181 unchanged.
// Was 0xf989bb1df3444721 / 0xc2a389f5e4d5e415.
// Re-pinned 2026-12-02 (Task 7 fix round 1): a select switch closing is now a solver step (RTRIG open -> closed: two
// backward-Euler samples), and the pattern's BASS DRUM and SNARE are selected at the start; Tr611/Tr612 get beta 600
// and Rt663 moves to 0.04. Output peak 0.181 unchanged. Was 0x4e2fb634f2b5a5d9 / 0x503cbfceb45548ec.
// Re-pinned 2026-12-02 (round 4, CYMBAL 2's body level): its input parts moved, and noise.cir's CYMBAL 2 load lines
// mirror them, so the noise line under the unselected metals' junction caps changes. Output peak 0.181 unchanged.
// Was 0x92ebf0c13ac26044 / 0xdc7967001d65c82e.
// Re-pinned 2026-12-02 (round 5, the solver: a step's two backward-Euler samples now apply to the capacitors at a diode
// only, the trapezoidal rule everywhere else): the pattern's BASS DRUM and SNARE strikes, the select edges and the
// clock's power-up move by their first samples. Output peak 0.181 -> 0.180. Was 0x9db7a33c12ec42ea / 0xbaae72e2ba6a9f97.
// Re-pinned 2026-12-02 (round 5, option F on the hi-hat and CYMBAL 1): their input parts moved, and noise.cir's load
// lines mirror them, so the noise line under the unselected metals' junction caps changes. Output peak 0.180
// unchanged. Was 0xa4d9766c620d5aac / 0xb9beaefa18d228f5.
// Re-pinned 2026-12-02 (round 5 review: the hi-hat's C622 0.82n -> 0.9n, its 10% tolerance): the unselected hi-hat's
// output at rest moves. Output peak 0.180 unchanged. Was 0xc10ff44cf03b421d / 0xb3751059f9931f14.
// Re-pinned 2026-12-02 (Task 8, the SNARE's, TRIANGLE's and ROLLING DRUM's netlists, as drawn): the pattern's SNARE
// (selected, row 5 steps 3 and 11) now sounds, and the unselected TRIANGLE and ROLLING DRUM sit at rest under it with
// a round-off residue on their outputs; with the three outputs held at 0 the old hash comes back. Output peak 0.180
// unchanged. Was 0x732a05b6a0d17a1c / 0xbbcef181599070b9.
// Re-pinned 2026-12-02 (Task 8 fix round 1: Dw901/1's lug order flipped, round 7's call): the unselected ROLLING DRUM's rest
// residue moves on MSVC (GCC's hash unchanged). Output peak 0.180 unchanged. Was 0xd266bd89f07b5e80 (MSVC).
// Re-pinned 2026-12-02 (Task 9, round 7: the SNARE, TRIANGLE and ROLLING DRUM tuned): the pattern's SNARE (selected)
// sounds as tuned, the unselected TRIANGLE's and ROLLING DRUM's rest residues move with their parts, and noise.cir's
// SNARE load line mirrors its envelope trimmer, so the noise line under the unselected metals moves (-149 to -175 dBFS
// in their solo renders). Output peak 0.180 unchanged. Was 0xd0306629e695b979 / 0xd566d18b22015f38.
// Re-pinned 2026-12-02 (round 7, the SNARE's option B, the user's pick: C625 12n and R649 22K): the pattern's SNARE
// sounds as picked, and noise.cir's SNARE load mirrors C625, so the noise line under the unselected metals moves.
// Output peak 0.180 unchanged. Was 0x42e87eaccaa6cad9 / 0xa8ff0f449ec805ad.
// Re-pinned 2026-12-02 (round 7: the ROLLING DRUM's noise part tuned in tolerance): the unselected roll's rest
// residue moves, and noise.cir's ROLLING DRUM load mirrors C674 and Rt737, so the noise line under the unselected
// metals moves. Output peak 0.180 unchanged. Was 0x66265dd6b52c2d0d / 0x2fce2d6122d57b7d.
// Re-pinned 2026-12-02 (round 7, the ROLLING DRUM's option B, the user's pick: R741 22K and C675 12n): the unselected
// roll's rest residue moves, and noise.cir's ROLLING DRUM load mirrors C675. Output peak 0.180 unchanged.
// Was 0xd55e52c758b9625b / 0xfd7623fb947f10e1.
// Re-pinned 2026-12-02 (round 7, the ROLLING DRUM's option C, the user's pick: C683 back to its drawn 47n, C684 taken as
// 56n): the unselected roll's astable at rest moves. Output peak 0.180 unchanged. Was 0xc19c8b8e3f1f26da /
// 0x7a571c07956c59c4.
// Re-pinned 2026-12-03 (round 7, the ROLLING DRUM's option F, the user's pick: C683 taken as 330n): the unselected
// roll's astable at rest moves. Output peak 0.180 unchanged. Was 0xa9ddcd25c9165f64 / 0x894e85ef42963a9f.
// Re-pinned 2026-12-03 (round 9, option B on the hi-hat and CYMBAL 1: the level): their parts moved, the unselected
// hi-hat's and CYMBAL 1's outputs at rest move with them, and noise.cir's load lines mirror their input parts, so the
// noise line under the unselected noise voices moves. Output peak 0.180 unchanged. Was 0xbecd79802aead762 /
// 0x3def35665021bfca.
// Re-pinned 2026-12-09 (CPU piece, Task 6: a circuit with no C or L no longer extrapolates its Newton start with
// shortcuts on): the trigger lines' last bits move, and the voices with them. test_cpu_null: -148 dB (golden pattern)
// and -154 / -160 dB (busy, MSVC / GCC) re the reference. Output peak 0.180 unchanged. Was 0xc8bab9e744fce07a /
// 0xf914aa5601f421ad.
// Re-pinned 2026-12-09 (CPU piece, Task 6: with shortcuts on, the voices, noise and output stop Newton at a 1e-8 A
// junction current tolerance, the ROLLING DRUM and TRIANGLE at 1e-6; the clock and trigger lines stay at 1e-9):
// test_cpu_null -78.1 dB (golden pattern), -70.4 dB (busy without the free-running two) re the reference. Output
// peak 0.180 unchanged. Was 0x10ac830e176c8554 / 0xda080f01ff501f95.
// Re-pinned 2026-12-09 (sections, Task 1: a row, a trigger stage and a level pot per voice; the pattern rewritten per
// voice, BASS DRUM's and SNARE's own rows): triggers.cir's twelve stages move the trigger lines' last bits, and
// output.cir's twelve 50 K pots (at full travel, as here) the output's. The sound is kept: against before-renders of
// the old code (render, 44.1 kHz, each pair's row copied into both voices, on = the old select, faders at full) the
// nulls are Main -95.1 dB (busy bar, upper voices), -93.4 dB (all twelve), sale bar -95.4 dB, this pattern -102.3 dB,
// each voice alone -91.9 dB or better (ROLLING DRUM and TRIANGLE included: hits, period and peak unchanged), every
// trigger at the same sample. Output peak 0.180 unchanged. Was 0x23a9f4faaa13b875 / 0xccd563cfab6eda70.
#if defined(_MSC_VER) && defined(_M_X64)
constexpr uint64_t kGoldenMachine = 0x2f46f67aeade9644ull;
#elif defined(__GNUC__) && defined(__x86_64__) && defined(__linux__)
constexpr uint64_t kGoldenMachine = 0x15466706e4db83dbull;
#else
constexpr uint64_t kGoldenMachine = 0;           // other platforms: printed, not compared
#endif
TEST(test_machine_golden)
{
    const auto t0 = std::chrono::steady_clock::now();
    const Render r = renderPattern(48000, 512, 4.0, 0.95f);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](const void* p, size_t bytes) {
        for (size_t q = 0; q < bytes; ++q) { h ^= static_cast<const unsigned char*>(p)[q]; h *= 1099511628211ull; }
    };
    mix(r.out.data(), r.out.size() * sizeof(float));
    for (const FiredAt& f : r.fired) {
        const int64_t at = f.at;
        const int32_t v = f.voice;
        mix(&at, sizeof at);
        mix(&v, sizeof v);
    }
    float peak = 0;
    for (float x : r.out) peak = std::max(peak, std::fabs(x));
    std::printf("     machine: hash 0x%016llx, %d triggers, output peak %.3g; %.0f ms to render 4 s (%.1f%% of real time)\n",
                (unsigned long long)h, (int)r.fired.size(), peak, secs * 1e3, secs / 4.0 * 100);
    CHECK(r.fired.size() >= 12, "the pattern fires");
    CHECK(kGoldenMachine == 0 || h == kGoldenMachine, "the machine's output is exactly the pinned one");
}

// CPU piece, Task 4: a circuit whose step left its whole state bit-identical twice running skips its steps until an
// input changes; nothing it outputs differs from the same circuit with shortcuts off.
namespace {
// Steps a and its shortcuts-off twin b n times; false at the first node that differs by more than tol volts (0: bit
// for bit). A static circuit (no C or L) differs in its last bits with shortcuts on (it doesn't extrapolate), so its
// twins compare within 10 uV: a missed wake would differ by volts.
bool stepTwins(Circuit& a, Circuit& b, int n, double tol = 0)
{
    for (int i = 0; i < n; ++i) {
        a.step();
        b.step();
        for (int k = 1; k < a.nodeCount(); ++k) if (!(std::fabs(a.v(k) - b.v(k)) <= tol)) return false;
    }
    return true;
}
constexpr double kStaticTol = 1e-5;  // Newton stops within kTol (1 uV) of the root, from either start
bool loadTwins(Circuit& a, Circuit& b, std::string_view text)
{
    b.setShortcuts(false);
    if (!a.load(text) || !b.load(text)) return false;
    a.reset();
    b.reset();
    return true;
}
} // namespace

TEST(test_circuit_fixed_point_skip)
{
    Circuit a, b;
    CHECK(loadTwins(a, b, circuitText("triggers")), "load");
    CHECK(stepTwins(a, b, 2000, kStaticTol), "matches shortcuts off");
    std::printf("     triggers held: %lld of 2000 steps skipped\n", a.skippedSteps());
    CHECK(a.skippedSteps() > 1500 && b.skippedSteps() == 0, "the settled trigger lines skip most steps");
    // Held high, their last bits cycle every 8 steps: skipped too, replaying the cycle.
    for (int r = 1; r <= kVoices; ++r) for (Circuit* c : { &a, &b }) c->setSource(c->source("VQ" + std::to_string(r)), 3.4, Change::Step);
    const long long s0 = a.skippedSteps();
    CHECK(stepTwins(a, b, 2000, kStaticTol), "held high: matches shortcuts off");
    std::printf("     triggers held high: %lld of 2000 steps skipped\n", a.skippedSteps() - s0);
    CHECK(a.skippedSteps() - s0 > 1500, "held high, they skip too");
}

TEST(test_circuit_fixed_point_wakes)
{
    Circuit a, b;
    CHECK(loadTwins(a, b, circuitText("triggers")), "load");
    CHECK(stepTwins(a, b, 2000, kStaticTol), "settle");
    const int q1 = a.source("VQ1"), line = a.node("t1"), r = a.resistor("R501_1");
    const double rest = a.v(line);
    for (Circuit* c : { &a, &b }) c->setSource(q1, 3.4, Change::Step);
    CHECK(stepTwins(a, b, 500, kStaticTol) && a.v(line) != rest, "a row line edge wakes it");
    for (Circuit* c : { &a, &b }) c->setSource(q1, 0, Change::Step);
    CHECK(stepTwins(a, b, 2000, kStaticTol), "and setting it back");
    CHECK(std::fabs(a.v(line) - rest) < 1e-12, "back at rest (held, its last bit may alternate)");
    long long s0 = a.skippedSteps();
    for (Circuit* c : { &a, &b }) c->setSource(q1, 0, Change::Smooth);
    CHECK(stepTwins(a, b, 1, kStaticTol) && a.skippedSteps() == s0 + 1, "setting the value it has doesn't wake it");
    s0 = a.skippedSteps();
    for (Circuit* c : { &a, &b }) c->setResistance(r, 15e3, Change::Smooth);
    CHECK(stepTwins(a, b, 2000, kStaticTol) && a.skippedSteps() < s0 + 2000, "a resistance change wakes it");
    Circuit n, m;
    CHECK(loadTwins(n, m, "NOISE N1 n 0\nR1 n out 1k\nC1 out 0 100n\n"), "load the NOISE netlist");
    CHECK(stepTwins(n, m, 2000) && n.skippedSteps() > 0, "the NOISE netlist settles");
    s0 = n.skippedSteps();
    for (Circuit* c : { &n, &m }) c->setSource(c->source("N1"), 1, Change::Smooth, 0.5);
    CHECK(stepTwins(n, m, 200) && n.skippedSteps() == s0, "a band-limited step wakes it through its correction");
}

// A long resting cycle is caught: the output stage at rest with every fader at 0.39 cycles in its last bits with a
// period of 30 (MSVC). The skip's cheap gate used to record x on checked steps only, 33 steps apart after a miss, so a
// cycle was caught only when those steps covered all its phases: with kMaxPeriod 32, a cycle of distinct states with a
// period of 21-31 never was.
TEST(test_circuit_skip_long_cycle)
{
    Output a, b;
    for (int v = 0; v < kVoices; ++v) for (Output* o : { &a, &b }) o->setLevel((Voice)v, 0.39);
    b.circuit().setShortcuts(false);
    CHECK(a.prepare() && b.prepare(), "prepare");
    double worst = 0;
    for (int i = 0; i < 40000; ++i) { a.step(); b.step(); worst = std::max(worst, std::fabs(a.out() - b.out())); }
    std::vector<double> x;
    const long long s0 = a.circuit().skippedSteps();
    for (int i = 0; i < 20000; ++i) {
        a.step();
        b.step();
        worst = std::max(worst, std::fabs(a.out() - b.out()));
        x.push_back(b.out());
    }
    int period = 0;
    for (int p = 1; p < 200 && !period; ++p) {
        bool ok = true;
        for (size_t n = 10000; n < x.size() && ok; ++n) ok = x[n] == x[n - (size_t)p];
        if (ok) period = p;
    }
    const long long skipped = a.circuit().skippedSteps() - s0;
    std::printf("     output at rest, faders 0.39: period %d (shortcuts off), %lld of 20000 steps skipped, worst %.3g V\n",
                period, skipped, worst);
    CHECK(worst <= 1e-9, "matches shortcuts off");
    CHECK(skipped > 19000, "the resting cycle is skipped");
}

// A circuit with no capacitors or inductors has no state to extrapolate: it starts each sample's Newton from the last
// solution, so once its inputs hold it reaches a fixed point and skips (the trigger lines after a row line falls;
// with the extrapolation their last bits cycled every 58 samples).
TEST(test_static_circuit_settles)
{
    Circuit a;
    CHECK(a.load(circuitText("triggers")), "load");
    a.reset();
    auto rows = [&a](double v) { for (int r = 1; r <= kVoices; ++r) a.setSource(a.source("VQ" + std::to_string(r)), v, Change::Step); };
    for (int i = 0; i < 3; ++i) {
        rows(3.4);
        for (int k = 0; k < 3000; ++k) a.step();
        rows(0);
        const long long s0 = a.skippedSteps();
        for (int k = 0; k < 3000; ++k) a.step();
        std::printf("     triggers after a fall: %lld of 3000 steps skipped\n", a.skippedSteps() - s0);
        CHECK(a.skippedSteps() - s0 > 2500, "the trigger lines settle after a fall");
    }
}

int main(int argc, char** argv)
{
    // engine_tests lives in the build dir or build/<Config>.
    g_buildDir = std::filesystem::absolute(argv[0]).parent_path().parent_path();
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int ran = 0;
    for (auto& t : registry()) {
        if (filter && !std::strstr(t.name, filter)) continue;
        g_current = t.name;
        int before = g_failures;
        t.fn();
        ++ran;
        std::printf("%s %s\n", g_failures == before ? "ok  " : "FAIL", t.name);
    }
    if (g_failures) { std::printf("%d FAILURE(S) in %d test(s)\n", g_failures, ran); return 1; }
    std::printf("ALL PASS (%d tests)\n", ran);
    return 0;
}
