// Pattern memory: a bank of 16 grids standing in for the original's punched cards. Machine keeps the playing
// slot's grid live in the step memory's flip-flops; the bank holds the slots as plain bits.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace deeko {

struct Grid {
    uint16_t row[6] {}; // rows A-F; bit k = step k+1 set
    bool operator==(const Grid&) const = default;
};

struct PatternBank {
    static constexpr int kSlots = 16;
    std::array<Grid, kSlots> slot {};
    int playing = 0;
};

// Version 1: "DKPM", the version byte, the playing slot, then slot 0 row 0 .. slot 15 row 5, 16-bit little-endian.
constexpr size_t kBankBytes = 198;
std::array<uint8_t, kBankBytes> saveBank(const PatternBank& b);
// All or nothing: a wrong size, magic or version (anything but 1), or a playing slot above 15 returns false and
// leaves b as it was.
bool loadBank(PatternBank& b, const uint8_t* p, size_t n);

} // namespace deeko
