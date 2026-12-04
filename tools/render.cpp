// render: plays a step pattern through the whole machine and writes what it triggers.
//   render <pattern.txt> <seconds> <out.wav> [--speed R | --step-ms M] [--timesig N] [--level-A..F L] [--clicks]
// Pattern file: 6 lines, rows A-F, 16 characters each ('x' = set, '.' = clear), then optional lines
// `sel <pair 1-6> <a|b|ab>` (a = upper switch, b = lower); a pair without a sel line plays its upper voice.
// The cells are pressed (down, then up) at 10 ms and START at 0.3 s; row faders at full unless --level-<row> sets one
// (rotation 0..1). Writes a 44.1 kHz mono 32-bit float WAV: the machine's output; with --clicks also a 1 ms
// full-scale click at each fired voice. Prints one line per trigger, `time_s voice`, time from the start of the file.
// --step-ms: the SPEED whose clock period is M ms, by bisection on the clock alone (as engine_tests does).
// --set <voice>:<Part>=<value> (repeatable; voice as voicesim's, value in parseValue's units): overrides a part of
// that voice's netlist, and of noise.cir's mirrored load parts, for listening options. One noise voice's at a time.
// Exit 1 on bad arguments, a step outside the clock's range, a failed prepare or a failed write.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "Circuit.h"
#include "Circuits.h"
#include "Clock.h"
#include "Machine.h"

using namespace deeko;

// --set re-prepares a voice (and the noise line's load) inside a prepared Machine, whose blocks are private: an
// explicit instantiation may name private members, and this one hands their pointers out through friends. Tools only.
Voices Machine::* machineVoices();
Noise Machine::* machineNoise();
template <Voices Machine::* V, Noise Machine::* N> struct MachineParts {
    friend Voices Machine::* machineVoices() { return V; }
    friend Noise Machine::* machineNoise() { return N; }
};
template struct MachineParts<&Machine::voices, &Machine::noise>;

namespace {
const char* const kVoiceName[kVoices] = { "BassDrum", "Block1", "Timbal1", "Block2", "Clave", "Triangle",
                                          "Charleston", "Timbale2", "Snare", "Cymbal2", "Cymbal1", "RollingDrum" };

int fail(const std::string& msg)
{
    std::fprintf(stderr, "render: %s\n", msg.c_str());
    return 1;
}

// Mean CK period (ms) over 8 periods after 100 ms of settling; -1 if the clock doesn't run.
double clockPeriod(double rot)
{
    Clock k;
    k.setSpeed(rot);
    if (!k.prepare()) return -1;
    std::vector<double> rises;
    const long long settle = (long long)(0.1 * kSimRate), limit = (long long)(6.0 * kSimRate);
    for (long long n = 0; n < limit && rises.size() < 9; ++n)
        if (k.step() && k.ck() && n >= settle) rises.push_back(n - 1 + k.edgeFrac());
    return rises.size() < 9 ? -1 : (rises[8] - rises[0]) / 8 * 1e3 / kSimRate;
}

// The period falls as the speed rises; a stopped clock (-1) counts as too slow. false unless some rotation's
// period is within 0.005 ms of the target.
bool speedFor(double targetMs, float& rot, double& periodMs)
{
    double lo = 0, hi = 1;
    for (int i = 0; i < 40; ++i) {
        rot = (float)(0.5 * (lo + hi));
        periodMs = clockPeriod(rot);
        if (periodMs >= 0 && std::fabs(periodMs - targetMs) <= 0.005) return true;
        (periodMs < 0 || periodMs > targetMs ? lo : hi) = rot;
    }
    return false;
}

// The whole of s as a finite number.
bool number(const char* s, double& v)
{
    char* end = nullptr;
    v = std::strtod(s, &end);
    return end != s && *end == 0 && std::isfinite(v);
}

bool writeWav(const char* path, const std::vector<float>& x, int sr)
{
    std::ofstream f(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const uint32_t bytes = (uint32_t)x.size() * 4;
    f.write("RIFF", 4); u32(36 + bytes); f.write("WAVEfmt ", 8);
    u32(16); u16(3); u16(1); u32(sr); u32(sr * 4); u16(4); u16(32);
    f.write("data", 4); u32(bytes);
    f.write(reinterpret_cast<const char*>(x.data()), bytes);
    f.close();
    return !f.fail();
}
}

int main(int argc, char** argv)
{
    if (argc < 4) return fail("usage: render <pattern.txt> <seconds> <out.wav> [--speed R | --step-ms M] [--timesig N] [--level-A..F L] [--set voice:Part=value ...] [--clicks]");
    std::vector<PartOverride> ov[kVoices];
    bool clicksOn = false;
    for (int i = 4; i < argc; ++i)
        if (std::string(argv[i]) == "--clicks") {
            clicksOn = true;
            for (int j = i; j + 1 < argc; ++j) argv[j] = argv[j + 1];
            --argc;
            --i;
        }
    Controls c;
    for (float& l : c.rowLevel) l = 1;
    double stepMs = 0;
    bool speedSet = false;
    if ((argc - 4) % 2) return fail(std::string("missing value after ") + argv[argc - 1]);
    for (int i = 4; i + 1 < argc; i += 2) {
        const std::string opt = argv[i];
        double v = 0;
        if (opt == "--set") {
            const std::string a = argv[i + 1];
            const size_t colon = a.find(':'), eq = a.find('=');
            int vi = -1;
            for (int k = 0; k < kVoices && colon != std::string::npos; ++k) if (a.substr(0, colon) == kNetlist[k]) vi = k;
            if (vi < 0 || eq == std::string::npos || eq <= colon + 1 || !parseValue(a.substr(eq + 1), v))
                return fail("--set wants voice:Part=value: " + a);
            ov[vi].push_back({ a.substr(colon + 1, eq - colon - 1), v });
            continue;
        }
        if (!number(argv[i + 1], v)) return fail(opt + ": not a number: " + argv[i + 1]);
        if (opt == "--speed") {
            if (v < 0 || v > 1) return fail("--speed must be 0..1");
            c.speed = (float)v;
            speedSet = true;
        } else if (opt == "--step-ms") {
            if (v <= 0) return fail("--step-ms must be positive");
            stepMs = v;
        } else if (opt == "--timesig") {
            if (v != 16 && v != 15 && v != 12 && v != 10 && v != 9 && v != 6 && v != 5)
                return fail("--timesig must be one of 16 15 12 10 9 6 5");
            c.timeSig = (int)v;
        } else if (opt.size() == 9 && opt.compare(0, 8, "--level-") == 0 && opt[8] >= 'A' && opt[8] <= 'F') {
            if (v < 0 || v > 1) return fail(opt + " must be 0..1");
            c.rowLevel[opt[8] - 'A'] = (float)v;
        } else return fail("unknown option " + opt);
    }
    if (speedSet && stepMs > 0) return fail("give --speed or --step-ms, not both");
    double seconds = 0;
    if (!number(argv[2], seconds) || seconds <= 0 || seconds > 600) return fail("seconds must be a number in (0, 600]");

    std::ifstream in(argv[1]);
    if (!in) return fail(std::string("can't read ") + argv[1]);
    std::vector<std::string> rows;
    bool selSeen[6] {};
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (rows.size() < 6) {
            if (line.size() != 16 || line.find_first_not_of("x.") != std::string::npos)
                return fail("row " + std::string(1, char('A' + rows.size())) + ": 16 of 'x' or '.' expected: " + line);
            rows.push_back(line);
            continue;
        }
        std::istringstream s(line);
        std::string word, which;
        int pair = 0;
        if (!(s >> word >> pair >> which) || word != "sel" || pair < 1 || pair > 6 ||
            (which != "a" && which != "b" && which != "ab"))
            return fail("expected `sel <1-6> <a|b|ab>`: " + line);
        selSeen[pair - 1] = true;
        c.select[pair - 1][0] = which.find('a') != std::string::npos;
        c.select[pair - 1][1] = which.find('b') != std::string::npos;
    }
    if (rows.size() < 6) return fail("6 rows expected, got " + std::to_string(rows.size()));
    for (int p = 0; p < 6; ++p) if (!selSeen[p]) c.select[p][0] = true;

