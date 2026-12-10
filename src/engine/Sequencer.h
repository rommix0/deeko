// The sequencer's TTL logic, wired as drawn: counter C.I 101, decoder C.I 102, time signature, START/STOP, HOLD (page 3);
// the step memory, impulse selectors block 400 (page 4).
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
    void setHold(bool hold);        // HOLD: opens the drivers' emitter rail (hexagon 3); stepLines() is then 0xFFFF in every state, stopped included
    void clock(bool ck);            // the CK level, each time it changes
    void resync(bool ck);           // the CK level after a clock restart: while running it counts nothing
    void place(int step);           // HOST: loads the count (0-15) with no edge; the wired reset still acts on it
    int step() const { return running ? ci101.q : -1; } // 0-15, -1 when stopped
    int timeSig() const { return sig; }
    uint16_t stepLines() const;     // bit k = step line A(k+1) high; 0xFFFF under HOLD, even when stopped
    bool linesUp() const { return !ckGated(); } // the gated CK low: step()'s line is up (HOLD aside)

private:
    bool ckGated() const { return running ? ck : true; } // Tr104: STOP holds CK high
    void resetLines(bool& r01, bool& r02) const;
    void update();

    SN7493 ci101;
    int sig = 16;
    bool running = false, hold = false, ck = true;
};

// Impulse selectors block 400 (page 4): drawn as rows A-F, sixteen SN7474 halves each, step k on A(k+1)/B(k+1). Here
// twelve rows (0-11), one per voice in Triggers.h's order, each a copy of a drawn row (departure, 2026-12-09, the
// user's call: every sound its own section).
// Per cell (row A step 15: D401, R401-R407, D403/D404, C.I 401 pins 8-13, Tr401, L401, D407):
// - CK: R405 pulls it up to +3 V; the button's right pole grounds it while pressed; D403 pulls it low while B is low.
// - D: R401 470R to ground at rest; while pressed, R402 to +3 V (open between contacts reads high too); D401 from C.
//   So the cell sets as the button is released (CK rises, D still high). Q-bar and PRE are unconnected: no toggle.
//   Departure (2026-12-10, the user's call at the try-out): Q-bar drives D in place of the button's left pole, so
//   each release toggles the cell; CANCEL still clears the row.
// - CLR: the row's bus, R481 to +3 V, pulled to ground by the row's CANCEL or GENERAL CANCEL SW-909 (triangle D).
// - Q drives R407 into the node that D404 clamps to the step line A, so the node is high only when Q and A are both
//   high. It lights the lamp through Tr401 (+12 V) and drives the row line through D407 (a diode-OR).
// Row r's line is voice r's copy of its pair's E line, into its own copy of the Tr50x trigger stage (two cascaded
// inverters, block 500; triggers.cir).
class StepMemory {
public:
    static constexpr int kRows = 12;
    StepMemory();
    void button(int row, int step, bool down);
    void cancelRow(int row);                    // the row's CANCEL pressed and released
    void cancelAll();                           // GENERAL CANCEL pressed and released
    void cardWrite(int step, uint16_t cLines); // B(step+1) pulses low; bit r = row r's C line
    uint16_t lamps(int row, uint16_t stepLines) const; // bit k = lamp lit
    uint16_t rowLines(uint16_t stepLines) const; // bit r = row r's line high

private:
    bool ck(int row, int step) const { return !(held[row] >> step & 1); }
    void clear(int row);
    void sync(int row, int step) { q[row] = uint16_t((q[row] & ~(1u << step)) | unsigned(cell[row][step].q) << step); }

    SN7474Half cell[kRows][16];
    uint16_t held[kRows] = {}; // buttons down
    uint16_t q[kRows] = {};    // the cells' Q, bit k = step k (kept by sync: rowLines runs every simulation sample)
};

} // namespace deeko
