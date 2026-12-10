// The output stage (page 2): the voices' mixing resistors, a level pot per voice (drawn: one per row pair, DW902-DW907;
// output.cir), the preamplifier Tr634 and the Volume pot Dw608.
#pragma once
#include <string>

#include "Circuit.h"
#include "Pots.h"
#include "Triggers.h"

namespace deeko {

class Output {
public:
    // Loads circuits/output.cir at kSimRate. Allocates. false if it doesn't load or its DC point doesn't converge.
    bool prepare(std::string* err = nullptr);
    void setVoice(Voice v, double volts);      // the voice's output, driving its mixing resistor (kept across prepare)
    void setVoice2(Voice v, double volts);     // SNARE's R651 and ROLLING DRUM's R743 (second outputs); others ignored
    void setLevel(Voice v, double rot);        // the voice's level pot, rotation 0-1 (50 k linear)
    void setVolume(double rot);                // Dw608 rotation 0-1 (100 k linear)
    void step();                               // one sample
    double out() const { return c.v(outNode); } // Dw608's wiper; callers remove its DC
    const Circuit& circuit() const { return c; }
    Circuit& circuit() { return c; }               // Machine::setReference

private:
    Circuit c;
    int src[kVoices] {}, src2[2] {};
    double vin[kVoices] {}, vin2[2] {};
    Pot level[kVoices] {}, volume {};
    double levelRot[kVoices] { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, volRot = 1;
    int outNode = -1;
};

} // namespace deeko
