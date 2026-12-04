// Pot models: rotation (0-1) -> fraction of the track, and a pot as two resistors of a Circuit.
#pragma once
#include <algorithm>
#include <cmath>

#include "Circuit.h"

namespace deeko {

inline double taperLin(double rot) { return std::clamp(rot, 0.0, 1.0); }

// Audio taper, 10% of the track at mid rotation: (e^(k r) - 1) / (e^k - 1), k = 2 ln 9.
inline double taperA(double rot)
{
    static const double k = 2 * std::log(9.0), d = std::exp(k) - 1;
    return (std::exp(k * taperLin(rot)) - 1) / d;
}

// top: resistor from the high end to the wiper, bottom: wiper to the low end (Circuit::resistor indices).
struct Pot { int top, bottom; double ohms; };

// Each half at least 1 ohm so the matrix stays regular. A pot turns: no breakpoint.
inline void setPot(Circuit& c, const Pot& p, double fraction)
{
    const double f = std::clamp(fraction, 0.0, 1.0);
    c.setResistance(p.top, std::max(1.0, (1 - f) * p.ohms), Change::Smooth);
    c.setResistance(p.bottom, std::max(1.0, f * p.ohms), Change::Smooth);
}

}
