// The twelve voice blocks (piece 2): each voice's netlist, from its trigger input to its own side of its mixing
// resistor, stepped between Triggers and Output.
//
// Voice netlist conventions (circuits/<kNetlist[v]>.cir):
//   VCC vcc 0 12; the trigger input VTRIG trig 0 0 with RTRIG trig tin 1k into the input network at node tin;
//   noise voices VNOISE nz 0 0 into their coupling capacitor; the output node out with its mixing resistor to
//   ground (RMIX out 0 <R611 etc.>), and for SNARE and ROLLING DRUM also out2 with RMIX2 out2 0 100k; the ROLLING
//   DRUM's ganged pot as RDW901a (one end to the wiper) / RDW901b (wiper to the other end), 470 k; trimmers as
//   <Name>a / <Name>b the same way, the drawn value split where each netlist tunes it (round 1 split them at
//   mid-track), with a "; trimmer <value>" comment.
#pragma once
#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "Circuit.h"
#include "Pots.h"
#include "Triggers.h"

namespace deeko {

// RTRIG while the line is low: Tr502 saturated as triggers.cir draws it (the solver's default NPN, is 1e-14,
// bf 200, br 4; base fed from +12 V through R503 + R504, 12 mA through R505): Vce 51 mV, and 2.0 ohm small-signal
// (Ebers-Moll, solved 2026-12-01), R505's 1 k in parallel included.
constexpr double kLowOhms = 2.0;

constexpr const char* kNetlist[kVoices] = { "bassdrum", "block1", "timbale1", "block2", "clave", "triangle",
                                            "charleston", "timbale2", "snare", "cymbal2", "cymbal1", "rollingdrum" };

class VoiceBlock {
public:
    // Loads a voice netlist at kSimRate with the switch released and solves its DC point. Again: awake at that
    // point. Allocates. false, and not loaded, if it doesn't load, lacks VTRIG, RTRIG or out, or the DC
    // point doesn't converge.
    bool prepare(std::string_view netlist, const std::vector<PartOverride>& ov = {}, std::string* err = nullptr);
    // RTRIG: 1 k (R505) while selected and lineVolts > 6 V, kLowOhms while selected and low, 1e9 while released.
    // A new resistance (select, or the line crossing 6 V) wakes the block, and so does the line moving more than
    // 0.1 V while selected. kind: Change::Step when the line jumped this sample (its row line's TTL edge,
    // Triggers::edge; a driver of exact levels: the value changed), else Smooth. Breakpoints: the select switch moving,
    // and a selected voice's line Step, whatever RTRIG does. (Not the solved line's volts compared: Newton's last bits
    // churn between edges.) A released (off) voice ignores its line's edges (no wake, no breakpoint: RTRIG is open).
    void setTrigger(double lineVolts, bool selected, Change kind);
    void setNoise(double volts);               // VNOISE: the noise line less its DC point (Noise::ac()); ignored without it
    // RDW901a/b (Clock::speedHalf()); a new value wakes the block. Ignored without them; kept across prepare.
    void setSpeed(double trackFraction);
    // One sample. Once out and out2 have each stayed inside a 1e-4 V band (max - min) for 50 ms, whatever their
    // level, the block sleeps: it doesn't solve, and the outputs hold the last solved values.
    void step();
    double out() const { return ok ? c.v(o1) : 0.0; }   // volts at out; 0 if not loaded
    double out2() const { return ok ? c.v(o2) : 0.0; }  // volts at out2; 0 if absent or not loaded
    bool asleep() const { return sleeping; }   // true while not loaded
    bool loaded() const { return ok; }
    bool usesNoise() const { return ok && nz >= 0; }
    const Circuit& circuit() const { return c; }
    Circuit& circuit() { return c; }               // Machine::setReference

private:
    void wake() { quiet = 0; sleeping = false; }

    Circuit c;
    int trig = -1, rtrig = -1, nz = -1, o1 = -1, o2 = -1;
    Pot roll { -1, -1, 470e3 };
    double ohms = 1e9, lineRef = 0, lo1 = 0, hi1 = 0, lo2 = 0, hi2 = 0, speed = taperA(0.5);
    int quiet = 0;
    bool ok = false, sleeping = true;
};

class Voices {
public:
    // Loads circuitText(kNetlist[v]) into each voice. Allocates. false (err names the voice) if one has no netlist
    // or doesn't prepare.
    bool prepare(std::string* err = nullptr);
    VoiceBlock& operator[](Voice v) { return b[v]; }
    const VoiceBlock& operator[](Voice v) const { return b[v]; }
    long long capHits() const;
    bool noiseAsleep() const;                  // every voice on the noise line asleep (true if there are none)

private:
    std::array<VoiceBlock, kVoices> b;
};

} // namespace deeko
