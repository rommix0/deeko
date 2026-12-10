// The whole machine in one process() call: clock -> counter -> step memory -> trigger amplifiers and on/off
// switches -> voices -> output stage, with the noise generator running beside them. No JUCE. Each voice has its own
// row of steps, trigger stage, switch and level pot (sections, 2026-12-09; the original shares them by pairs).
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "Clock.h"
#include "HostSync.h"
#include "Noise.h"
#include "Output.h"
#include "Pattern.h"
#include "Resampler.h"
#include "SpeedTable.h"
#include "Sequencer.h"
#include "Triggers.h"
#include "Voices.h"

namespace deeko {

struct Controls {                 // pot positions 0..1 (rotation, not resistance), switch states
    float speed = 0.5f;           // SPEED (and the ganged rolling-drum half)
    float volume = 0.7f;          // Dw608
    float level[kVoices] {};      // each voice's level pot (drawn: DW902-DW907, one per pair)
    bool on[kVoices] {};          // each voice's switch (drawn: SW910-SW921), true = on
    int  timeSig = 16;            // 16, 15, 12, 10, 9, 6 or 5
    bool hold = false;
};

// Step: a step button pressed (down) or released (the cell sets on release). Rows 0-11 (row v is voice v's), steps
// 0-15; out-of-range rows and steps are ignored. RowCancel: rows 0-11.
// SelectSlot (slot): play that pattern slot. While running it waits for the bar's end (the counter wrapping to step
// 0; the last pick wins, picking the playing slot cancels it); while stopped, or at STOP, it lands at once.
// CopySlot (slot onto to): onto the playing slot it loads the step memory at once. Slots 0-15; others are ignored.
// Hit (voice): a MIDI note. A voice that is off ignores it (off means off, MIDI too: the user's call, 2026-12-09). An on
// voice gets its trigger line high (the line's DC level), the higher of it and the sequencer's line, for a pulse fixed
// when it lands: lowFrac x period of
// clockShape(SPEED) (the speed table, linear between its rows), or under External, once setStepMs has a positive
// length, lowFrac of clockShape(rotationFor(stepMs)) x stepMs; rounded to whole simulation samples, at least one.
// Switched off during its pulse, the pulse ends there; the voice isn't silenced but rings on with its input open, as
// a released switch leaves it. A Hit during its voice's pulse restarts the pulse.
// Voices 0-11 (Voice); others are ignored.
struct PanelEvent { int offset; enum Kind { Step, RowCancel, GeneralCancel, Start, Stop, SelectSlot, CopySlot, Hit } kind;
                    int row = 0, step = 0; bool down = true; int slot = 0, to = 0; int voice = 0; };

// A voice's trigger rising through 6 V. offset: the host sample (in the process() call that reported it) whose
// simulation samples, pulled by the resampler, include the one in which it rose. Not shifted by the resampler's
// latency: the audio it starts comes out latencySamples() later. The sequencer's only: a Hit isn't reported.
// The panel as the audio thread sees it (Machine::view()): lamps = lit step lamps (cell set and its step line high),
// stored = the step memory's cells, bit k = step k+1; step: the step whose line last rose (latched as the gated CK
// falls, with its trigger; the counter itself moves on at CK's rise), -1 while stopped and from a START until the first
// step's line rises; pending -1 for none; slotsUsed: bit per slot with any cell.
struct PanelView { uint16_t lamps[kVoices], stored[kVoices]; int step, playing, pending; uint16_t slotsUsed; bool running; };

struct Fired { int offset; Voice voice; };

// Internal: the clock circuit drives the counter; START/STOP from the panel. External (HOST): the clock circuit isn't
// stepped; CK follows the ClockEdges given to process() (Start, Stop, a Fall placing the counter on its step, a Rise),
// the panel's START/STOP do nothing, a time signature lands at the next Fall (not the wired reset), and the ROLLING
// DRUM's ganged half follows setStepMs's length. Held (OFF): the counter is stopped and START does nothing.
// Edges are ignored outside External.
enum class ClockSource { Internal, External, Held };

// process() and the setters run on the audio thread, with no allocation, locks or I/O.
class Machine {
public:
    static constexpr int kMaxFired = 1024;   // per process() call; more are dropped

