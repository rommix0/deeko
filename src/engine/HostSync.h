// HostSync: the DAW's transport (ppq, bpm, playing, loop) as CK edges on the DAW's sixteenths. Pure logic, no circuits.
#pragma once

namespace deeko {

struct HostTime { bool valid; bool playing; double ppq; double bpm; bool looping; double loopStart, loopEnd; };

// Fall: CK falls on sixteenth n (step = n mod the time signature, floor-mod). Rise: CK rises lowFrac of a sixteenth later.
struct ClockEdge { int offset; enum Kind { Fall, Rise, Start, Stop } kind; int step = -1; };

class HostSync {
public:
    void setSampleRate(double sr) { sr_ = sr; }
    void reset();                       // forget continuity (re-prepare, mode change)
    // The edges in [0, n), offset order. lowFrac from clockShape at the host's step length (the caller works it out).
    // maxOut: a block writes at most 2 edges per sixteenth plus Start/Stop/a carried Rise, so 2*ceil(n/len)+3 is enough
    // (len = the sixteenth in samples). If it is too small the edges past it are dropped and the position is re-derived
    // at the next block.
    int process(int n, const HostTime& h, int timeSig, double lowFrac, ClockEdge* out, int maxOut);
    bool driving() const { return driving_; }   // the last block had a valid host
    double stepMs() const { return bpm_ > 0.0 ? 15000.0 / bpm_ : 0.0; }

private:
    int segment(int n, int base, double p0, double pps, int timeSig, double lowFrac, ClockEdge* out, int k, int maxOut);
    int flushRise(int limit, ClockEdge* out, int k, int maxOut);

    double sr_ = 48000.0;
    long long now_ = 0;        // samples since reset-less start; the clock the pending Rise is timed on
    bool playing_ = false, cont_ = false, driving_ = false;
    double expected_ = 0.0;    // where the host's ppq should be at the next block
    double bpm_ = 0.0;         // last valid tempo
    long long nextN_ = 0, lastN_ = 0;
    int lastStep_ = -1;        // the last Fall's step, and its absolute sample time
    double lastAt_ = 0.0;
    bool haveLast_ = false;
    bool pend_ = false, repeatOk_ = false;
    double riseAt_ = 0.0;      // absolute sample time of the pending Rise
};

} // namespace deeko
