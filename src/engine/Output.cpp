#include "Output.h"

#include "Circuits.h"

namespace deeko {

bool Output::prepare(std::string* err)
{
    if (!c.load(circuitText("output"), kSimRate, {}, err)) return false;
    static const char* const names[kVoices] = { "VBD", "VBK1", "VTB1", "VBK2", "VCLV", "VTRI",
                                                "VCH", "VTB2", "VSN", "VCY2", "VCY1", "VRD" };
    for (int v = 0; v < kVoices; ++v) src[v] = c.source(names[v]);
    src2[0] = c.source("VSN2");
    src2[1] = c.source("VRD2");
    for (int p = 0; p < 6; ++p) {
        const std::string pot = "RDW90" + std::to_string(p + 2);
        row[p] = { c.resistor(pot + "a"), c.resistor(pot + "b"), 25e3 };
    }
    volume = { c.resistor("RVOLa"), c.resistor("RVOLb"), 100e3 };
    outNode = c.node("out");
    for (int p = 0; p < 6; ++p) setRowLevel(p, rowRot[p]);
    setVolume(volRot);
    for (int v = 0; v < kVoices; ++v) setVoice((Voice)v, vin[v]);
    setVoice2(Snare, vin2[0]);
    setVoice2(RollingDrum, vin2[1]);
    c.reset();
    if (!c.dcConverged()) { if (err) *err = "output: DC operating point did not converge"; return false; }
    return true;
}

void Output::setVoice(Voice v, double volts)
{
    vin[v] = volts;
    if (outNode >= 0) c.setSource(src[v], volts, Change::Smooth);   // a sampled signal
}

void Output::setVoice2(Voice v, double volts)
{
    if (v != Snare && v != RollingDrum) return;
    const int k = v == RollingDrum;
    vin2[k] = volts;
    if (outNode >= 0) c.setSource(src2[k], volts, Change::Smooth);
}

// Each pot's top is its bus (or C640) end: rotation 1 puts the wiper there.
void Output::setRowLevel(int pair, double rot)
{
    rowRot[pair] = rot;
    if (outNode >= 0) setPot(c, row[pair], taperLin(rot));
}

void Output::setVolume(double rot)
{
    volRot = rot;
    if (outNode >= 0) setPot(c, volume, taperLin(rot));
}

void Output::step() { c.step(); }

} // namespace deeko