    // Loads the netlists (allocates). Again later (a new host rate): the analog state and timing restart, while
    // the step memory, the pattern bank (with a pending switch), START/STOP, time signature, HOLD, on/off switches and
    // pots are kept.
    bool prepare(double hostSr, std::string* err = nullptr);
    // Tool and tuning hook (render --set), after prepare() and before process(): re-prepares voice v with part
    // overrides; for a noise voice the noise line too, with v's overrides mirrored onto its load parts (seed 1, as
    // prepare's); then the output stage's DC point from every voice's rest output, as prepare() does. noise.cir mirrors
    // one voice's overrides: on a second noise voice the first one's mirrored loads go back to their netlist values.
    // Resets the cap-hit counters of the voice, the noise line (for a noise voice) and the output stage. Allocates;
    // not for the audio thread or the app. false (err) if one doesn't load.
    bool prepareVoice(Voice v, const std::vector<PartOverride>& ov, std::string* err = nullptr);
    void setControls(const Controls& c);
    // The host's sixteenth in ms: under External a Hit's pulse and the ROLLING DRUM's ganged half follow it (0: not
    // known yet, SPEED's).
    void setStepMs(double ms);
    // Switching stops the counter as STOP does (a pending slot switch lands) and releases CK. The same source: nothing.
    void setClockSource(ClockSource s);
    ClockSource clockSource() const { return src; }
    // events and ck edges each sorted by offset; each applies before the simulation samples of its host sample
    // (offsets clamped to [0, n-1]), a host sample's events before its edges. main: the mono output, its DC removed.
    // own: kVoices pointers, or nullptr for none. A voice whose entry isn't nullptr is OWN for this block: it plays
    // through its tap, a linear model of the output stage (Output::TapModel: its level and the volume as Main's,
    // Tr634's small-signal gain, C669's and C640's high-passes; not Tr634's nonlinearity), and its own resampler onto
    // own[v], and Main's stage sees it at rest. A nullptr entry keeps (or puts back) the voice in Main. Nothing OWN:
    // Main is exactly as without the taps.
    void process(float* main, float* const* own, int n, const PanelEvent* ev, int nEv, const ClockEdge* ck = nullptr,
                 int nCk = 0);
    const Fired* lastTriggers(int& count) const { count = nFired; return fired.data(); }
    uint16_t stepLamps(int row) const;       // rows 0-11; bit k = step k+1's lamp lit (its cell set and its step line high)
    PanelView view() const;                  // the processor's audio thread, after every block; no allocation
    uint16_t storedSteps(int row) const;     // bit k = step k+1's cell set
    int  currentStep() const { return counter.step(); } // 0-15, or -1 while stopped
    bool timeLamp() const { return counter.stepLines() & 1; } // Tr123/Tr124 from step line A1
    bool voiceAsleep(Voice v) const { return voices[v].asleep(); }
    bool hitPulsing(Voice v) const { return hitLeft[v] > 0; }   // a Hit's pulse forces v's line high
    bool running() const { return counter.step() >= 0; }
    int  latencySamples() const { return rs.latencyHost(); }
    // Pattern memory. The step memory is the playing slot's live copy; the bank holds the others.
    int  playingSlot() const { return bank.playing; }
    int  pendingSlot() const { return pending; }   // -1: none
    uint16_t slotSteps(int slot, int row) const;   // bit k = step k+1 set; the playing slot reads the step memory
    // The whole bank (the playing slot from the step memory); a pending switch isn't saved. loadBank: the playing
    // slot loads into the step memory at once and a pending switch is dropped; false on a bad block, nothing changed.
    // Neither is safe on another thread while process() runs.
    std::array<uint8_t, kBankBytes> saveBank() const;
    bool loadBank(const uint8_t* p, size_t n);
    // Samples the solver couldn't converge (each committed a failed iterate), over every circuit: clock, trigger
    // amplifiers, noise generator, voices and output stage. Since the last prepare() (prepareVoice() resets the counts
    // of the circuits it re-prepares).
    long long capHits() const
    {
        return clock.circuit().capHits() + triggers.circuit().capHits() + noise.circuit().capHits() + voices.capHits()
               + output.circuit().capHits();
    }
    double noiseVolts() const { return noise.volts(); } // the noise line; it holds while every noise voice sleeps
    // Reference mode (the CPU piece's null tests): every circuit solves with the speed-ups off, as before them
    // (Circuit::setGenerated(false), setShortcuts(false)). Kept through prepare() and prepareVoice().
    void setReference(bool r)
    {
        ref = r;
        forEachCircuit([r](Circuit& c) { c.setGenerated(!r); c.setShortcuts(!r); });
    }
    bool reference() const { return ref; }
    template <class F> void forEachCircuit(F&& f)  // the 16: clock, trigger lines, noise, the twelve voices, output
    {
        f(clock.circuit()); f(triggers.circuit()); f(noise.circuit());
        for (int v = 0; v < kVoices; ++v) f(voices[(Voice)v].circuit());
        f(output.circuit());
    }

private:
    void apply(const Controls& c, bool all);
    void event(const PanelEvent& e);
    void edge(const ClockEdge& e);
    void stop();            // STOP: the counter stopped, a pending switch lands
    void setRoll();         // the ROLLING DRUM's ganged half: SPEED's, or the host's step length under External
    bool prepareOutput(std::string* err);
    void setTaps();         // the taps' model from the output stage's pots (after prepareOutput)
    Grid liveGrid() const;
    void loadLive(const Grid& g);
    void switchTo(int slot);
    void barEnd(int was);   // was: counter.step() before the change
    int hitSamples() const; // a Hit's pulse: CK's low time in simulation samples
    void stepSolo(Voice v);

