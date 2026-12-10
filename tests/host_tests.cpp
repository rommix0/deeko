// Host sync tests: the DAW's transport as CK edges. 48 kHz, 120 BPM unless noted: a sixteenth is 6000 samples.
#include <cmath>
#include <vector>

#include "harness.h"
#include "HostSync.h"
using namespace deeko;

namespace {
struct Ev { long long t; ClockEdge::Kind kind; int step; };
constexpr double kSr = 48000.0, kLow = 0.25;

HostTime ht(double ppq, double bpm = 120.0, bool playing = true)
{
    return { true, playing, ppq, bpm, false, 0.0, 0.0 };
}

// Runs blocks (sizes cycle through `sizes`) from ppq0 until `total` samples; the host's ppq advances by block x tempo plus jitter(i).
template <class Jit>
std::vector<Ev> run(HostSync& hs, double ppq0, long long total, const std::vector<int>& sizes, int sig, Jit jit, double bpm = 120.0)
{
    std::vector<Ev> ev;
    ClockEdge buf[64];
    long long t = 0;
    double ppq = ppq0;
    for (size_t i = 0; t < total; ++i) {
        const int n = sizes[i % sizes.size()];
        const int k = hs.process(n, ht(ppq + jit((int)i) * bpm / 60.0 / kSr, bpm), sig, kLow, buf, 64);
        for (int j = 0; j < k; ++j) if (t + buf[j].offset < total) ev.push_back({ t + buf[j].offset, buf[j].kind, buf[j].step });
        t += n;
        ppq += n * bpm / 60.0 / kSr;
    }
    return ev;
}

std::vector<Ev> only(const std::vector<Ev>& v, ClockEdge::Kind k)
{
    std::vector<Ev> r;
    for (auto& e : v) if (e.kind == k) r.push_back(e);
    return r;
}

void checkGrid(const std::vector<Ev>& ev, long long total, const char* what)
{
    const auto falls = only(ev, ClockEdge::Fall), rises = only(ev, ClockEdge::Rise);
    const int want = (int)((total + 5999) / 6000);
    CHECK((int)falls.size() == want, std::string(what) + ": fall count");
    for (size_t i = 0; i < falls.size(); ++i) {
        CHECK(std::llabs(falls[i].t - (long long)i * 6000) <= 1, std::string(what) + ": fall time");
        CHECK(falls[i].step == (int)(i % 16), std::string(what) + ": step");
    }
    for (size_t i = 0; i < rises.size(); ++i)
        CHECK(std::llabs(rises[i].t - ((long long)i * 6000 + 1500)) <= 1, std::string(what) + ": rise time");
    // Rises that fit before `total` are all there.
    int expectRises = 0;
    for (long long i = 0; i * 6000 + 1500 < total; ++i) ++expectRises;
    CHECK((int)rises.size() == expectRises, std::string(what) + ": rise count");
}
auto noJit = [](int) { return 0.0; };
} // namespace

TEST(hs_edges_on_the_grid)
{
    HostSync hs; hs.setSampleRate(kSr);
    checkGrid(run(hs, 0.0, 60000, { 512 }, 16, noJit), 60000, "grid");
    CHECK(hs.driving(), "driving");
    CHECK_NEAR(hs.stepMs(), 125.0, 1e-9, "step ms");
}

TEST(hs_uneven_blocks)
{
    HostSync hs; hs.setSampleRate(kSr);
    checkGrid(run(hs, 0.0, 60000, { 1, 37, 512, 1023 }, 16, noJit), 60000, "uneven");
}

TEST(hs_jitter_no_double)
{
    HostSync hs; hs.setSampleRate(kSr);
    auto jit = [](int i) { return (i % 2 ? 0.4 : -0.4); };
    const auto ev = run(hs, 0.0, 120000, { 512 }, 16, jit);
    const auto falls = only(ev, ClockEdge::Fall);
    CHECK((int)falls.size() == 20, "twenty sixteenths, none doubled or skipped");
    for (size_t i = 0; i < falls.size(); ++i) {
        CHECK(falls[i].step == (int)(i % 16), "step in order");
        CHECK(std::llabs(falls[i].t - (long long)i * 6000) <= 2, "near the grid");
    }
}

TEST(hs_loop_wrap)
{
    HostSync hs; hs.setSampleRate(kSr);
    ClockEdge buf[16];
    // The block starts 0.1 ppq (2400 samples) before the loop end.
    HostSync h2; h2.setSampleRate(kSr);
    HostTime t = { true, true, 3.9, 120.0, true, 0.0, 4.0 };
    const int k = h2.process(6000, t, 16, kLow, buf, 16); // 0.1 ppq = 2400 samples to the wrap; sixteenth 16 is the wrap itself
    int falls = 0;
    for (int i = 0; i < k; ++i)
        if (buf[i].kind == ClockEdge::Fall) {
            ++falls;
            CHECK(buf[i].step == 0 && buf[i].offset == 2400, "step 0 at the wrap offset");
        }
    CHECK(falls == 1, "one fall in the block");
    // The sixteenth before the wrap (n = 15, at 3.75) fires in the block that precedes it.
    HostSync h3; h3.setSampleRate(kSr);
    HostTime u = { true, true, 3.7, 120.0, true, 0.0, 4.0 };
    const int k3 = h3.process(3000, u, 16, kLow, buf, 16); // 3.75 is 1200 samples in; the wrap is at 7200, past the block
    bool saw15 = false;
    for (int i = 0; i < k3; ++i) if (buf[i].kind == ClockEdge::Fall && buf[i].step == 15 && buf[i].offset == 1200) saw15 = true;
    CHECK(saw15, "sixteenth 15 before the wrap");
    // And it isn't repeated at the next block (continuous from 3.7 + 3000 samples).
    HostSync h4; h4.setSampleRate(kSr);
    h4.process(6000, { true, true, 3.7, 120.0, true, 0.0, 4.0 }, 16, kLow, buf, 16);
    const int k4 = h4.process(6000, { true, true, 0.0, 120.0, true, 0.0, 4.0 }, 16, kLow, buf, 16);
    CHECK(k4 >= 1 && buf[0].kind == ClockEdge::Fall && buf[0].step == 0 && buf[0].offset == 0, "wrapped host position: step 0 at once");
}

