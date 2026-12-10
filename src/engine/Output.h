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
    // The stage's small-signal model at its DC point, for the separate outputs' taps (Machine). A voice's outputs'
    // deviations from rest, x (and x2 for SNARE's R651 and ROLLING DRUM's R743), set the bus's open voltage
    // s1 = a[v] x + a2[v] x2 (C669 off it: the mixing resistors and pots, R675). C669 couples it into Tr634's base:
    // e1 = s1 - C669's voltage, through tau1 = (bus's Thevenin R + the base's R) C669. Tr634 (gm from its DC point,
    // R676 its emitter's degeneration, R677 || R674 the bias) gives the collector's open voltage s2 = k1 e1 (k1 < 0: it
    // inverts). C640 couples that into the Volume pot loaded by R801 + R802: e2 = s2 - C640's voltage, through
    // tau2 = (R678 + the load) C640, and out = k2 e2. So H(s) = a k1 k2 s tau1 / (1 + s tau1) s tau2 / (1 + s tau2).
    // From the pots' present values; false (m untouched) before prepare(). No allocation.
    struct TapModel { double a[kVoices], a2[kVoices], tau1, k1, tau2, k2; };
    bool tapModel(TapModel& m) const;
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
    int mix[kVoices] {}, mix2[2] {};           // the mixing resistors (R611 ...), R651 and R743
    // tapModel's fixed parts, read at prepare(): 1/R675, the base's resistance (R677 || R674 || Tr634's input), Tr634's
    // transconductance with R676's degeneration (from its DC point), R678, C669, C640 and R801 + R802.
    double g675 = 0, rb = 0, gmEff = 0, r678 = 0, c669 = 0, c640 = 0, rhp = 0;
};

} // namespace deeko