    // An OWN voice's tap and its resampler: C669's and C640's voltages (u1, u2) and the voltages across their series
    // loops (e1, e2), its share of the stage's small-signal state. on: OWN this block. quiet: the tap isn't stepped
    // (its input holds still and both stages sit within kQuietVolts); its resampler is pushed 0.
    struct Solo { Resampler rs; double u1 = 0, e1 = 0, u2 = 0, e2 = 0; bool on = false, quiet = true; };
    static constexpr double kQuietVolts = 6e-8; // 2^-24: under a 24-bit step at full scale

    Clock clock;
    StepCounter counter;
    ClockSource src = ClockSource::Internal;
    bool powerUpRise = false; // set by prepare(): swallow the clock's first rise
    StepMemory memory;
    static_assert(StepMemory::kRows == kVoices, "a row per voice");
    PatternBank bank;      // bank.slot[bank.playing] is stale while it plays: the step memory holds it
    int pending = -1;
    int shown = -1;        // PanelView::step: the counter's step as its line last rose; -1 once stopped
    Triggers triggers;
    Noise noise;
    Voices voices;
    Output output;
    Resampler rs;
    std::array<Solo, kVoices> solo;
    Output::TapModel tap {};
    double tapG1 = 0, tapG2 = 0;   // h / (2 tau): the trapezoidal rule, as the circuit's capacitors
    double tapD1 = 1, tapD2 = 1;   // 1 / (1 + g)
    double rest[kVoices] {}, rest2[kVoices] {}; // each voice's outputs at its DC point (an OWN voice in Main's stage)
    Controls ctl;
    double dc = 0;
    bool ref = false;
    int hitLeft[kVoices] {};   // simulation samples left in each voice's Hit pulse
    uint16_t hitJump = 0;      // bit v: v's Hit line jumps in the next sample (Change::Step)
    double stepMs = 0;
    std::array<Fired, kMaxFired> fired {};
    int nFired = 0;
};

} // namespace deeko
