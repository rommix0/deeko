// Host sync tests: the DAW's transport as CK edges. 48 kHz, 120 BPM unless noted: a sixteenth is 6000 samples.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <vector>

#include "harness.h"
#include "HostSync.h"
#include "Machine.h"
#include "test_util.h"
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
    ClockEdge buf[16];
    // The block starts 0.1 ppq (2400 samples) before the loop end; sixteenth 16 is the wrap itself.
    HostSync h2; h2.setSampleRate(kSr);
    const int k = h2.process(6000, { true, true, 3.9, 120.0, true, 0.0, 4.0 }, 16, kLow, buf, 16);
    int falls = 0;
    for (int i = 0; i < k; ++i)
        if (buf[i].kind == ClockEdge::Fall) {
            ++falls;
            CHECK(buf[i].step == 0 && buf[i].offset == 2400, "step 0 at the wrap offset");
        }
    CHECK(falls == 1, "one fall in the block");
    // The sixteenth before the wrap (n = 15, at 3.75) fires in the block that precedes it.
    HostSync h3; h3.setSampleRate(kSr);
    const int k3 = h3.process(3000, { true, true, 3.7, 120.0, true, 0.0, 4.0 }, 16, kLow, buf, 16); // 3.75 is 1200 samples in
    bool saw15 = false;
    for (int i = 0; i < k3; ++i) if (buf[i].kind == ClockEdge::Fall && buf[i].step == 15 && buf[i].offset == 1200) saw15 = true;
    CHECK(saw15, "sixteenth 15 before the wrap");
    // The host's position already wrapped at the next block: step 0 at once.
    HostSync h4; h4.setSampleRate(kSr);
    h4.process(6000, { true, true, 3.7, 120.0, true, 0.0, 4.0 }, 16, kLow, buf, 16);
    const int k4 = h4.process(6000, { true, true, 0.0, 120.0, true, 0.0, 4.0 }, 16, kLow, buf, 16);
    CHECK(k4 >= 1 && buf[0].kind == ClockEdge::Fall && buf[0].step == 0 && buf[0].offset == 0, "wrapped host position: step 0 at once");
}

// A DAW that cuts its block at the loop end (so every wrap is on a block boundary, with no wrap for HostSync to see)
// and gives positions a little off, either way: every pass plays steps 0-15 once each, on time. Before the fix a
// position a hair past the loop start skipped step 0 (about one pass in four), and a hair before it played it twice.
TEST(hs_loop_split_position_off)
{
    for (const bool pts : { true, false }) {
        HostSync hs; hs.setSampleRate(kSr);
        ClockEdge buf[64];
        uint32_t r = 12345;
        const auto rnd = [&r] { r = r * 1664525u + 1013904223u; return (double)(r >> 8) / 16777216.0; }; // [0, 1)
        const double pps = 120.0 / 60.0 / kSr;
        double ppq = 0.0;
        long long t = 0;
        std::vector<long long> passStart { 0 };
        std::vector<Ev> falls;
        for (int pass = 0; pass < 40;) {
            int n = 64 + (int)(rnd() * 960);
            if (ppq + n * pps > 4.0) n = std::max(1, (int)std::ceil((4.0 - ppq) / pps - 1e-9));
            const double off = (rnd() * 2.0 - 1.0) * 1e-4;    // a quarter note's ten-thousandth, about 2.4 samples
            const int k = hs.process(n, { true, true, ppq + off, 120.0, pts, 0.0, 4.0 }, 16, kLow, buf, 64);
            for (int j = 0; j < k; ++j)
                if (buf[j].kind == ClockEdge::Fall) falls.push_back({ t + buf[j].offset, ClockEdge::Fall, buf[j].step });
            t += n;
            ppq += n * pps;
            if (ppq >= 4.0 - 1e-12) { ppq -= 4.0; passStart.push_back(t); ++pass; }
        }
        const std::string what = pts ? "loop points: " : "no loop points: ";
        CHECK(falls.size() == 40 * 16, what + "16 falls a pass, got " + std::to_string(falls.size()));
        for (size_t i = 0; i < falls.size(); ++i) {
            CHECK(falls[i].step == (int)(i % 16), what + "step order at fall " + std::to_string(i));
            CHECK(std::llabs(falls[i].t - passStart[i / 16] - (long long)(i % 16) * 6000) <= 4, what + "on time at fall " + std::to_string(i));
            if (falls[i].step != (int)(i % 16)) break;
        }
    }
}

