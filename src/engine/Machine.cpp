#include "Machine.h"

#include <algorithm>
#include <bit>

#include "Circuits.h"

namespace deeko {

bool Machine::prepare(double hostSr, std::string* err)
{
    // The parts keep their own pot and switch settings across a load; apply() fills them in the first time.
    apply(ctl, true);
    if (!clock.prepare(err) || !triggers.prepare(err) || !noise.prepare(err) || !voices.prepare(err)) return false;
    noise.setLevel(kNoiseLevel);
    if (!prepareOutput(err)) return false;
    rs.prepare(hostSr);
    counter.clock(clock.ck());
    nFired = 0;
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
        voices[RollingDrum].setSpeed(clock.speedHalf()); // the ganged half, Dw901/1
    }
    if (all || c.volume != ctl.volume) output.setVolume(c.volume);
    for (int p = 0; p < 6; ++p) {
        if (all || c.rowLevel[p] != ctl.rowLevel[p]) output.setRowLevel(p, c.rowLevel[p]);
        if (all || c.select[p][0] != ctl.select[p][0] || c.select[p][1] != ctl.select[p][1])
            triggers.setSelect(p, c.select[p][0], c.select[p][1]);
    }
    if (all || c.timeSig != ctl.timeSig) counter.setTimeSig(c.timeSig);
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
    case PanelEvent::Start: counter.setRunning(true); break;
    case PanelEvent::Stop: counter.setRunning(false); break;
    }
}

void Machine::process(float* main, int n, const PanelEvent* ev, int nEv)
{
    nFired = 0;
    int e = 0;
    for (int i = 0; i < n; ++i) {
        for (; e < nEv && std::clamp(ev[e].offset, 0, n - 1) <= i; ++e) event(ev[e]);
        for (int k = rs.need(); k > 0; --k) {
            if (clock.step()) counter.clock(clock.ck());
            triggers.setRowLines(memory.rowLines(counter.stepLines()));
            triggers.step();
            for (uint16_t up = triggers.rose(); up && nFired < kMaxFired; up &= up - 1)
                fired[(size_t)nFired++] = { i, (Voice)std::countr_zero(up) };
            for (int v = 0; v < kVoices; ++v)
                voices[(Voice)v].setTrigger(triggers.lineVolts((Voice)v), triggers.selected((Voice)v),
                                            triggers.edge((Voice)v) ? Change::Step : Change::Smooth);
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
}

uint16_t Machine::stepLamps(int row) const
{
    return row >= 0 && row < 6 ? memory.lamps(row, counter.stepLines()) : 0;
}

uint16_t Machine::storedSteps(int row) const { return row >= 0 && row < 6 ? memory.lamps(row, 0xFFFF) : 0; }

} // namespace deeko