TEST(hs_jump)
{
    HostSync hs; hs.setSampleRate(kSr);
    ClockEdge buf[16];
    hs.process(512, ht(2.0), 16, kLow, buf, 16);
    const int k = hs.process(6000, ht(10.0), 16, kLow, buf, 16);
    int fall = -1;
    for (int i = 0; i < k; ++i) if (buf[i].kind == ClockEdge::Fall && fall < 0) fall = i;
    CHECK(fall >= 0 && buf[fall].offset == 0 && buf[fall].step == 8, "sixteenth 40 = step 8");
    CHECK(fall <= 1 && (fall == 0 || buf[0].kind == ClockEdge::Rise), "only the old Rise comes before it");
}

TEST(hs_time_signature)
{
    HostSync hs; hs.setSampleRate(kSr);
    ClockEdge buf[16];
    std::vector<int> steps;
    long long t = 0;
    double ppq = 0.0;
    for (int b = 0; b < 15; ++b) { // one sixteenth per block; sig 12 until sixteenth 13
        const int sig = (b < 13) ? 12 : 16;
        const int k = hs.process(6000, ht(ppq), sig, kLow, buf, 16);
        for (int j = 0; j < k; ++j) if (buf[j].kind == ClockEdge::Fall) steps.push_back(buf[j].step);
        ppq += 0.25; t += 6000;
    }
    CHECK(steps.size() == 15, "fifteen falls");
    if (steps.size() == 15) {
        CHECK(steps[11] == 11 && steps[12] == 0, "sixteenth 12 is step 0 at sig 12");
        CHECK(steps[13] == 13, "sixteenth 13 at sig 16 is step 13");
    }
}

TEST(hs_negative_position)
{
    HostSync hs; hs.setSampleRate(kSr);
    ClockEdge buf[16];
    const int k = hs.process(6000, ht(-1.0), 16, kLow, buf, 16);
    bool ok = false;
    for (int i = 0; i < k; ++i) if (buf[i].kind == ClockEdge::Fall && buf[i].offset == 0 && buf[i].step == 12) ok = true;
    CHECK(ok, "sixteenth -4 is step 12");
}

TEST(hs_start_stop)
{
    HostSync hs; hs.setSampleRate(kSr);
    ClockEdge buf[16];
    CHECK(hs.process(512, ht(0.0, 120.0, false), 16, kLow, buf, 16) == 0, "stopped: nothing");
    int k = hs.process(512, ht(0.0), 16, kLow, buf, 16);
    CHECK(k >= 2 && buf[0].kind == ClockEdge::Start && buf[0].offset == 0 && buf[1].kind == ClockEdge::Fall && buf[1].offset == 0,
          "Start, then the first Fall");
    k = hs.process(512, ht(512 * 2.0 / 48000.0), 16, kLow, buf, 16);
    k = hs.process(512, ht(0.0, 120.0, false), 16, kLow, buf, 16);
    CHECK(k == 1 && buf[0].kind == ClockEdge::Stop, "Stop");
}

TEST(hs_lost_position)
{
    HostSync hs; hs.setSampleRate(kSr);
    ClockEdge buf[64];
    std::vector<Ev> ev;
    long long t = 0;
    double ppq = 0.0;
    const double adv = 4000 * 2.0 / 48000.0;
    for (int b = 0; b < 8; ++b) {
        const bool valid = b < 3 || b >= 5;
        HostTime h = valid ? ht(ppq) : HostTime { false, false, 0.0, 0.0, false, 0.0, 0.0 };
        const int k = hs.process(4000, h, 16, kLow, buf, 64);
        CHECK(hs.driving() == valid, "driving follows validity");
        for (int j = 0; j < k; ++j) ev.push_back({ t + buf[j].offset, buf[j].kind, buf[j].step });
        t += 4000; ppq += adv;
    }
    const auto falls = only(ev, ClockEdge::Fall);
    CHECK(falls.size() == 6, "32000 samples = 6 sixteenths (0..5)");
    for (size_t i = 0; i < falls.size(); ++i) {
        CHECK(falls[i].step == (int)i, "no skip, no double");
        CHECK(std::llabs(falls[i].t - (long long)i * 6000) <= 1, "on the grid through the gap");
    }
}

TEST(hs_tempo_change)
{
    HostSync hs; hs.setSampleRate(kSr);
    ClockEdge buf[16];
    // 120 BPM: a block of 6000 samples from ppq 0 ends at 0.25 ppq (sixteenth 1); the next block runs at 90 BPM.
    hs.process(6000, ht(0.0), 16, kLow, buf, 16);
    // 90 BPM: a sixteenth is 8000 samples. Sixteenth 1 is on the block start, sixteenth 2 at 8000.
    const int k = hs.process(9000, ht(0.25, 90.0), 16, kLow, buf, 16);
    std::vector<int> offs;
    for (int i = 0; i < k; ++i) if (buf[i].kind == ClockEdge::Fall) offs.push_back(buf[i].offset);
    CHECK(offs.size() == 2 && offs[0] == 0 && offs[1] == 8000, "falls follow the new sixteenth");
    CHECK_NEAR(hs.stepMs(), 166.6666667, 1e-6, "step ms follows");
}