TEST(hs_loop_not_a_bar)
{
    HostSync hs; hs.setSampleRate(kSr);
    ClockEdge buf[16];
    // Loop 0-3 ppq: the block starts 0.1 ppq (2400 samples) before the loop end; sixteenth 12 would be step 12 without the wrap.
    const int k = hs.process(6000, { true, true, 2.9, 120.0, true, 0.0, 3.0 }, 16, kLow, buf, 16);
    int hit = 0;
    for (int i = 0; i < k; ++i) if (buf[i].kind == ClockEdge::Fall && buf[i].offset >= 2400) { ++hit; CHECK(buf[i].offset == 2400 && buf[i].step == 0, "step 0 at the wrap"); }
    CHECK(hit == 1, "one fall at the wrap");
}

TEST(hs_one_sixteenth_loop)
{
    HostSync hs; hs.setSampleRate(kSr);
    ClockEdge buf[16];
    // Loop 0-0.25 ppq; blocks of exactly one sixteenth: the wrap lands on the block boundary, every step still plays.
    for (int b = 0; b < 6; ++b) {
        const int k = hs.process(6000, { true, true, 0.0, 120.0, true, 0.0, 0.25 }, 16, kLow, buf, 16);
        int falls = 0;
        for (int i = 0; i < k; ++i) if (buf[i].kind == ClockEdge::Fall) { ++falls; CHECK(buf[i].offset == 0 && buf[i].step == 0, "step 0 on the block start"); }
        CHECK(falls == 1, "a fall every block");
    }
}

TEST(hs_backward_jump_once)
{
    HostSync hs; hs.setSampleRate(kSr);
    ClockEdge buf[16];
    int k = hs.process(512, ht(1.0), 16, kLow, buf, 16); // sixteenth 4 fires at 0
    int falls = 0;
    for (int i = 0; i < k; ++i) if (buf[i].kind == ClockEdge::Fall) ++falls;
    CHECK(falls == 1, "sixteenth 4 fires");
    k = hs.process(6000, ht(0.8), 16, kLow, buf, 16);    // a jump back past it: 4 is 4800 samples in, but it was played
    for (int i = 0; i < k; ++i) CHECK(buf[i].kind != ClockEdge::Fall, "a jump never plays a step twice");
}

TEST(hs_restart_same_spot)
{
    HostSync hs; hs.setSampleRate(kSr);
    ClockEdge buf[16];
    hs.process(512, ht(0.0), 16, kLow, buf, 16);
    hs.process(512, ht(0.0, 120.0, false), 16, kLow, buf, 16);
    const int k = hs.process(512, ht(0.0), 16, kLow, buf, 16);
    bool ok = false;
    for (int i = 0; i < k; ++i) if (buf[i].kind == ClockEdge::Fall && buf[i].offset == 0 && buf[i].step == 0) ok = true;
    CHECK(ok, "stop then start at the same sixteenth plays it");
}

TEST(hs_host_faster_than_bpm)
{
    HostSync hs; hs.setSampleRate(kSr);
    ClockEdge buf[16];
    // The host's ppq runs 1% faster than block x tempo: the Falls follow the host's ppq.
    std::vector<Ev> ev;
    double ppq = 0.0;
    long long t = 0;
    for (int b = 0; b < 200; ++b) {
        const int k = hs.process(512, ht(ppq), 16, kLow, buf, 16);
        for (int j = 0; j < k; ++j) if (buf[j].kind == ClockEdge::Fall) ev.push_back({ t + buf[j].offset, buf[j].kind, buf[j].step });
        t += 512; ppq += 512 * 2.0 / 48000.0 * 1.01;
    }
    CHECK(ev.size() > 16, "enough falls");
    for (size_t i = 0; i < ev.size(); ++i) CHECK(std::llabs(ev[i].t - (long long)std::llround(i * 6000 / 1.01)) <= 8, "on the host's grid (offsets inside a block use the stated tempo)");
}

TEST(hs_jitter_on_block_boundary)
{
    for (double d : { -0.4, 0.4 }) {
        HostSync hs; hs.setSampleRate(kSr);
        const auto ev = run(hs, 0.0, 120000, { 500 }, 16, [d](int i) { return i ? d : 0.0; }); // 6000 is a block boundary
        const auto falls = only(ev, ClockEdge::Fall);
        CHECK(falls.size() == 20, "twenty sixteenths");
        for (size_t i = 0; i < falls.size(); ++i) {
            CHECK(falls[i].step == (int)(i % 16), "in order, none doubled or skipped");
            CHECK(std::llabs(falls[i].t - (long long)i * 6000) <= 2, "near the grid");
        }
    }
}

