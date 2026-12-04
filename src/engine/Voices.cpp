#include "Voices.h"

#include <algorithm>
#include <cmath>

#include "Circuits.h"

namespace deeko {

static constexpr int kSleepSamples = (int)(0.05 * kSimRate);
static constexpr double kQuiet = 1e-4, kLineMove = 0.1, kOpen = 1e9, kHigh = 1e3, kHalfSupply = 6.0;

bool VoiceBlock::prepare(std::string_view netlist, const std::vector<PartOverride>& ov, std::string* err)
{
    ok = false;
    sleeping = true;
    if (!c.load(netlist, kSimRate, ov, err)) return false;
    trig = c.source("VTRIG");
    rtrig = c.resistor("RTRIG");
    o1 = c.node("out");
    if (trig < 0 || rtrig < 0 || o1 < 0) { if (err) *err = "no VTRIG, RTRIG or out node"; return false; }
    nz = c.source("VNOISE");
    o2 = c.node("out2");
    roll = { c.resistor("RDW901a"), c.resistor("RDW901b"), 470e3 };
    if (roll.top >= 0 && roll.bottom >= 0) setPot(c, roll, speed);
    ohms = kOpen;
    lineRef = 0;
    c.setResistance(rtrig, ohms, Change::Step); // (reset() clears the marks)
    c.setSource(trig, 0, Change::Step);
    c.reset();
    if (!c.dcConverged()) { if (err) *err = "DC operating point did not converge"; return false; }
    ok = true;
    wake();
    return true;
}

void VoiceBlock::setTrigger(double lineVolts, bool selected, Change kind)
{
    if (!ok) return;
    const double r = !selected ? kOpen : lineVolts > kHalfSupply ? kHigh : kLowOhms;
    if (r != ohms) {                           // the switch moved, or the line crossed 6 V
        c.setResistance(rtrig, r, Change::Step);
        ohms = r;
        lineRef = lineVolts;
        wake();
    } else if (selected && std::fabs(lineVolts - lineRef) > kLineMove) {
        lineRef = lineVolts;
        wake();
    }
    c.setSource(trig, lineVolts, selected ? kind : Change::Smooth);   // released: RTRIG open, no breakpoint
}

void VoiceBlock::setNoise(double volts)
{
    if (ok && nz >= 0) c.setSource(nz, volts, Change::Smooth);
}

void VoiceBlock::setSpeed(double trackFraction)
{
    if (trackFraction == speed) return;
    speed = trackFraction;
    if (ok && roll.top >= 0 && roll.bottom >= 0) { setPot(c, roll, speed); wake(); }
}

void VoiceBlock::step()
{
    if (sleeping) return;
    c.step();
    const double a = c.v(o1), b = c.v(o2);
    lo1 = std::min(lo1, a); hi1 = std::max(hi1, a);
    lo2 = std::min(lo2, b); hi2 = std::max(hi2, b);
    if (quiet == 0 || hi1 - lo1 >= kQuiet || hi2 - lo2 >= kQuiet) { // a new band starts at this sample
        lo1 = hi1 = a;
        lo2 = hi2 = b;
        quiet = 0;
    }
    if (++quiet >= kSleepSamples) sleeping = true;
}

bool Voices::prepare(std::string* err)
{
    for (int v = 0; v < kVoices; ++v) {
        const std::string_view text = circuitText(kNetlist[v]);
        if (text.empty()) {
            if (err) *err = std::string(kNetlist[v]) + ": no netlist (circuits/" + kNetlist[v] + ".cir)";
            return false;
        }
        if (!b[v].prepare(text, {}, err)) {
            if (err) *err = std::string(kNetlist[v]) + ": " + *err;
            return false;
        }
    }
    return true;
}

long long Voices::capHits() const
{
    long long n = 0;
    for (const VoiceBlock& v : b) if (v.loaded()) n += v.circuit().capHits();
    return n;
}

bool Voices::noiseAsleep() const
{
    for (const VoiceBlock& v : b) if (v.usesNoise() && !v.asleep()) return false;
    return true;
}

} // namespace deeko
