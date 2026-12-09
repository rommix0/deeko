// The noise generator (page 2, top right): Tr613's junction noise, amplified by Tr612 and Tr611.
#pragma once
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "Circuit.h"

namespace deeko {

// Unit-variance Gaussian samples: xorshift64* uniforms through Box-Muller. Seeded, repeatable, no allocation.
class GaussNoise {
public:
    void seed(uint64_t s)
    {
        s += 0x9E3779B97F4A7C15ull;            // splitmix64 first, so nearby seeds give unrelated streams
        s = (s ^ (s >> 30)) * 0xBF58476D1CE4E5B9ull;
        s = (s ^ (s >> 27)) * 0x94D049BB133111EBull;
        state = (s ^ (s >> 31)) | 1;           // xorshift needs a nonzero state
        haveSpare = false;
    }
    double next()
    {
        if (haveSpare) { haveSpare = false; return spare; }
        const double u1 = 1.0 - uniform(), u2 = uniform(); // u1 in (0, 1]
        const double r = std::sqrt(-2.0 * std::log(u1)), a = 6.283185307179586 * u2;
        spare = r * std::sin(a);
        haveSpare = true;
        return r * std::cos(a);
    }

private:
    double uniform()                           // [0, 1)
    {
        state ^= state >> 12; state ^= state << 25; state ^= state >> 27;
        return (double)((state * 0x2545F4914F6CDD1Dull) >> 11) * 0x1.0p-53;
    }
    uint64_t state = 1;
    double spare = 0;
    bool haveSpare = false;
};

// The junction's noise current Machine starts with (A RMS): piece 1's noise DC test value, kept. Task 7 set the noise
// line's level with the trimmer Rt663 (noise.cir) instead.
constexpr double kNoiseLevel = 1e-8;

// noise.cir's load parts and where each one's value lives: the voice's netlist and its part there.
struct NoiseLoad { const char* load; const char* voice; const char* part; };
constexpr NoiseLoad kNoiseLoads[] = {
    { "C620", "charleston", "C620" }, { "R368", "charleston", "R368" }, { "C619", "charleston", "C619" }, { "R637", "charleston", "R637a" },
    { "C625", "snare", "C625" }, { "R645", "snare", "R645" }, { "C624", "snare", "C624" }, { "Rt644", "snare", "Rt644a" },
    { "C635", "cymbal1", "C635" }, { "R663", "cymbal1", "R663" }, { "C634", "cymbal1", "C634" }, { "Rt644b", "cymbal1", "Rt644a" },
    { "C671", "cymbal2", "C671" }, { "R730", "cymbal2", "R730" }, { "C670", "cymbal2", "C670" }, { "R731", "cymbal2", "R731a" },
    { "C675", "rollingdrum", "C675" }, { "R737", "rollingdrum", "R737" }, { "C674", "rollingdrum", "C674" }, { "Rt737", "rollingdrum", "Rt737a" },
};

class Noise {
public:
    // Loads circuits/noise.cir at kSimRate. Its load parts (the "; load:" lines: each noise voice's input path) take
    // their values from the voices' netlists (kNoiseLoads), so noise.cir's copies aren't authoritative; voiceOv, overrides
    // of the voice named `voice` (voicesim's), reach its mirrored parts too. ov: overrides of noise.cir's parts, last.
    // Allocates. false if it doesn't load, a mirrored part is missing, or its DC point doesn't converge.
    bool prepare(std::string* err = nullptr, uint64_t seed = 1, const std::vector<PartOverride>& ov = {},
                 std::string_view voice = {}, const std::vector<PartOverride>& voiceOv = {});
    // noise.cir's load values as overrides, read through kNoiseLoads (voice, voiceOv: as prepare). false, err naming
    // the part, if one is missing. Allocates.
    static bool loadValues(std::vector<PartOverride>& out, std::string* err = nullptr, std::string_view voice = {},
                           const std::vector<PartOverride>& voiceOv = {});
    void setLevel(double amps) { level = amps; } // RMS of the junction's noise current (a tuning value)
    void step();                               // one sample
    double volts() const { return c.v(out); }  // Rt663's wiper: the noise line to the voices
    // The noise line less its DC point (prepare's): what VoiceBlock::setNoise takes, as the voices' coupling caps block
    // the DC and their DC points are solved with VNOISE at 0.
    double ac() const { return c.v(out) - rest; }
    const Circuit& circuit() const { return c; }
    Circuit& circuit() { return c; }               // Machine::setReference

private:
    Circuit c;
    GaussNoise gen;
    int src = -1, out = -1;
    double level = 0, rest = 0;
};

} // namespace deeko
