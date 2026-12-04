#include "Noise.h"

#include "Circuits.h"

namespace deeko {

bool Noise::loadValues(std::vector<PartOverride>& out, std::string* err, std::string_view voice,
                       const std::vector<PartOverride>& voiceOv)
{
    out.clear();
    for (const NoiseLoad& l : kNoiseLoads) {
        double v = 0;
        if (!netlistValue(circuitText(l.voice), l.part, v)) {
            if (err) *err = std::string("noise: no ") + l.part + " in " + l.voice + ".cir (for its load " + l.load + ")";
            return false;
        }
        if (voice == l.voice) for (const PartOverride& o : voiceOv) if (o.name == l.part) v = o.value;
        out.push_back({ l.load, v });
    }
    return true;
}

bool Noise::prepare(std::string* err, uint64_t seed, const std::vector<PartOverride>& ov, std::string_view voice,
                    const std::vector<PartOverride>& voiceOv)
{
    std::vector<PartOverride> all;
    if (!loadValues(all, err, voice, voiceOv)) return false;
    all.insert(all.end(), ov.begin(), ov.end());
    if (!c.load(circuitText("noise"), kSimRate, all, err)) return false;
    src = c.source("INZ");
    out = c.node("noise");
    gen.seed(seed);
    c.reset();
    if (!c.dcConverged()) { if (err) *err = "noise: DC operating point did not converge"; return false; }
    rest = c.v(out);
    return true;
}

void Noise::step()
{
    c.setSource(src, level * gen.next(), Change::Smooth);
    c.step();
}

} // namespace deeko
