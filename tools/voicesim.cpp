// voicesim: renders one voice's netlist alone, for voicecheck (compare / bands / tune) against the recordings.
//   voicesim <voice> <seconds> <out.wav> [name=value ...] [trim:<Name>=<pos 0-1> ...] [noise:...] [--speed R] [--gate-ms M] [--raw]
// voice: a netlist name (bassdrum block1 timbale1 block2 clave triangle charleston timbale2 snare cymbal2 cymbal1
// rollingdrum). name=value overrides a part (parseValue's units: 25e-3, 4.7k). trim:<Name>=pos sets a trimmer drawn as
// <Name>a / <Name>b: a = (1-pos)*R, b = pos*R, R the drawn a+b (pos clamped to
// 0.001..0.999 so neither half is 0 ohms). --speed: the SPEED rotation 0-1 (default 0.904572;
// reaches the Rolling Drum's RDW901 only). The trigger line is driven as Triggers would: 12 V while high, 0.05 V
// while low, selected throughout (VoiceBlock turns that into RTRIG's resistance), high from 10 ms for --gate-ms
// (default: the step line's high time at that SPEED, see kGateMs); a Noise block at its default level feeds the
// voices that use one. noise:level=<A RMS> sets its level, noise:<Part>=value overrides a part of noise.cir and
// noise:trim:<Name>=pos sets one of its trimmers (noise:trim:RT663=pos), as for the voice.
// Writes a 44.1 kHz mono 32-bit float WAV (through the engine's Resampler, latency removed): the voice's
// out + (RMIX / RMIX2) * out2, each with its rest level taken off (out2 reaches the mix through 100 k, out through its
// own RMIX, so the weight follows the netlist), normalised to -1 dBFS peak unless --raw (then volts). The output is
// silent up to the trigger edge (each level is taken off at the last sample before it), so a voice that free-runs
// before its trigger won't show it there.
// Prints `peak_volts capHits`. Exit 1 on bad arguments, an unknown voice, a voice with no netlist, a failed load or
// a failed write.
// Windows: build/Release/voicesim.exe; Linux: build/voicesim (or ~/deekobox-build/voicesim in the WSL build).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "Circuit.h"
#include "Circuits.h"
#include "Noise.h"
#include "Pots.h"
#include "Resampler.h"
#include "Voices.h"

using namespace deeko;