    if (stepMs > 0) {
        double got = 0;
        if (!speedFor(stepMs, c.speed, got)) {
            char msg[96];
            std::snprintf(msg, sizeof msg, "no SPEED gives %g ms (range %.1f..%.1f ms)", stepMs, clockPeriod(1), clockPeriod(0));
            return fail(msg);
        }
        std::fprintf(stderr, "render: SPEED %.6f gives %.4f ms a step\n", c.speed, got);
    }

    const int sr = 44100, block = 512;
    Machine m;
    m.setControls(c);
    std::string err;
    if (!m.prepare(sr, &err)) return fail("prepare: " + err);
    int noiseVoice = -1;
    for (int v = 0; v < kVoices; ++v) {
        if (ov[v].empty()) continue;
        VoiceBlock& b = (m.*machineVoices())[(Voice)v];
        if (!b.prepare(circuitText(kNetlist[v]), ov[v], &err)) return fail(std::string("--set ") + kNetlist[v] + ": " + err);
        if (!b.usesNoise()) continue;
        if (noiseVoice >= 0) return fail("--set: one noise voice's overrides at a time (noise.cir mirrors one)");
        noiseVoice = v;
        Noise& nz = m.*machineNoise();
        if (!nz.prepare(&err, 1, {}, kNetlist[v], ov[v])) return fail("--set noise: " + err);   // seed 1, as Machine's
        nz.setLevel(kNoiseLevel);
    }

    std::vector<PanelEvent> ev;
    const int press = (int)std::lround(0.01 * sr);
    for (int r = 0; r < 6; ++r)
        for (int k = 0; k < 16; ++k)
            if (rows[r][k] == 'x') {
                ev.push_back({ press, PanelEvent::Step, r, k, true });
                ev.push_back({ press, PanelEvent::Step, r, k, false });
            }
    ev.push_back({ (int)std::lround(0.3 * sr), PanelEvent::Start });

    const long long n = std::llround(seconds * sr);
    std::vector<float> out((size_t)n);
    std::vector<long long> clicks;
    std::vector<PanelEvent> local;
    size_t e = 0;
    for (long long pos = 0; pos < n; pos += block) {
        const int len = (int)std::min<long long>(block, n - pos);
        local.clear();
        for (; e < ev.size() && ev[e].offset < pos + len; ++e) {
            local.push_back(ev[e]);
            local.back().offset -= (int)pos;
        }
        m.process(out.data() + pos, len, local.data(), (int)local.size());
        int count = 0;
        const Fired* f = m.lastTriggers(count);
        for (int i = 0; i < count; ++i) {
            std::printf("%.6f %s\n", (double)(pos + f[i].offset) / sr, kVoiceName[f[i].voice]);
            clicks.push_back(pos + f[i].offset);
        }
    }
    if (clicksOn)
        for (long long at : clicks)
            std::fill(out.begin() + at, out.begin() + std::min<long long>(n, at + sr / 1000), 1.0f);
    if (!writeWav(argv[3], out, sr)) return fail(std::string("can't write ") + argv[3]);
    return 0;
}
