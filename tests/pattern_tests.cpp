// Pattern memory tests: the bank and its byte format; the machine playing the bank.
#include <cstdint>
#include <string>
#include <vector>

#include "harness.h"
#include "Pattern.h"
using namespace deeko;

namespace {
PatternBank filledBank(int playing)
{
    PatternBank b;
    for (int s = 0; s < PatternBank::kSlots; ++s)
        for (int r = 0; r < 6; ++r) b.slot[s].row[r] = uint16_t(0x1111 * (s + 1) ^ (r << 12) ^ s);
    b.playing = playing;
    return b;
}

bool sameBank(const PatternBank& a, const PatternBank& b) { return a.slot == b.slot && a.playing == b.playing; }
} // namespace

TEST(test_bank_round_trip)
{
    const PatternBank b = filledBank(11);
    const auto bytes = saveBank(b);
    PatternBank c;
    CHECK(loadBank(c, bytes.data(), bytes.size()), "a saved block loads");
    for (int s = 0; s < PatternBank::kSlots; ++s) CHECK(c.slot[s] == b.slot[s], "slot " + std::to_string(s));
    CHECK(c.playing == 11, "the playing slot");
}

TEST(test_bank_format)
{
    PatternBank b;
    b.playing = 3;
    b.slot[2].row[4] = 0xA55A;
    const auto bytes = saveBank(b);
    CHECK(bytes.size() == 198, "198 bytes");
    CHECK(bytes[0] == 'D' && bytes[1] == 'K' && bytes[2] == 'P' && bytes[3] == 'M', "magic");
    CHECK(bytes[4] == 1, "version 1");
    CHECK(bytes[5] == 3, "the playing slot");
    const size_t at = 6 + (2 * 6 + 4) * 2;
    CHECK(bytes[at] == 0x5A && bytes[at + 1] == 0xA5, "slot 2 row 4, little-endian");
    int others = 0;
    for (size_t i = 6; i < bytes.size(); ++i) others += (i != at && i != at + 1 && bytes[i] != 0);
    CHECK(others == 0, "every other grid byte is 0");
}

TEST(test_bank_rejects_bad_blocks)
{
    const auto good = saveBank(filledBank(9));
    struct Bad { const char* what; std::vector<uint8_t> bytes; };
    std::vector<Bad> bad;
    auto variant = [&](const char* what, size_t at, uint8_t v) {
        std::vector<uint8_t> b(good.begin(), good.end());
        b[at] = v;
        bad.push_back({ what, b });
    };
    bad.push_back({ "size 197", std::vector<uint8_t>(good.begin(), good.end() - 1) });
    std::vector<uint8_t> longer(good.begin(), good.end());
    longer.push_back(0);
    bad.push_back({ "size 199", longer });
    variant("magic DKPX", 3, 'X');
    variant("version 0", 4, 0);
    variant("version 2", 4, 2);
    variant("playing slot 16", 5, 16);
    for (const Bad& x : bad) {
        PatternBank target;
        for (int s = 0; s < PatternBank::kSlots; ++s)
            for (int r = 0; r < 6; ++r) target.slot[s].row[r] = uint16_t(0x0F0F + s * 7 + r);
        target.playing = 5;
        const PatternBank before = target;
        CHECK(!loadBank(target, x.bytes.data(), x.bytes.size()), std::string(x.what) + " is rejected");
        CHECK(sameBank(target, before), std::string(x.what) + " leaves the bank unchanged");
    }
}
