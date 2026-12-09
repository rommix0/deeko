// The impulse generator (block 100): the astable clock simulated as drawn, CK edges out at the TTL threshold.
#pragma once
#include <string>

#include "Circuit.h"
#include "Pots.h"

namespace deeko {

class Clock {
public:
    // Loads circuits/clock.cir at kSimRate and powers it up. Allocates. false if it doesn't load or the DC
    // operating point doesn't converge.
    bool prepare(std::string* err = nullptr);
    void setSpeed(double rot);                 // SPEED rotation 0-1 (clockwise = faster)
    bool step();                               // one sample; true if CK crossed 1.4 V in it
    bool ck() const { return level; }          // CK above 1.4 V after the last step
    double edgeFrac() const { return frac; }   // where in the last step CK crossed (0-1)
    double speedHalf() const { return taperA(rot); } // Dw901/1 (the Rolling Drum's 470 k half): its track fraction
    const Circuit& circuit() const { return c; }
    Circuit& circuit() { return c; }               // Machine::setReference

private:
    Circuit c;
    Pot speed {};
    int ckNode = -1;
    double rot = 0.5, prev = 0, frac = 0;
    bool level = false;
};

} // namespace deeko
