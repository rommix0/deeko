#include "Triggers.h"

#include "Circuits.h"

namespace deeko {

static constexpr double kVoh = 3.4;          // SN7474 output high (typical, TI datasheet)
static constexpr double kHalfSupply = 6.0;

bool Triggers::prepare(std::string* err)
{
    if (!c.load(circuitText("triggers"), kSimRate, {}, err)) return false;
    for (int v = 0; v < kVoices; ++v) {
        src[v] = c.source("VQ" + std::to_string(v + 1));
        line[v] = c.node("t" + std::to_string(v + 1));
    }
    c.reset();
    if (!c.dcConverged()) { if (err) *err = "triggers: DC operating point did not converge"; return false; }
    for (int v = 0; v < kVoices; ++v) prev[v] = voiceVolts((Voice)v);
    // Every row line high, on a copy so c stays as reset: each voice's line-high volts.
    Circuit probe;
    if (!probe.load(circuitText("triggers"), kSimRate, {}, err)) return false;
    for (int v = 0; v < kVoices; ++v) probe.setSource(src[v], kVoh, Change::Step);
    probe.reset();
    if (!probe.dcConverged()) { if (err) *err = "triggers: line-high DC point did not converge"; return false; }
    for (int v = 0; v < kVoices; ++v) { lo[v] = c.v(line[v]); hi[v] = probe.v(line[v]); }
    up = 0;
    return true;
}

void Triggers::setRowLines(uint16_t lines)
{
    edges = 0;
    for (int r = 0; r < kVoices; ++r) {
        const double v = (lines >> r & 1) ? kVoh : 0.0;
        if (v == c.sourceValue(src[r])) continue;
        c.setSource(src[r], v, Change::Step);  // a TTL edge
        edges |= (uint16_t)(1u << r);
    }
}

void Triggers::setOn(Voice v, bool o) { on[v] = o; }

double Triggers::voiceVolts(Voice v) const
{
    return selected(v) ? lineVolts(v) : 0.0;
}

void Triggers::step()
{
    c.step();
    up = 0;
    for (int v = 0; v < kVoices; ++v) {
        const double x = voiceVolts((Voice)v);
        if (prev[v] <= kHalfSupply && x > kHalfSupply) up |= (uint16_t)(1u << v);
        prev[v] = x;
    }
}

} // namespace deeko
