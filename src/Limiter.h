// Limiter: a look-ahead peak limiter for an output bus, so the outputs can be loud without clipping. It turns the gain
// down ahead of a peak, never bends the waveform: the try-out's soft clip made "overdriven white noise bursts" of the
// metals. Ceiling 0.89 (just under -1 dBFS), look-ahead 1.5 ms (its latency), release 100 ms.
// Gain: target t = min(1, ceiling / |x|); m = the least t over the look-ahead window; h = m averaged over the same
// window, so h <= t at the delayed sample it's applied to (every averaged window holds it); rises follow the release.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

class Limiter {
public:
    static constexpr float kCeiling = 0.89f;

    void prepare(double sr) // allocates; silent, gain 1
    {
        look = std::max(1, (int)std::lround(0.0015 * sr));
        win = look + 1;
        delay.assign((size_t)look, 0.0f);
        avg.assign((size_t)win, 1.0f);
        qv.assign((size_t)win, 1.0f);
        qi.assign((size_t)win, 0);
        reset();
        release = 1.0 - std::exp(-1.0 / (0.1 * sr));
    }
    void reset()
    {
        std::fill(delay.begin(), delay.end(), 0.0f);
        std::fill(avg.begin(), avg.end(), 1.0f);
        sum = win;
        qHead = qSize = 0;
        t = 0;
        gain = 1.0;
    }
    int latency() const { return look; }

    float process(float x)
    {
        const float a = std::abs(x);
        const float target = a > kCeiling ? kCeiling / a : 1.0f;
        // the least target over the last `win` samples (a monotonic queue in a ring)
        while (qSize > 0 && qv[(size_t)back()] >= target) --qSize;
        const int at = (qHead + qSize) % win;
        qv[(size_t)at] = target;
        qi[(size_t)at] = t;
        ++qSize;
        if (qi[(size_t)qHead] <= t - win) { qHead = (qHead + 1) % win; --qSize; }
        const float m = qv[(size_t)qHead];
        const int k = (int)(t % win);
        sum += (double)m - (double)avg[(size_t)k];
        avg[(size_t)k] = m;
        const double h = std::min(1.0, sum / win);
        gain = std::min(h, gain + (1.0 - gain) * release);
        float& d = delay[(size_t)(t % look)];
        const float y = (float)(d * gain);
        d = x;
        ++t;
        return y;
    }

private:
    int back() const { return (qHead + qSize - 1) % win; }
    int look = 1, win = 2, qHead = 0, qSize = 0;
    long long t = 0;
    double sum = 2.0, gain = 1.0, release = 0.0;
    std::vector<float> delay, avg, qv;
    std::vector<long long> qi;
};
