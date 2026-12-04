#include "Clock.h"

#include "Circuits.h"

namespace deeko {

static constexpr double kTtlThreshold = 1.4;

bool Clock::prepare(std::string* err)
{
    if (!c.load(circuitText("clock"), kSimRate, {}, err)) return false;
    speed = { c.resistor("RSPDa"), c.resistor("RSPDb"), 1e6 };
    ckNode = c.node("ck");
    setSpeed(rot);
    c.reset();
    if (!c.dcConverged()) { if (err) *err = "clock: DC operating point did not converge"; return false; }
    // Power-up: from that balanced point (both transistors on) the astable may never start, as a real one
    // switched on slowly can latch. Start from 0 V with the capacitors empty and switch the rail on.
    const int vcc = c.source("VCC");
    c.setSource(vcc, 0, Change::Step);         // (reset() clears the mark)
    c.reset();
    c.setSource(vcc, 5, Change::Step);         // the rail's step: the first sample solves it as one
    prev = c.v(ckNode);
    level = prev > kTtlThreshold;
    frac = 0;
    return true;
}

// The active part of the track is R105's end to the wiper (setPot's top): all of it at rotation 0, none at 1.
void Clock::setSpeed(double r)
{
    rot = r;
    if (ckNode >= 0) setPot(c, speed, taperA(rot));
}

bool Clock::step()
{
    c.step();
    const double v = c.v(ckNode);
    const bool crossed = (prev > kTtlThreshold) != (v > kTtlThreshold);
    if (crossed) frac = (kTtlThreshold - prev) / (v - prev);
    level = v > kTtlThreshold;
    prev = v;
    return crossed;
}

} // namespace deeko
