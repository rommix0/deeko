// Helpers shared by the test files: the null and the roll's structure.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

// 20 log10(max |opt - ref| / ref's peak); -inf when identical.
inline double nullDb(const std::vector<float>& opt, const std::vector<float>& ref)
{
    double diff = 0, peak = 0;
    for (size_t i = 0; i < ref.size(); ++i) {
        diff = std::max(diff, (double)std::fabs(opt[i] - ref[i]));
        peak = std::max(peak, (double)std::fabs(ref[i]));
    }
    return 20 * std::log10(diff / peak);
}

// A roll's structure: hits (upward crossings of half the peak by the 1 ms moving maximum of |x|, 5 ms hold-off), the
// mean hit period (ms) and the peak.
struct RollStats { int hits = 0; double period = 0, peak = 0; };
inline RollStats rollStats(const std::vector<float>& x, double sr = 48000)
{
    RollStats s;
    for (float v : x) s.peak = std::max(s.peak, (double)std::fabs(v));
    const size_t w = (size_t)std::lround(sr / 1000);
    long long first = -1, last = -1, hold = 0;
    bool above = false;
    for (size_t i = w; i < x.size(); ++i) {
        double env = 0;
        for (size_t k = i - w; k < i; ++k) env = std::max(env, (double)std::fabs(x[k]));
        const bool now = env > 0.5 * s.peak;
        if (now && !above && (long long)i >= hold) {
            ++s.hits;
            if (first < 0) first = (long long)i;
            last = (long long)i;
            hold = (long long)i + 5 * (long long)w;
        }
        above = now;
    }
    s.period = s.hits > 1 ? double(last - first) / (s.hits - 1) / (sr / 1000) : 0;
    return s;
}
