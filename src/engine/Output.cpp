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
    for (int v = 0; v < kVoices; ++v) {
        const std::string pot = "RDW90" + std::to_string(kPairOf[v] + 2) + "_" + std::to_string(v + 1);
        level[v] = { c.resistor(pot + "a"), c.resistor(pot + "b"), 50e3 };
    }
    volume = { c.resistor("RVOLa"), c.resistor("RVOLb"), 100e3 };
    outNode = c.node("out");
    for (int v = 0; v < kVoices; ++v) setLevel((Voice)v, levelRot[v]);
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
void Output::setLevel(Voice v, double rot)
{
    levelRot[v] = rot;
    if (outNode >= 0) setPot(c, level[v], taperLin(rot));
}

void Output::setVolume(double rot)
{
    volRot = rot;
    if (outNode >= 0) setPot(c, volume, taperLin(rot));
}

void Output::step() { c.step(); }

} // namespace deeko