TEST(hs_bad_host_values)
{
    ClockEdge buf[16];
    const double nan = std::nan(""), inf = HUGE_VAL;
    // bpm 0 on a valid host that says it stopped: Stop.
    HostSync a; a.setSampleRate(kSr);
    a.process(512, ht(0.0), 16, kLow, buf, 16);
    int k = a.process(512, { true, false, 0.0, 0.0, false, 0.0, 0.0 }, 16, kLow, buf, 16);
    CHECK(k == 1 && buf[0].kind == ClockEdge::Stop, "bpm 0 and playing=false stops");
    // Non-finite values are not a valid host: carry on from the last position at the last tempo, no crash.
    const HostTime bad[] = { { true, true, nan, 120.0, false, 0.0, 0.0 }, { true, true, 0.0, nan, false, 0.0, 0.0 },
                             { true, true, inf, 120.0, false, 0.0, 0.0 }, { true, true, 0.0, inf, false, 0.0, 0.0 },
                             { true, true, 0.5, 120.0, true, nan, inf } }; // the last: a usable position, loop points ignored
    for (const HostTime& h : bad) {
        const bool usable = std::isfinite(h.ppq) && std::isfinite(h.bpm);
        HostSync s; s.setSampleRate(kSr);
        std::vector<int> steps;
        double ppq = 0.0;
        for (int b = 0; b < 4; ++b) {
            k = s.process(6000, b == 2 ? h : ht(ppq), 16, kLow, buf, 16);
            CHECK(s.driving() == (b != 2 || usable), "driving follows validity");
            for (int j = 0; j < k; ++j) if (buf[j].kind == ClockEdge::Fall) steps.push_back(buf[j].step);
            ppq += 0.25;
        }
        CHECK(steps.size() == 4 && steps[0] == 0 && steps[1] == 1 && steps[2] == 2 && steps[3] == 3, "the steps carry on");
    }
    // Not playing and non-finite at the start: nothing.
    HostSync c; c.setSampleRate(kSr);
    CHECK(c.process(512, { true, true, nan, 120.0, false, 0.0, 0.0 }, 16, kLow, buf, 16) == 0, "nothing before play");
}

