// TTL package models (pure state machines, true = high). Follow the TI datasheets.
#pragma once
#include <cstdint>

namespace deeko {

// SN7493: A clocks QA, B clocks the QB-QD section, both on falling edges. QA->B wiring is the caller's.
// R0(1) and R0(2) both high force 0000 and hold it.
struct SN7493 {
    uint8_t q = 0; // bit 0 = QA ... bit 3 = QD
    void clockA(bool level);
    void clockB(bool level);
    void reset(bool r01, bool r02);
    void syncA(bool level) { prevA = level; } // sets the CK1 level without an edge
    void syncB(bool level) { prevB = level; } // sets the CK2 level without an edge
    bool qa() const { return q & 1; }
    bool qb() const { return q & 2; }
    bool qc() const { return q & 4; }
    bool qd() const { return q & 8; }
private:
    bool prevA = true, prevB = true, held = false;
};

// SN74154: bit k of the result is low when output k is selected; all high unless G1 and G2 are both low.
uint16_t sn74154(uint8_t abcd, bool g1, bool g2);

// SN7420: one 4-input NAND (the package has two).
bool sn7420(bool a, bool b, bool c, bool d);

// SN7474 half: D flip-flop, rising-edge clock, active-low PRE/CLR override the clock.
// PRE and CLR both low: Q and Q-bar both high (unstable per the datasheet).
struct SN7474Half {
    bool q = false;
    bool both = false;
    bool qn() const { return both || !q; }
    void set(bool clockLevel, bool d, bool preN, bool clrN);
private:
    bool prevClk = false;
};

} // namespace deeko