namespace {
// The step line's high time through Machine's Clock -> StepCounter -> StepMemory -> Triggers at SPEED 0.904572
// (one row set, its select pressed): the voice's trigger rising through 6 V to falling back through it, in sim
// samples at 96 kHz (3137 of them), measured 2026-12-01 with a throwaway program that ran Machine's own chain
// (Clock at SPEED 0.904572, StepCounter, StepMemory with one cell set, Triggers with pair 1's upper switch pressed)
// and timed BassDrum's trigger line through 6 V up and down. Not committed.
constexpr double kGateMs = 32.677;

int fail(const std::string& msg)
{
    std::fprintf(stderr, "voicesim: %s\n", msg.c_str());
    return 1;
}

bool number(const char* s, double& v)
{
    char* end = nullptr;
    v = std::strtod(s, &end);
    return end != s && *end == 0 && std::isfinite(v);
}

// The value token of the netlist line whose first token is `name` (name n1 n2 value).
bool partValue(const std::string& text, const std::string& name, double& v)
{
    size_t at = 0;
    while (at < text.size()) {
        size_t eol = text.find('\n', at);
        if (eol == std::string::npos) eol = text.size();
        const std::string line = text.substr(at, eol - at);
        at = eol + 1;
        size_t i = 0;
        std::string tok[4];
        for (std::string& t : tok) {
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
            while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') t += line[i++];
        }
        if (tok[0] == name && !tok[3].empty()) return parseValue(tok[3], v);
    }
    return false;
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
    if (argc < 4)
        return fail("usage: voicesim <voice> <seconds> <out.wav> [name=value ...] [trim:<Name>=<pos 0-1, clamped to 0.001..0.999>] [noise:level=A] [noise:<Part>=value] [noise:trim:<Name>=pos] [--speed R] [--gate-ms M] [--raw]");
    int vi = -1;
    for (int v = 0; v < kVoices; ++v) if (std::string(kNetlist[v]) == argv[1]) vi = v;
    if (vi < 0) return fail(std::string("unknown voice ") + argv[1]);
    double seconds = 0;
    if (!number(argv[2], seconds) || seconds <= 0 || seconds > 60) return fail("seconds must be a number in (0, 60]");
    const std::string text(circuitText(kNetlist[vi]));
    if (text.empty()) return fail(std::string("no netlist for ") + argv[1]);

    double speed = 0.904572, gateMs = kGateMs;
    bool raw = false;
    std::vector<PartOverride> ov, nov;
    double noiseLevel = kNoiseLevel;
    const std::string noiseText(circuitText("noise"));
    for (int i = 4; i < argc; ++i) {
        const std::string a = argv[i];
        double v = 0;
        if (a == "--raw") { raw = true; continue; }
        if (a == "--speed" || a == "--gate-ms") {
            if (i + 1 >= argc || !number(argv[++i], v)) return fail("missing or bad value after " + a);
            if (a == "--speed") { if (v < 0 || v > 1) return fail("--speed must be 0..1"); speed = v; }
            else { if (v <= 0) return fail("--gate-ms must be positive"); gateMs = v; }
            continue;
        }
        const size_t eq = a.find('=');
        if (eq == std::string::npos || eq == 0) return fail("unknown argument " + a);
        std::string name = a.substr(0, eq);
        if (!parseValue(a.substr(eq + 1), v)) return fail("bad value in " + a);
        const bool toNoise = name.rfind("noise:", 0) == 0;
        if (toNoise) name = name.substr(6);
        if (toNoise && name == "level") { if (v < 0) return fail("noise:level must be >= 0"); noiseLevel = v; continue; }
        const std::string& src = toNoise ? noiseText : text;
        std::vector<PartOverride>& dst = toNoise ? nov : ov;
        if (name.rfind("trim:", 0) == 0) {
            name = name.substr(5);
            double ra = 0, rb = 0;
            if (v < 0 || v > 1) return fail("trim position must be 0..1: " + a);
            v = std::clamp(v, 1e-3, 1 - 1e-3);
            if (!partValue(src, name + "a", ra) || !partValue(src, name + "b", rb))
                return fail("no trimmer " + name + "a / " + name + "b in " + (toNoise ? "noise" : argv[1]));
            dst.push_back({ name + "a", (1 - v) * (ra + rb) });
            dst.push_back({ name + "b", v * (ra + rb) });
        } else dst.push_back({ name, v });
    }

    VoiceBlock vb;
    std::string err;
    if (!vb.prepare(text, ov, &err)) return fail("load: " + err);
    vb.setSpeed(taperA(speed));
    Noise noise;
    if (vb.usesNoise()) {
        if (!noise.prepare(&err, 1, nov)) return fail("noise: " + err);
        noise.setLevel(noiseLevel);
    }

    double w2 = 0;  // out2's weight: RMIX / RMIX2 (0 without out2)
    if (vb.circuit().value("RMIX2") > 0) w2 = vb.circuit().value("RMIX") / vb.circuit().value("RMIX2");
    const int sr = 44100;
    Resampler rs;
    rs.prepare(sr);
    const long long on = std::llround(0.010 * kSimRate), off = on + std::llround(gateMs * 1e-3 * kSimRate);
    long long t = 0;
    double rest1 = 0, rest2 = 0;
    auto sample = [&]() {
        const double line = (t >= on && t < off) ? 12.0 : 0.05;  // the impedance rule lives in VoiceBlock
        vb.setTrigger(line, true);
        if (vb.usesNoise()) { noise.step(); vb.setNoise(noise.ac()); }
        vb.step();
        if (t < on) { rest1 = vb.out(); rest2 = vb.out2(); }  // silent up to the edge, then relative to its last level
        ++t;
        return (float)((vb.out() - rest1) + w2 * (vb.out2() - rest2));
    };
    const int lat = rs.latencyHost(), n = (int)std::llround(seconds * sr);
    std::vector<float> out;
    out.reserve((size_t)n);
    for (int i = 0; i < n + lat; ++i) {
        for (int k = rs.need(); k > 0; --k) rs.push(sample());
        const float y = rs.pop();
        if (i >= lat) out.push_back(y);
    }
    double peak = 0;
    for (float y : out) peak = std::max(peak, (double)std::fabs(y));
    if (!raw && peak > 0) {
        const float g = (float)(std::pow(10.0, -1.0 / 20) / peak);
        for (float& y : out) y *= g;
    }
    if (!writeWav(argv[3], out, sr)) return fail(std::string("can't write ") + argv[3]);
    std::printf("%.6g %lld\n", peak, vb.circuit().capHits());
    return 0;
}
