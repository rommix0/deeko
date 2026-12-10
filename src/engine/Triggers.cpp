#include "Triggers.h"

#include "Circuits.h"

namespace deeko {

static constexpr double kVoh = 3.4;          // SN7474 output high (typical, TI datasheet)
static constexpr double kHalfSupply = 6.0;

bool Triggers::prepare(std::string* err)
{
    if (!c.load(circuitText("triggers"), kSimRate, {}, err)) return false;
    for (int r = 0; r < 6; ++r) {
        src[r] = c.source("VQ" + std::to_string(r + 1));
        line[r] = c.node("t" + std::to_string(r + 1));
    }
    c.reset();
    if (!c.dcConverged()) { if (err) *err = "triggers: DC operating point did not converge"; return false; }
    for (int v = 0; v < kVoices; ++v) prev[v] = voiceVolts((Voice)v);
    // Every row line high, on a copy so c stays as reset: each pair's line-high volts.
    Circuit probe;
    if (!probe.load(circuitText("triggers"), kSimRate, {}, err)) return false;
    for (int r = 0; r < 6; ++r) probe.setSource(src[r], kVoh, Change::Step);
    probe.reset();
    if (!probe.dcConverged()) { if (err) *err = "triggers: line-high DC point did not converge"; return false; }
    for (int r = 0; r < 6; ++r) { lo[r] = c.v(line[r]); hi[r] = probe.v(line[r]); }
    up = 0;
    return true;
}

void Triggers::setRowLines(uint8_t lines)
{
    edges = 0;
    for (int r = 0; r < 6; ++r) {
        const double v = (lines >> r & 1) ? kVoh : 0.0;
        if (v == c.sourceValue(src[r])) continue;
        c.setSource(src[r], v, Change::Step);  // a TTL edge
        edges |= (uint8_t)(1u << r);
    }
}

void Triggers::setSelect(int pair, bool upper, bool lower)
{
    sel[pair][0] = upper;
    sel[pair][1] = lower;
}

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
