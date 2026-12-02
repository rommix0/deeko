#include "Voices.h"

#include <cmath>

#include "Circuits.h"

namespace deeko {

static constexpr int kSleepSamples = (int)(0.05 * kSimRate);
static constexpr double kQuiet = 1e-4, kLineMove = 0.1, kOpen = 1e9, kHigh = 1e3, kHalfSupply = 6.0;

bool VoiceBlock::prepare(std::string_view netlist, const std::vector<PartOverride>& ov, std::string* err)
{
    ok = false;
    sleeping = true;
    rest1 = rest2 = 0;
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
    c.setResistance(rtrig, ohms);
    c.setSource(trig, 0);
    c.reset();
    if (!c.dcConverged()) { if (err) *err = "DC operating point did not converge"; return false; }
    rest1 = c.v(o1);
    rest2 = c.v(o2);
    quiet = 0;
    ok = true;
    sleeping = false;
    return true;
}

void VoiceBlock::setTrigger(double lineVolts, bool selected)
{
    if (!ok) return;
    const double r = !selected ? kOpen : lineVolts > kHalfSupply ? kHigh : kLowOhms;
    if (r != ohms || std::fabs(lineVolts - lineRef) > kLineMove) {
        if (r != ohms) c.setResistance(rtrig, r);
        ohms = r;
        lineRef = lineVolts;
        quiet = 0;
        sleeping = false;
    }
    c.setSource(trig, lineVolts);
}

void VoiceBlock::setNoise(double volts)
{
    if (ok && nz >= 0) c.setSource(nz, volts);
}

void VoiceBlock::setSpeed(double trackFraction)
{
    if (trackFraction == speed) return;
    speed = trackFraction;
    if (ok && roll.top >= 0 && roll.bottom >= 0) setPot(c, roll, speed);
}

void VoiceBlock::step()
{
    if (sleeping) return;
    c.step();
    if (std::fabs(c.v(o1) - rest1) < kQuiet && std::fabs(c.v(o2) - rest2) < kQuiet) {
        if (++quiet >= kSleepSamples) sleeping = true;
    } else {
        quiet = 0;
    }
}

bool Voices::prepare(std::string* err)
{
    for (int v = 0; v < kVoices; ++v) {
        const std::string_view text = circuitText(kNetlist[v]);
        if (text.empty()) continue;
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
