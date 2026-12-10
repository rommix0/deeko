#include "Machine.h"

#include <algorithm>
#include <bit>
#include <cmath>

#include "Circuits.h"

namespace deeko {

bool Machine::prepare(double hostSr, std::string* err)
{
    // The parts keep their own pot and switch settings across a load; apply() fills them in the first time.
    apply(ctl, true);
    // Current tolerances with shortcuts on (Circuit.h): the clock and trigger lines keep the strict default.
    for (int v = 0; v < kVoices; ++v)
        voices[(Voice)v].circuit().setFastTolerance(v == RollingDrum || v == Triangle ? kFreeRunITol : kVoiceITol);
    noise.circuit().setFastTolerance(kVoiceITol);
    output.circuit().setFastTolerance(kVoiceITol);
    if (!clock.prepare(err) || !triggers.prepare(err) || !noise.prepare(err) || !voices.prepare(err)) return false;
    noise.setLevel(kNoiseLevel);
    if (!prepareOutput(err)) return false;
    rs.prepare(hostSr);
    counter.resync(src == ClockSource::External || clock.ck()); // External: CK released, the next Fall places the step
    powerUpRise = !clock.ck(); // the restarted clock's first rise is its power-up edge, not a step
    nFired = 0;
    std::fill(std::begin(hitLeft), std::end(hitLeft), 0);
    hitJump = hitTail = 0;
    return true;
}

bool Machine::prepareVoice(Voice v, const std::vector<PartOverride>& ov, std::string* err)
{
    if (!voices[v].prepare(circuitText(kNetlist[v]), ov, err)) return false;
    if (voices[v].usesNoise()) {
        if (!noise.prepare(err, 1, {}, kNetlist[v], ov)) return false;
        noise.setLevel(kNoiseLevel);
    }
    return prepareOutput(err);   // the voice's rest level may have moved: the output's DC point and dc follow it
}

// The voices' rest outputs, in place for the output's DC point; dc is the output there.
bool Machine::prepareOutput(std::string* err)
{
    for (int v = 0; v < kVoices; ++v) {
        output.setVoice((Voice)v, voices[(Voice)v].out());
        output.setVoice2((Voice)v, voices[(Voice)v].out2());
    }
    if (!output.prepare(err)) return false;
    dc = output.out();
    return true;
}

void Machine::setControls(const Controls& c) { apply(c, false); }

// Only what changed, so a host sending the same controls every block leaves the circuits untouched.
void Machine::apply(const Controls& c, bool all)
{
    if (all || c.speed != ctl.speed) {
        clock.setSpeed(c.speed);
        setRoll();
    }
    if (all || c.volume != ctl.volume) output.setVolume(c.volume);
    for (int p = 0; p < 6; ++p) {
        if (all || c.rowLevel[p] != ctl.rowLevel[p]) output.setRowLevel(p, c.rowLevel[p]);
        if (all || c.select[p][0] != ctl.select[p][0] || c.select[p][1] != ctl.select[p][1])
            triggers.setSelect(p, c.select[p][0], c.select[p][1]);
    }
    if ((all || c.timeSig != ctl.timeSig) && src != ClockSource::External) { // External: at the next Fall
        const int was = counter.step();
        counter.setTimeSig(c.timeSig); // a shorter bar than the step reached resets the counter to 0 at once
        barEnd(was);
    }
    if (all || c.hold != ctl.hold) counter.setHold(c.hold);
    ctl = c;
}

void Machine::event(const PanelEvent& e)
{
    const bool rowOk = e.row >= 0 && e.row < 6;
    switch (e.kind) {
    case PanelEvent::Step: if (rowOk && e.step >= 0 && e.step < 16) memory.button(e.row, e.step, e.down); break;
    case PanelEvent::RowCancel: if (rowOk) memory.cancelRow(e.row); break;
    case PanelEvent::GeneralCancel: memory.cancelAll(); break;
    case PanelEvent::Start: if (src == ClockSource::Internal) counter.setRunning(true); break;
    case PanelEvent::Stop: if (src != ClockSource::External) stop(); break;
    case PanelEvent::SelectSlot: {
        if (e.slot < 0 || e.slot >= PatternBank::kSlots) break;
        if (e.slot == bank.playing) pending = -1;
        else if (running()) pending = e.slot;
        else switchTo(e.slot);
        break;
    }
    case PanelEvent::Hit: {
        if (e.voice < 0 || e.voice >= kVoices) break;
        const auto b = uint16_t(1u << e.voice);
        if (hitLeft[e.voice] == 0) hitJump |= b;
        hitLeft[e.voice] = hitSamples();
        hitTail |= b;
        break;
    }
    case PanelEvent::CopySlot: {
        const auto ok = [](int s) { return s >= 0 && s < PatternBank::kSlots; };
        if (!ok(e.slot) || !ok(e.to) || e.slot == e.to) break;
        const Grid g = e.slot == bank.playing ? liveGrid() : bank.slot[(size_t)e.slot];
        if (e.to == bank.playing) loadLive(g);
        else bank.slot[(size_t)e.to] = g;
        break;
    }
    }
}

void Machine::stop()
{
    counter.setRunning(false);
    if (pending >= 0) switchTo(pending);
}

// The DAW's CK (HostSync). A Fall is a sixteenth: the counter runs (the DAW plays), takes the time signature, is placed
// on the edge's step and CK falls, so the step line rises. A Rise ends the step's low half (the counter counts, as the
// clock's rise does). Stop: as STOP, with CK released (HostSync's Stop may cut a Rise). Start: the counter runs; a
// second Start while running (HostSync reset mid-play) changes nothing.
void Machine::edge(const ClockEdge& e)
{
    if (src != ClockSource::External) return;
    const int was = counter.step();
    switch (e.kind) {
    case ClockEdge::Start: if (!running()) counter.setRunning(true); break;
    case ClockEdge::Stop: stop(); counter.clock(true); break;
    case ClockEdge::Rise: counter.clock(true); break;
    case ClockEdge::Fall:
        if (!running()) counter.setRunning(true);
        counter.setTimeSig(ctl.timeSig);
        counter.place(e.step);
        counter.clock(false);
        break;
    }
    barEnd(was);
}

void Machine::setClockSource(ClockSource s)
{
    if (s == src) return;
    src = s;
    stop();
    counter.setTimeSig(ctl.timeSig); // External may have left it behind
    counter.clock(s == ClockSource::External || clock.ck());
    setRoll();
}

void Machine::setStepMs(double ms)
{
    stepMs = ms;
    if (src == ClockSource::External) setRoll();
}

void Machine::setRoll()
{
    const bool host = src == ClockSource::External && stepMs > 0;
    voices[RollingDrum].setSpeed(host ? taperA(rotationFor(stepMs)) : clock.speedHalf()); // the ganged half, Dw901/1
}

Grid Machine::liveGrid() const
{
    Grid g;
    for (int r = 0; r < 6; ++r) g.row[r] = memory.lamps(r, 0xFFFF);
    return g;
}

// As a card read would: B(k+1) strobes column k, each row's C line carrying its bit.
void Machine::loadLive(const Grid& g)
{
    for (int k = 0; k < 16; ++k) {
        uint8_t c = 0;
        for (int r = 0; r < 6; ++r) c |= uint8_t((g.row[r] >> k & 1) << r);
        memory.cardWrite(k, c);
    }
}

// The counter reaching step 0 from a later step ends the bar: a pending switch lands.
void Machine::barEnd(int was)
{
    if (pending >= 0 && was > 0 && counter.step() == 0) switchTo(pending);
}

void Machine::switchTo(int slot)
{
    bank.slot[(size_t)bank.playing] = liveGrid();
    bank.playing = slot;
    pending = -1;
    loadLive(bank.slot[(size_t)slot]);
}

int Machine::hitSamples() const
{
    ClockShape s = clockShape(ctl.speed);
    if (src == ClockSource::External && stepMs > 0) {
        s.periodMs = std::min(stepMs, 60000.0); // a sixteenth past a minute is a broken host
        s.lowFrac = clockShape(rotationFor(s.periodMs)).lowFrac;
    }
    return std::max(1, (int)std::lround(s.lowFrac * s.periodMs * kSimRate / 1000));
}

uint16_t Machine::slotSteps(int slot, int row) const
{
    if (slot < 0 || slot >= PatternBank::kSlots || row < 0 || row >= 6) return 0;
    return slot == bank.playing ? memory.lamps(row, 0xFFFF) : bank.slot[(size_t)slot].row[row];
}

std::array<uint8_t, kBankBytes> Machine::saveBank() const
{
    PatternBank b = bank;
    b.slot[(size_t)b.playing] = liveGrid();
    return deeko::saveBank(b);
}

bool Machine::loadBank(const uint8_t* p, size_t n)
{
    PatternBank b;
    if (!deeko::loadBank(b, p, n)) return false;
    bank = b;
    pending = -1;
    loadLive(bank.slot[(size_t)bank.playing]);
    return true;
}

void Machine::process(float* main, int n, const PanelEvent* ev, int nEv, const ClockEdge* ck, int nCk)
{
    nFired = 0;
    int e = 0, c = 0;
    const bool internalClock = src != ClockSource::External;
    for (int i = 0; i < n; ++i) {
        for (; e < nEv && std::clamp(ev[e].offset, 0, n - 1) <= i; ++e) event(ev[e]);
        for (; c < nCk && std::clamp(ck[c].offset, 0, n - 1) <= i; ++c) edge(ck[c]);
        for (int k = rs.need(); k > 0; --k) {
            const int was = counter.step();
            if (internalClock && clock.step()) {
                if (powerUpRise && clock.ck()) { powerUpRise = false; counter.resync(true); }
                else counter.clock(clock.ck());
            }
            barEnd(was);
            triggers.setRowLines(memory.rowLines(counter.stepLines()));
            triggers.step();
            for (uint16_t up = triggers.rose(); up && nFired < kMaxFired; up &= up - 1)
                fired[(size_t)nFired++] = { i, (Voice)std::countr_zero(up) };
            for (int v = 0; v < kVoices; ++v) {
                const auto b = uint16_t(1u << v);
                double line = triggers.lineVolts((Voice)v);
                bool sel = triggers.selected((Voice)v);
                const bool jump = triggers.edge((Voice)v) || (hitJump & b);
                if (hitLeft[v] > 0) {                // a Hit's pulse
                    line = std::max(line, triggers.highVolts(kPairOf[v]));
                    sel = true;
                    hitJump = --hitLeft[v] == 0 ? uint16_t(hitJump | b) : uint16_t(hitJump & ~b);
                } else {
                    hitJump &= uint16_t(~b);
                    if (hitTail & b) {               // after it: a released voice rings on the line's rest level
                        if (sel || voices[(Voice)v].asleep()) hitTail &= uint16_t(~b);
                        else { line = triggers.lowVolts(kPairOf[v]); sel = true; }
                    }
                }
                voices[(Voice)v].setTrigger(line, sel, jump ? Change::Step : Change::Smooth);
            }
            if (!voices.noiseAsleep()) noise.step(); // after setTrigger, which wakes them
            for (int v = 0; v < kVoices; ++v) {
                VoiceBlock& b = voices[(Voice)v];
                b.setNoise(noise.ac());
                b.step();
                output.setVoice((Voice)v, b.out());
                output.setVoice2((Voice)v, b.out2());
            }
            output.step();
            rs.push((float)(output.out() - dc));
        }
        main[i] = rs.pop();
    }
    for (; e < nEv; ++e) event(ev[e]); // n == 0: nothing to place them on, but don't lose them
    for (; c < nCk; ++c) edge(ck[c]);
}

uint16_t Machine::stepLamps(int row) const
{
    return row >= 0 && row < 6 ? memory.lamps(row, counter.stepLines()) : 0;
}

uint16_t Machine::storedSteps(int row) const { return row >= 0 && row < 6 ? memory.lamps(row, 0xFFFF) : 0; }

} // namespace deeko
