// Impulse amplifier block 500 and the instrument select switches SW910-SW921 (page 2): one row line per voice in, one
// trigger voltage per voice out. Drawn: six stages, each driving a pair of voices; here each voice has its own copy of
// its pair's stage (triggers.cir; departure, 2026-12-09, the user's call), and its switch is its on/off.
#pragma once
#include <cstdint>
#include <string>

#include "Circuit.h"

namespace deeko {

enum Voice { BassDrum, Block1, Timbal1, Block2, Clave, Triangle, Charleston, Timbale2, Snare, Cymbal2, Cymbal1, RollingDrum, kVoices };

// The original's panel pairs: each voice's row pair (0-5: row A-F, E1-E6) and switch (upper SW910-SW915, lower
// SW916-SW921). In the engine only Output uses kPairOf, to name each voice's pot after its pair's (RDW90<k>_<n>); the
// six-row panel uses both until it gets twelve rows.
constexpr int kPairOf[kVoices] = { 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5 };
constexpr bool kLowerOf[kVoices] = { false, true, false, true, false, true, false, true, false, true, false, true };

class Triggers {
public:
    // Loads circuits/triggers.cir at kSimRate. Allocates. false if it doesn't load or its DC point doesn't converge.
    bool prepare(std::string* err = nullptr);
    void setRowLines(uint16_t lines);          // bit v = voice v's row line high (StepMemory::rowLines); an edge is a breakpoint
    void setOn(Voice v, bool on);              // the voice's latching switch, true = pressed (on)
    void step();                               // one sample
    // The switch's output: the trigger line while on, 0 V while off (the voice input is left open).
    double voiceVolts(Voice v) const;
    double lineVolts(Voice v) const { return c.v(line[v]); } // the voice's trigger line, whatever the switch
    bool selected(Voice v) const { return on[v]; }
    uint16_t rose() const { return up; }       // bit v: voice v's trigger crossed 6 V upward in the last step
    // The voice's row line had a TTL edge in the last setRowLines, so its trigger line jumps in the next step (the
    // impulse amplifier has no capacitors). A fact, where comparing the solved line's volts isn't: Newton's last bits
    // churn between edges.
    bool edge(Voice v) const { return edges >> v & 1; }
    // The voice's trigger line at rest and with its row line high: DC points read at prepare() (a MIDI hit's levels).
    double lowVolts(Voice v) const { return lo[v]; }
    double highVolts(Voice v) const { return hi[v]; }
    const Circuit& circuit() const { return c; }
    Circuit& circuit() { return c; }               // Machine::setReference

private:
    Circuit c;
    int src[kVoices] {}, line[kVoices] {};
    bool on[kVoices] {};
    double prev[kVoices] {};
    double lo[kVoices] {}, hi[kVoices] {};
    uint16_t up = 0, edges = 0;
};

} // namespace deeko
