#include "HostSync.h"

#include <algorithm>
#include <cmath>

namespace deeko {

constexpr double kCatch = 0.125; // of a sixteenth: how late after a jump a sixteenth still plays (15 ms at 120 BPM)

void HostSync::reset()
{
    playing_ = cont_ = driving_ = pend_ = haveLast_ = repeatOk_ = false;
    expected_ = 0.0;
}

int HostSync::flushRise(int limit, ClockEdge* out, int k, int maxOut)
{
    if (!pend_ || k >= maxOut) return k;
    const int off = std::max(0, (int)std::ceil(riseAt_ - (double)now_ - 1e-6));
    if (off >= limit) return k;
    out[k++] = { off, ClockEdge::Rise, -1 };
    pend_ = false;
    return k;
}

int HostSync::segment(int n, int base, double p0, double pps, int timeSig, double lowFrac,
                      ClockEdge* out, int k, int maxOut)
{
    if (n <= 0) return k;
    const bool allowRepeat = repeatOk_; // set by a loop wrap
    repeatOk_ = false;
    const bool cont = cont_ && std::fabs(p0 - expected_) < 0.125;
    if (!cont) {
        nextN_ = (long long)std::ceil(p0 * 4.0 - 1e-6);
        // A DAW's position is never exact: a jump that lands just past a sixteenth (a loop's start, reported a hair
        // late after the DAW cut its block at the loop end) still plays that sixteenth, at once.
        if (p0 * 4.0 - (double)(nextN_ - 1) < kCatch) --nextN_;
        if (pend_) riseAt_ = std::min(riseAt_, (double)(now_ + base)); // a jump: CK is high before the new fall
    }
    const double len = 0.25 / pps; // samples per sixteenth
    const int sig = std::max(1, timeSig);
    for (;;) {
        const double q = (double)nextN_ * 0.25;
        const int s = std::max(0, (int)std::ceil((q - p0) / pps - 1e-6));
        if (s >= n) break;
        const int f = base + s;
        k = flushRise(f + 1, out, k, maxOut); // a Rise at or before this Fall comes first
        if (k >= maxOut) return k;            // out of room: the rest of the block is dropped (see HostSync.h)
        const int step = (int)(((nextN_ % sig) + sig) % sig);
        const double at = (double)(now_ + f);
        // A jump never replays a step: the same sixteenth, or (a loop's end reached a hair early, then its start) the
        // same step less than kCatch of a sixteenth ago.
        // (lastStep_ outlives reset() and Start: a re-prepare mid-play mustn't replay the step it just played.)
        if (!cont && ((haveLast_ && !allowRepeat && nextN_ == lastN_) || (lastStep_ >= 0 && step == lastStep_ && at - lastAt_ < kCatch * len))) {
            ++nextN_;
            continue;
        }
        out[k++] = { f, ClockEdge::Fall, step };
        lastStep_ = step;
        lastAt_ = at;
        lastN_ = nextN_++;
        haveLast_ = true;
        const double lf = std::clamp(lowFrac, 0.0, 0.99);
        riseAt_ = (double)(now_ + base) + (q - p0) / pps + lf * len;
        pend_ = true;
    }
    k = flushRise(base + n, out, k, maxOut);
    expected_ = p0 + n * pps;
    cont_ = true;
    return k;
}

int HostSync::process(int n, const HostTime& hIn, int timeSig, double lowFrac, ClockEdge* out, int maxOut)
{
    int k = 0;
    HostTime h = hIn;
    driving_ = h.valid && std::isfinite(h.ppq) && std::isfinite(h.bpm) && h.bpm > 0.0;
    if (driving_) bpm_ = h.bpm;
    else if (h.valid && !h.playing) h.bpm = bpm_; // a host that says it stopped is believed even without a usable tempo
    else if (playing_ && bpm_ > 0.0) { // position lost mid-play: carry on at the last tempo
        h = { true, true, expected_, bpm_, false, 0.0, 0.0 };
    } else {
        now_ += n;
        return 0;
    }
    if (!h.playing) {
        if (playing_ && k < maxOut) out[k++] = { 0, ClockEdge::Stop, -1 };
        playing_ = cont_ = pend_ = haveLast_ = false;
        now_ += n;
        return k;
    }
    if (!playing_) {
        if (k < maxOut) out[k++] = { 0, ClockEdge::Start, -1 };
        playing_ = true;
        cont_ = haveLast_ = false;
    }
    const double pps = h.bpm / 60.0 / sr_;
    if (driving_ && h.looping && std::isfinite(h.loopStart) && std::isfinite(h.loopEnd) && h.loopEnd > h.loopStart
        && h.ppq < h.loopEnd && h.ppq + n * pps >= h.loopEnd - 1e-9) {
        const int wrapAt = std::clamp((int)std::ceil((h.loopEnd - h.ppq) / pps - 1e-6), 0, n);
        k = segment(wrapAt, 0, h.ppq, pps, timeSig, lowFrac, out, k, maxOut);
        cont_ = false;     // the wrap is a jump
        repeatOk_ = true;  // to the loop start, which may be the sixteenth just played (a one-sixteenth loop)
        k = segment(n - wrapAt, wrapAt, h.loopStart, pps, timeSig, lowFrac, out, k, maxOut);
    } else {
        k = segment(n, 0, h.ppq, pps, timeSig, lowFrac, out, k, maxOut);
    }
    now_ += n;
    return k;
}

} // namespace deeko
