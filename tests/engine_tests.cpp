// Deeko Box engine tests. Plain C++: prints ALL PASS and exits 0, or lists failures and exits 1.
// Usage: engine_tests [name-filter]
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <new>
#include <string>
#include <vector>

#include "harness.h"
#include "Circuit.h"
#include "Circuits.h"
#include "Resampler.h"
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
        c.setSource(src, i == 0 ? amp : 0.0);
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
}

// V 0 -> 1 V at t = 0 into 1k / 1u: v(1 ms) = 1 - e^-1. At kUnitRate: at 96 kHz the step's half-sample offset
// alone is 0.2%.
TEST(test_circuit_rc_step)
{
    Circuit c;
    CHECK(c.load("V1 in 0 0\nR1 in out 1k\nC1 out 0 1u\n", kUnitRate), "load");
    c.reset();
    c.setSource(c.source("V1"), 1.0);
    for (int i = 0; i < (int)(0.001 * kUnitRate); ++i) c.step();
    CHECK_NEAR(c.v(c.node("out")), 1.0 - std::exp(-1.0), 0.001, "RC step at one tau");
    CHECK_NEAR(c.value("R1"), 1000.0, 1e-9, "value() reads a part");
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
        c.setSource(src, 1e-3 * std::sin(2 * kPi * 1000.0 * i / kSimRate));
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
        c.setSource(c.source("V1"), (i / 100) % 2 ? -6.0 : 6.0);
        c.step();
    }
    CHECK(c.capHits() == 0, "no Newton cap hits (" + std::to_string(c.capHits()) + ")");
    CHECK(std::isfinite(c.v(c.node("a"))) && std::fabs(c.v(c.node("a"))) < 1.0, "clipped below 1 V");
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
        c.setSource(c.source("N1"), 1.0, k == 0 ? 0.0 : 0.5);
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
    c.setSource(c.source("T1"), 0.0);
    c.step();
    CHECK_NEAR(c.v(c.node("t")), 0.0, 1e-9, "pulse reads 0 V on the next step");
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