TEST(hs_jump)
{
    HostSync hs; hs.setSampleRate(kSr);
    ClockEdge buf[16];
    hs.process(512, ht(1.75), 16, kLow, buf, 16);   // step 7 (step 8 just played would not replay: hs_loop_split_position_off)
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
    double ppq = 0.0;
    for (int b = 0; b < 15; ++b) { // one sixteenth per block; sig 12 until sixteenth 13
        const int sig = (b < 13) ? 12 : 16;
        const int k = hs.process(6000, ht(ppq), sig, kLow, buf, 16);
        for (int j = 0; j < k; ++j) if (buf[j].kind == ClockEdge::Fall) steps.push_back(buf[j].step);
        ppq += 0.25;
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

// ---- The machine under each clock source (Task 5): External takes HostSync's edges, Held keeps the counter stopped ----

namespace {
// A machine at 48 kHz with a DAW in front of it: each block takes HostSync's edges for the DAW's position (lowFrac and
// setStepMs from the DAW's tempo, as the processor will), then the machine. Records the Falls and the triggers.
struct Host {
    std::unique_ptr<Machine> m = std::make_unique<Machine>();
    HostSync hs;
    double bpm = 120.0, ppq = 0.0;
    bool playing = true;
    int sig = 16;                     // the time signature HostSync counts in
    long long t = 0;
    std::vector<Ev> falls;
    std::vector<long long> fired;     // any voice
    std::vector<float> out;
    std::vector<ClockEdge> extra;     // edges added to the next block's (offset order kept by the caller)

    Host(const Controls& c, ClockSource s, double bpm0 = 120.0) : bpm(bpm0)
    {
        m->setControls(c);
        m->setClockSource(s);
        m->setStepMs(15000.0 / bpm);
        CHECK(m->prepare(kSr), "prepare");
        hs.setSampleRate(kSr);
    }
    void block(int n, const std::vector<PanelEvent>& ev = {})
    {
        ClockEdge ck[64];
        const double ms = 15000.0 / bpm;
        int k = 0;
        for (const ClockEdge& e : extra) ck[k++] = e;
        extra.clear();
        k += hs.process(n, ht(ppq, bpm, playing), sig, clockShape(rotationFor(ms)).lowFrac, ck + k, 64 - k);
        m->setStepMs(ms);
        for (int j = 0; j < k; ++j) if (ck[j].kind == ClockEdge::Fall) falls.push_back({ t + ck[j].offset, ck[j].kind, ck[j].step });
        out.resize((size_t)(t + n));
        m->process(out.data() + t, nullptr, n, ev.data(), (int)ev.size(), ck, k);
        int count = 0;
        const Fired* f = m->lastTriggers(count);
        for (int i = 0; i < count; ++i) fired.push_back(t + f[i].offset);
        t += n;
        if (playing) ppq += n * bpm / 60.0 / kSr;
    }
    void run(double secs, int n = 512)
    {
        for (const long long end = t + (long long)std::lround(secs * kSr); t < end;) block((int)std::min<long long>(n, end - t));
    }
    // Blocks of n until the last Fall is on `step` (CK low just after it), at most `secs`.
    void runToFall(int step, double secs = 4.0, int n = 64)
    {
        for (const long long end = t + (long long)std::lround(secs * kSr); t < end;) {
            const size_t before = falls.size();
            block(n);
            if (falls.size() > before && falls.back().step == step) return;
        }
        CHECK(false, "no Fall on step " + std::to_string(step));
    }
};

// Row r's cells at the given steps (pressed and released), as panel events at offset 0.
std::vector<PanelEvent> cells(int row, std::initializer_list<int> steps)
{
    std::vector<PanelEvent> ev;
    for (int s : steps) {
        ev.push_back({ 0, PanelEvent::Step, row, s, true });
        ev.push_back({ 0, PanelEvent::Step, row, s, false });
    }
    return ev;
}
std::initializer_list<int> kEvery = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

Controls oneVoice(Voice v, float speed)
{
    Controls c;
    c.speed = speed;
    for (float& l : c.level) l = 1;
    c.on[v] = true;
    return c;
}

PanelEvent hitAt(int offset, Voice v)
{
    PanelEvent e { offset, PanelEvent::Hit };
    e.voice = v;
    return e;
}

double peakOf(const std::vector<float>& x, size_t from = 0)
{
    double p = 0;
    for (size_t i = from; i < x.size(); ++i) p = std::max(p, (double)std::fabs(x[i]));
    return p;
}
} // namespace

// External: a step fires on each of the DAW's sixteenths, at the Fall's host sample. SPEED is far from 120 BPM's
// sixteenth, so a clock circuit still running would show.
TEST(test_external_steps_at_edges)
{
    Host h(oneVoice(BassDrum, 0.5f), ClockSource::External);
    h.playing = false;
    h.block(64, cells(0, kEvery));
    h.playing = true;
    h.run(2.0);
    std::printf("     falls %zu, triggers %zu\n", h.falls.size(), h.fired.size());
    CHECK(h.falls.size() == 16, "2 s at 120 BPM: 16 sixteenths");
    CHECK(h.fired.size() == h.falls.size(), "one trigger per Fall");
    for (size_t i = 0; i < std::min(h.falls.size(), h.fired.size()); ++i)
        CHECK(std::llabs(h.fired[i] - h.falls[i].t) <= 1, "trigger " + std::to_string(i) + " at its Fall: "
                                                             + std::to_string(h.fired[i]) + " vs " + std::to_string(h.falls[i].t));
}

// External: x16 -> x12 mid-bar, while CK is low on step 13 (BASS DRUM's row has step 1 only). The wired reset would jump the
// counter to step 0 at once and fire step 1 mid-sixteenth; HOST waits for the next sixteenth, 14 mod 12 = 2.
TEST(test_external_places_each_step)
{
    Controls c = oneVoice(BassDrum, 0.5f);
    Host h(c, ClockSource::External);
    h.playing = false;
    h.block(64, cells(0, { 0 }));
    h.playing = true;
    h.runToFall(13);
    CHECK(h.m->currentStep() == 13, "on step 13");
    const size_t firedBefore = h.fired.size(), fallsBefore = h.falls.size();
    c.timeSig = 12;
    h.m->setControls(c);
    h.sig = 12;
    h.block(64);
    CHECK(h.m->currentStep() == 13 && h.fired.size() == firedBefore, "no reset, no trigger before the next sixteenth");
    h.runToFall(2, 0.2);
    CHECK(h.falls.size() == fallsBefore + 1, "the very next sixteenth");
    CHECK(h.m->currentStep() == 2, "placed on the edge's step, got " + std::to_string(h.m->currentStep()));
    CHECK(h.fired.size() == firedBefore, "step 1's cell hasn't fired");
    h.runToFall(0, 2.0);
    CHECK(h.fired.size() == firedBefore + 1 && std::llabs(h.fired.back() - h.falls.back().t) <= 1,
          "step 1 fires on the x12 bar's first sixteenth");
}

// External: the ROLLING DRUM's ganged half follows the DAW's tempo. At a 164.21 ms sixteenth its hits over 4 s match
// INT's at SPEED 0.9046 (the same grid), while SPEED itself sits at 0.5 (its ganged half gives about 25). The roll's
// timer runs free from prepare(), and the count moves by 2 with its phase at the first step, so the DAW starts on the
// sample where INT's first step fired.
TEST(test_external_roll_follows_tempo)
{
    auto hits = [](Host& h) {
        CHECK(!h.fired.empty(), "the roll fires");
        if (h.fired.empty()) return -1;
        const auto from = h.out.begin() + h.fired[0];
        return rollStats(std::vector<float>(from, from + (long long)(4 * kSr)), kSr).hits;
    };
    std::vector<PanelEvent> ev = cells(RollingDrum, kEvery);
    ev.push_back({ 1, PanelEvent::Start });
    Host in(oneVoice(RollingDrum, 0.9046f), ClockSource::Internal);
    in.playing = false;
    in.block(64, ev);
    in.run(4.5);
    CHECK(!in.fired.empty() && in.fired[0] > 64, "INT's first step");
    if (in.fired.empty() || in.fired[0] <= 64) return;
    Host ex(oneVoice(RollingDrum, 0.5f), ClockSource::External, 15000.0 / 164.21);
    ex.playing = false;
    ex.block(64, cells(RollingDrum, kEvery));
    ex.block((int)in.fired[0] - 64);
    ex.playing = true;
    ex.run(4.5);
    const int a = hits(in), b = hits(ex);
    std::printf("     roll hits over 4 s: INT %d, External %d (first step at %lld and %lld)\n", a, b, in.fired[0],
                ex.fired.empty() ? -1LL : ex.fired[0]);
    CHECK(a > 10 && std::abs(a - b) <= 1, "hit counts within 1");
}

// External: a Fall whose step is outside the bar (a caller counting in another time signature) wraps into it, floor-mod.
// Under x9 the wired reset decodes QD and QA, so step 14 (1110) would play outside the bar.
TEST(test_external_fall_outside_bar_wraps)
{
    Controls c = oneVoice(BassDrum, 0.5f);
    c.timeSig = 9;
    Host h(c, ClockSource::External);
    std::vector<float> out(64);
    const auto fall = [&](int step) {
        const ClockEdge ck[] = { { 0, ClockEdge::Start }, { 1, ClockEdge::Fall, step } };
        h.m->process(out.data(), nullptr, 64, nullptr, 0, ck, 2);
        return h.m->currentStep();
    };
    CHECK(fall(14) == 5, "step 14 under x9 plays step 5, got " + std::to_string(h.m->currentStep()));
    CHECK(fall(-1) == 8, "step -1 plays step 8, got " + std::to_string(h.m->currentStep()));
    CHECK(fall(3) == 3, "a step inside the bar is kept");
}

// Held: the counter stays stopped (START does nothing, the DAW's edges neither), the grid still edits, a Hit sounds.
TEST(test_held_stops_counter)
{
    Host h(oneVoice(BassDrum, 0.9046f), ClockSource::Held);
    std::vector<PanelEvent> ev = cells(0, kEvery);
    ev.push_back({ 1, PanelEvent::Start });
    h.block(64, ev);
    h.run(1.0);
    CHECK(!h.m->running() && h.fired.empty(), "START ignored, nothing fires");
    CHECK(h.m->storedSteps(0) == 0xFFFF, "the grid edits");
    const size_t at = h.out.size();
    h.block(512, { hitAt(0, BassDrum) });
    h.run(0.3);
    CHECK(peakOf(h.out, at) > 0.01, "a Hit sounds");
}

// A Hit's pulse is lowFrac x step length: SPEED's under Internal and Held, and under External the DAW's sixteenth
// (lowFrac at rotationFor(stepMs)) once the DAW has set one. Each CYMBAL 1 hit (the voice that shows its gate most)
// nulls against Internal's at SPEED 0.90625 (a table row, so the External pulse comes from the same row). CK's low time
// hardly moves with SPEED (23-34 ms over the table): SPEED 0's is the furthest from the row's.
TEST(test_external_hit_length)
{
    auto render = [](float speed, ClockSource s, double stepMs) {
        auto m = std::make_unique<Machine>();
        m->setControls(oneVoice(Cymbal1, speed));
        CHECK(m->prepare(kSr), "prepare");
        m->setClockSource(s);
        m->setStepMs(stepMs);
        std::vector<float> out(24000);
        const PanelEvent hit = hitAt(100, Cymbal1);
        for (int pos = 0; pos < 24000; pos += 512) m->process(out.data() + pos, nullptr, std::min(512, 24000 - pos), &hit, pos == 0);
        return out;
    };
    const double rowMs = clockShape(0.90625).periodMs, slowMs = clockShape(0.0).periodMs;
    const std::vector<float> ref = render(0.90625f, ClockSource::Internal, 0);
    const double dHost = nullDb(render(0.0f, ClockSource::External, rowMs), ref);
    const double dUnset = nullDb(render(0.90625f, ClockSource::External, 0), ref);
    const double dHeld = nullDb(render(0.90625f, ClockSource::Held, slowMs), ref);
    const double dIntSpeed = nullDb(render(0.90625f, ClockSource::Internal, slowMs), ref);
    const double dSlow = nullDb(render(0.0f, ClockSource::Internal, 0), ref);
    std::printf("     vs Internal at the row: External %.1f, External unset %.1f, Held %.1f, Internal with stepMs %.1f, "
                "SPEED 0 %.1f dB\n", dHost, dUnset, dHeld, dIntSpeed, dSlow);
    CHECK(dHost <= -60, "External: the DAW's sixteenth sets the pulse");
    CHECK(dUnset <= -60, "External before the DAW sets a length: SPEED's");
    CHECK(dHeld <= -60 && dIntSpeed <= -60, "Held and Internal: SPEED's, whatever setStepMs says");
    CHECK(dSlow > -50, "SPEED 0's pulse length shows");
}

// External: a second Start while running (HostSync reset mid-play) changes nothing; after a switch of source the DAW's
// next Fall starts the counter; a Stop releases the step lines and CK, so a later Start doesn't fire step 1 before the
// DAW's first Fall; a re-prepare in the low half keeps the step.
TEST(test_external_start_stop)
{
    Host h(oneVoice(BassDrum, 0.5f), ClockSource::External);
    h.playing = false;
    h.block(64, cells(0, kEvery));
    h.playing = true;
    h.runToFall(5);
    size_t fired = h.fired.size();
    h.extra.push_back({ 0, ClockEdge::Start, -1 });
    h.block(64);
    CHECK(h.m->currentStep() == 5 && h.fired.size() == fired, "Start while running: same step, nothing fired");
    h.run(1.0);
    CHECK(h.fired.size() == h.falls.size(), "every sixteenth still fires");
    h.m->setClockSource(ClockSource::Held);
    h.m->setClockSource(ClockSource::External);  // stopped, as STOP; the DAW plays on with no new Start
    CHECK(!h.m->running(), "switching stops");
    fired = h.fired.size();
    h.run(0.5);
    CHECK(h.m->running() && h.fired.size() > fired, "the DAW's next sixteenth starts it again");

    h.runToFall(9);                              // CK low on step 9
    h.playing = false;
    h.block(64);                                 // Stop
    CHECK(!h.m->running() && h.m->stepLamps(0) == 0, "Stop: stopped, the step lines released");
    fired = h.fired.size();
    h.extra.push_back({ 0, ClockEdge::Start, -1 });
    h.block(64);                                 // a Start alone (the DAW's position is still between sixteenths)
    CHECK(h.m->running() && h.fired.size() == fired && h.m->stepLamps(0) == 0, "Start: nothing fires before a Fall");

    Host r(oneVoice(BassDrum, 0.5f), ClockSource::External);
    r.playing = false;
    r.block(64, cells(0, kEvery));
    r.playing = true;
    r.runToFall(3);
    CHECK(r.m->prepare(kSr), "re-prepare");
    r.hs.reset();
    r.block(64);
    CHECK(r.m->currentStep() == 3, "re-prepare keeps the step, got " + std::to_string(r.m->currentStep()));
    fired = r.fired.size();
    const size_t falls = r.falls.size();
    r.run(1.0);
    CHECK(r.fired.size() - fired == r.falls.size() - falls, "every sixteenth after it fires");
}
