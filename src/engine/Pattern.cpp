#include "Pattern.h"

namespace deeko {

namespace {
constexpr uint8_t kMagic[4] = { 'D', 'K', 'P', 'M' };
constexpr uint8_t kVersion = 2;
constexpr size_t kHeader = 6;
} // namespace

std::array<uint8_t, kBankBytes> saveBank(const PatternBank& b)
{
    std::array<uint8_t, kBankBytes> out {};
    for (int i = 0; i < 4; ++i) out[(size_t)i] = kMagic[i];
    out[4] = kVersion;
    out[5] = (uint8_t)b.playing;
    size_t at = kHeader;
    for (const Grid& g : b.slot)
        for (uint16_t r : g.row) {
            out[at++] = uint8_t(r & 0xFF);
            out[at++] = uint8_t(r >> 8);
        }
    return out;
}

bool loadBank(PatternBank& b, const uint8_t* p, size_t n)
{
    if (!p || n != kBankBytes) return false;
    for (int i = 0; i < 4; ++i)
        if (p[i] != kMagic[i]) return false;
    if (p[4] != kVersion || p[5] >= PatternBank::kSlots) return false;
    b.playing = p[5];
    size_t at = kHeader;
    for (Grid& g : b.slot)
        for (uint16_t& r : g.row) {
            r = uint16_t(p[at] | p[at + 1] << 8);
            at += 2;
        }
    return true;
}

} // namespace deeko
