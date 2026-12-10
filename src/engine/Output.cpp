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
    static const char* const mixNames[kVoices] = { "R611", "R690", "R622", "R699", "R633", "R708",
                                                   "R640", "R726", "R650", "R736", "R661", "R742" };
    for (int v = 0; v < kVoices; ++v) mix[v] = c.resistor(mixNames[v]);
    mix2[0] = c.resistor("R651");
    mix2[1] = c.resistor("R743");
    outNode = c.node("out");
    for (int v = 0; v < kVoices; ++v) setLevel((Voice)v, levelRot[v]);
    setVolume(volRot);
    for (int v = 0; v < kVoices; ++v) setVoice((Voice)v, vin[v]);
    setVoice2(Snare, vin2[0]);
    setVoice2(RollingDrum, vin2[1]);
    c.reset();
    if (!c.dcConverged()) { if (err) *err = "output: DC operating point did not converge"; return false; }
    // Tr634's collector current at the DC point (C640 open: all of R678's) sets its gm; the Ebers-Moll model's
    // dIc/dVbe is Is e^(vbe/Vt) / Vt = (Ic + Is) / Vt, and Is (1e-14) is negligible beside Ic. tapModel's comment has
    // the rest.
    r678 = c.value("R678");
    const double gm = (c.v(c.node("vcc")) - c.v(c.node("c634"))) / r678 / kVt, bf = c.value("Q634");
    const double r676 = c.value("R676"), zin = bf / gm + (bf + 1) * r676;
    g675 = 1 / c.value("R675");
    rb = 1 / (1 / c.value("R677") + 1 / c.value("R674") + 1 / zin);
    gmEff = gm / (1 + gm * (1 + 1 / bf) * r676);
    c669 = c.value("C669");
    c640 = c.value("C640");
    rhp = c.value("R801") + c.value("R802");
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

// Small-signal, the supply and the other voices' outputs at AC ground. Each voice's wiper node w, eliminated: with
// G = its mixing resistors' conductances + the pot's top gt + bottom, it loads the bus by gt (G - gt) / G and injects
// gt / G times its resistors' currents. Tr634: ib = gm vbe / bf, ve = (ic + ib) R676, so the base looks like
// bf / gm + (bf + 1) R676 and ic = gm vb / (1 + gm (1 + 1/bf) R676); no Early effect, so the collector is a current
// source (the model's reverse junction carries ~1e-12 S).
bool Output::tapModel(TapModel& m) const
{
    if (outNode < 0) return false;
    double ybus = g675, inj[kVoices], inj2[kVoices];
    for (int v = 0; v < kVoices; ++v) {
        const int k2 = v == Snare ? 0 : v == RollingDrum ? 1 : -1;
        const double gmix = 1 / c.resistance(mix[v]), gmix2 = k2 < 0 ? 0 : 1 / c.resistance(mix2[k2]);
        const double gt = 1 / c.resistance(level[v].top), gb = 1 / c.resistance(level[v].bottom);
        const double g = gmix + gmix2 + gt + gb;
        ybus += gt * (g - gt) / g;
        inj[v] = gmix * gt / g;
        inj2[v] = gmix2 * gt / g;
    }
    for (int v = 0; v < kVoices; ++v) { m.a[v] = inj[v] / ybus; m.a2[v] = inj2[v] / ybus; }
    const double r1 = 1 / ybus + rb;                       // C669's series loop
    m.tau1 = r1 * c669;
    m.k1 = -gmEff * r678 * rb / r1;
    const double rp = 1 / (1 / c.resistance(volume.bottom) + 1 / rhp);
    const double r2 = r678 + c.resistance(volume.top) + rp; // C640's series loop
    m.tau2 = r2 * c640;
    m.k2 = rp / r2;
    return true;
}

} // namespace deeko
