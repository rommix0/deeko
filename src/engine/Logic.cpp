#include "Logic.h"

namespace deeko {

void SN7493::reset(bool r01, bool r02)
{
    held = r01 && r02;
    if (held) q = 0;
}

void SN7493::clockA(bool level)
{
    if (prevA && !level && !held) q ^= 1;
    prevA = level;
}

void SN7493::clockB(bool level)
{
    if (prevB && !level && !held) q = (q & 1) | (((((q >> 1) + 1) & 7)) << 1);
    prevB = level;
}

uint16_t sn74154(uint8_t abcd, bool g1, bool g2)
{
    if (g1 || g2) return 0xFFFF;
    return (uint16_t)~(1u << (abcd & 15));
}

bool sn7420(bool a, bool b, bool c, bool d) { return !(a && b && c && d); }

void SN7474Half::set(bool clockLevel, bool d, bool preN, bool clrN)
{
    both = !preN && !clrN;
    if (!preN) q = true;
    else if (!clrN) q = false;
    else if (!prevClk && clockLevel) q = d;
    prevClk = clockLevel;
}

} // namespace deeko
