// The output stage (page 2): the voices' mixing resistors, the row level pots DW902-DW907, the preamplifier Tr634
// and the Volume pot Dw608.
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
    void setRowLevel(int pair, double rot);    // DW902-DW907 rotation 0-1 (25 k linear)
    void setVolume(double rot);                // Dw608 rotation 0-1 (100 k linear)
    void step();                               // one sample
    double out() const { return c.v(outNode); } // Dw608's wiper; callers remove its DC
    const Circuit& circuit() const { return c; }
    Circuit& circuit() { return c; }               // Machine::setReference

private:
    Circuit c;
    int src[kVoices] {}, src2[2] {};
    double vin[kVoices] {}, vin2[2] {};
    Pot row[6] {}, volume {};
    double rowRot[6] { 1, 1, 1, 1, 1, 1 }, volRot = 1;
    int outNode = -1;
};

} // namespace deeko
