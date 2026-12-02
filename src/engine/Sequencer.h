// The sequencer's TTL logic (page 3), wired as drawn: counter C.I 101, decoder C.I 102, time signature, START/STOP, HOLD.
#pragma once
#include <cstdint>

#include "Logic.h"

namespace deeko {

// SN7493 C.I 101 counts CK periods (CK1 from -CK, CK2 from QA). Its R0(1)/R0(2) come through the START/STOP
// switch from the time-signature bank, which puts the counter outputs (or the SN7420 C.I 103's "all four high")
// on them, so the count resets asynchronously the moment it reaches the bar length. The SN74154 C.I 102 decodes
// QA-QD while CK is low (G1/G2 = CK), and the NPN drivers Tr107-Tr122 turn its low output into a high step line.
class StepCounter {
public:
    StepCounter() { update(); }
    void setTimeSig(int n);         // 16 15 12 10 9 6 5: presses that button (the bank releases the others)
    void setRunning(bool run);      // START (true) / STOP (false); starts stopped
    void setHold(bool hold);        // HOLD: opens the drivers' emitter rail (hexagon 3)
    void clock(bool ck);            // the CK level, each time it changes
    int step() const { return running ? ci101.q : -1; } // 0-15, -1 when stopped
    uint16_t stepLines() const;     // bit k = step line A(k+1) high

private:
    bool ckGated() const { return running ? ck : true; } // Tr104: STOP holds CK high
    void resetLines(bool& r01, bool& r02) const;
    void update();

    SN7493 ci101;
    int sig = 16;
    bool running = false, hold = false, ck = true;
};

} // namespace deeko
