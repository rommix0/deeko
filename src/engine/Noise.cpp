#include "Noise.h"

#include "Circuits.h"

namespace deeko {

bool Noise::prepare(std::string* err, uint64_t seed, const std::vector<PartOverride>& ov)
{
    if (!c.load(circuitText("noise"), kSimRate, ov, err)) return false;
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
    c.setSource(src, level * gen.next());
    c.step();
}

} // namespace deeko
