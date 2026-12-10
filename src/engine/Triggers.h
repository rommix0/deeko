// Impulse amplifier block 500 and the instrument select switches SW910-SW921 (page 2): the row lines E1-E6 in,
// one trigger voltage per voice out.
#pragma once
#include <cstdint>
#include <string>

#include "Circuit.h"

namespace deeko {

enum Voice { BassDrum, Block1, Timbal1, Block2, Clave, Triangle, Charleston, Timbale2, Snare, Cymbal2, Cymbal1, RollingDrum, kVoices };

// Each voice's select pair (0-5: row A-F, E1-E6) and switch (upper SW910-SW915, lower SW916-SW921).
constexpr int kPairOf[kVoices] = { 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5 };
constexpr bool kLowerOf[kVoices] = { false, true, false, true, false, true, false, true, false, true, false, true };

class Triggers {
public:
    // Loads circuits/triggers.cir at kSimRate. Allocates. false if it doesn't load or its DC point doesn't converge.
    bool prepare(std::string* err = nullptr);
    void setRowLines(uint8_t lines);           // bit r = row line E(r+1) high (StepMemory::rowLines); an edge is a breakpoint
    void setSelect(int pair, bool upper, bool lower); // the pair's two latching switches, true = pressed
    void step();                               // one sample
    // The select switch's output: the trigger line while pressed, 0 V while released (the voice input is left open).
    double voiceVolts(Voice v) const;
    double lineVolts(Voice v) const { return c.v(line[kPairOf[v]]); } // the pair's trigger line, whatever the switch
    bool selected(Voice v) const { return sel[kPairOf[v]][kLowerOf[v]]; }
    uint16_t rose() const { return up; }       // bit v: voice v's trigger crossed 6 V upward in the last step
    // The pair's row line had a TTL edge in the last setRowLines, so its trigger line jumps in the next step (the
    // impulse amplifier has no capacitors). A fact, where comparing the solved line's volts isn't: Newton's last bits
    // churn between edges.
    bool edge(Voice v) const { return edges >> kPairOf[v] & 1; }
    // The pair's trigger line at rest and with its row line high: DC points read at prepare() (a MIDI hit's levels).
    double lowVolts(int pair) const { return lo[pair]; }
    double highVolts(int pair) const { return hi[pair]; }
    const Circuit& circuit() const { return c; }
    Circuit& circuit() { return c; }               // Machine::setReference

private:
    Circuit c;
    int src[6] {}, line[6] {};
    bool sel[6][2] {};
    double prev[kVoices] {};
    double lo[6] {}, hi[6] {};
    uint16_t up = 0;
    uint8_t edges = 0;
};

} // namespace deeko
