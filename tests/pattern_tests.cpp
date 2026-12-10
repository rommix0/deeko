// Pattern memory tests: the bank and its byte format; the machine playing the bank.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "harness.h"
#include "Handoff.h"
#include "Machine.h"
#include "Pattern.h"
using namespace deeko;

namespace {
PatternBank filledBank(int playing)
{
    PatternBank b;
    for (int s = 0; s < PatternBank::kSlots; ++s)
        for (int r = 0; r < kVoices; ++r) b.slot[s].row[r] = uint16_t(0x1111 * (s + 1) ^ (r << 12) ^ s);
    b.playing = playing;
    return b;
}

bool sameBank(const PatternBank& a, const PatternBank& b) { return a.slot == b.slot && a.playing == b.playing; }
} // namespace

// Version 2 (sections, 2026-12-09): twelve rows a slot, 390 bytes.
TEST(test_bank_v2_roundtrip)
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
    b.slot[2].row[11] = 0xA55A;
    const auto bytes = saveBank(b);
    CHECK(bytes.size() == 390, "390 bytes");
    CHECK(bytes[0] == 'D' && bytes[1] == 'K' && bytes[2] == 'P' && bytes[3] == 'M', "magic");
    CHECK(bytes[4] == 2, "version 2");
    CHECK(bytes[5] == 3, "the playing slot");
    const size_t at = 6 + (2 * 12 + 11) * 2;
    CHECK(bytes[at] == 0x5A && bytes[at + 1] == 0xA5, "slot 2 row 11, little-endian");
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
    bad.push_back({ "size 389", std::vector<uint8_t>(good.begin(), good.end() - 1) });
    std::vector<uint8_t> longer(good.begin(), good.end());
    longer.push_back(0);
    bad.push_back({ "size 391", longer });
    variant("magic DKPX", 3, 'X');
    variant("version 0", 4, 0);
    variant("version 1", 4, 1);
    variant("version 3", 4, 3);
    variant("playing slot 16", 5, 16);
    for (const Bad& x : bad) {
        PatternBank target;
        for (int s = 0; s < PatternBank::kSlots; ++s)
            for (int r = 0; r < kVoices; ++r) target.slot[s].row[r] = uint16_t(0x0F0F + s * 7 + r);
        target.playing = 5;
        const PatternBank before = target;
        CHECK(!loadBank(target, x.bytes.data(), x.bytes.size()), std::string(x.what) + " is rejected");
        CHECK(sameBank(target, before), std::string(x.what) + " leaves the bank unchanged");
    }
}

// ---- The machine playing the bank. Steps are indexes 0-15, as PanelEvent::step and currentStep() count them.

namespace {
std::unique_ptr<Machine> prepared(const Controls& c = {})
{
    auto m = std::make_unique<Machine>();
    m->setControls(c);
    std::string err;
    CHECK(m->prepare(48000, &err), "prepare: " + err);
    return m;
}

void run(Machine& m, std::vector<PanelEvent> ev = {}, int n = 16)
{
    std::vector<float> out((size_t)n);
    m.process(out.data(), nullptr, n, ev.data(), (int)ev.size());
}

PanelEvent selectSlot(int slot, int at = 0)
{
    PanelEvent e { at, PanelEvent::SelectSlot };
    e.slot = slot;
    return e;
}

PanelEvent copySlot(int from, int to)
{
    PanelEvent e { 0, PanelEvent::CopySlot };
    e.slot = from;
    e.to = to;
    return e;
}

void setCell(Machine& m, int row, int step)
{
    run(m, { { 0, PanelEvent::Step, row, step, true }, { 1, PanelEvent::Step, row, step, false } });
}

// BASS DRUM and SNARE on; slot 1 holds BASS DRUM's step 0, slot 0 SNARE's step 3; slot 0 plays, stopped.
Controls barControls(int sig)
{
    Controls c;
    c.speed = 1.0f;
    c.timeSig = sig;
    c.on[BassDrum] = c.on[Snare] = true;
    for (float& l : c.level) l = 1;
    return c;
}

std::unique_ptr<Machine> barMachine(int sig)
{
    auto m = prepared(barControls(sig));
    run(*m, { selectSlot(1) });
    setCell(*m, 0, 0);
    run(*m, { selectSlot(0) });
    setCell(*m, Snare, 3);
    return m;
}

struct Abs { long long at; Voice voice; bool operator==(const Abs&) const = default; };
} // namespace

// A version-1 block (six rows a slot, 198 bytes, as piece 3 saved it) isn't converted: it is refused like any other bad
// block, and the bank stays as it was. Nothing was saved with version 1 (the user, 2026-12-09).
TEST(test_bank_v1_refused)
{
    std::vector<uint8_t> v1(198, 0);
    v1[0] = 'D'; v1[1] = 'K'; v1[2] = 'P'; v1[3] = 'M'; v1[4] = 1; v1[5] = 2;
    v1[6] = 0x01;
    PatternBank target = filledBank(7);
    const PatternBank before = target;
    CHECK(!loadBank(target, v1.data(), v1.size()), "a 198-byte version-1 block is refused");
    CHECK(sameBank(target, before), "and leaves the bank as it was");
    auto m = prepared();
    setCell(*m, 3, 3);
    CHECK(!m->loadBank(v1.data(), v1.size()), "the machine refuses it too");
    CHECK(m->storedSteps(3) == 1u << 3 && m->playingSlot() == 0, "and keeps its grid");
}

// ---- Sections (2026-12-09): twelve rows, each its own voice's; each voice's on/off.

namespace {
Controls allOn(float speed = 0.9046f)
{
    Controls c;
    c.speed = speed;
    for (int v = 0; v < kVoices; ++v) { c.on[v] = true; c.level[v] = 1; }
    return c;
}

std::vector<Voice> firedVoices(const Machine& m)
{
    int count = 0;
    const Fired* f = m.lastTriggers(count);
    std::vector<Voice> v;
    for (int i = 0; i < count; ++i) v.push_back(f[i].voice);
    return v;
}
} // namespace

// Under HOLD every step line is high, stopped too, so a set cell raises its row's line at once: a cell set in row v
// fires voice v and no other, for each of the twelve.
TEST(test_rows_twelve_each_voice_own_row)
{
    Controls c = allOn();
    c.hold = true;
    auto m = prepared(c);
    run(*m, {}, 4800);
    for (int v = 0; v < kVoices; ++v) {
        std::vector<float> out(4800);
        const PanelEvent ev[] = { { 0, PanelEvent::Step, v, 5, true }, { 1, PanelEvent::Step, v, 5, false } };
        m->process(out.data(), nullptr, (int)out.size(), ev, 2);
        const std::vector<Voice> f = firedVoices(*m);
        CHECK(f.size() == 1 && f[0] == (Voice)v, "row " + std::to_string(v) + " fires its voice only (" + std::to_string(f.size()) + " fired)");
        CHECK(m->storedSteps(v) == 1u << 5, "row " + std::to_string(v) + ": its cell set");
    }
    for (int r : { -1, 12 }) {
        run(*m, { { 0, PanelEvent::Step, r, 0, true }, { 1, PanelEvent::Step, r, 0, false } }, 64);
        CHECK(firedVoices(*m).empty(), "row " + std::to_string(r) + " is out of range");
    }
}

// HOLD (all step lines high): each of the twelve rows with set cells fires its voice once, running or not.
TEST(test_hold_fires_each_row_once)
{
    auto m = prepared(allOn());
    for (int v = 0; v < kVoices; ++v) { setCell(*m, v, v); setCell(*m, v, 15 - v); }
    Controls c = allOn();
    c.hold = true;
    m->setControls(c);
    int count[kVoices] {};
    for (int b = 0; b < 200; ++b) {   // about 2 s, twelve steps or more
        run(*m, b == 0 ? std::vector<PanelEvent> { { 0, PanelEvent::Start } } : std::vector<PanelEvent> {}, 512);
        for (Voice v : firedVoices(*m)) ++count[v];
    }
    for (int v = 0; v < kVoices; ++v) CHECK(count[v] == 1, "voice " + std::to_string(v) + " fired " + std::to_string(count[v]) + " times");
}

// A voice that is off isn't connected: its row's cells fire nothing and the output is the one without them, every voice
// off (the cells are set once the voices sleep, 0.2 s after prepare), to within 1e-9: the output stage's last bits
// cycle at rest (3.5e-12 peak to peak), and setting the cells moves START by a few samples. On, the same row fires.
TEST(test_off_silences_row)
{
    auto render = [](const Controls& c, int row) {
        auto m = prepared(c);
        run(*m, {}, 9600);
        if (row >= 0) for (int k = 0; k < 16; k += 3) setCell(*m, row, k);
        run(*m, { { 0, PanelEvent::Start } }, 1);
        std::vector<float> out(512 * 94);   // about 1 s
        int fired = 0;
        for (int pos = 0; pos < (int)out.size(); pos += 512) {
            m->process(out.data() + pos, nullptr, 512, nullptr, 0);
            fired += (int)firedVoices(*m).size();
        }
        return std::make_pair(fired, out);
    };
    Controls off = allOn();
    for (bool& o : off.on) o = false;
    const auto none = render(off, -1);
    for (int v = 0; v < kVoices; ++v) {
        const auto a = render(off, v);
        CHECK(a.first == 0, "voice " + std::to_string(v) + " off: nothing fires");
        double diff = 0;
        for (size_t i = 0; i < a.second.size(); ++i) diff = std::max(diff, (double)std::fabs(a.second[i] - none.second[i]));
        CHECK(diff <= 1e-9, "voice " + std::to_string(v) + " off: the output as without its cells: " + std::to_string(diff));
        Controls on = off;
        on.on[v] = true;
        CHECK(render(on, v).first > 0, "voice " + std::to_string(v) + " on: its row fires");
    }
}

TEST(test_slots_keep_their_grids)
{
    auto m = prepared();
    setCell(*m, 0, 0);
    run(*m, { selectSlot(1) });
    CHECK(m->playingSlot() == 1, "stopped: the switch lands at once");
    CHECK(m->storedSteps(0) == 0, "slot 1 starts empty");
    setCell(*m, 4, 3);
    run(*m, { selectSlot(0) });
    CHECK(m->storedSteps(0) == 1 && m->storedSteps(4) == 0, "slot 0's grid is back in the flip-flops");
    CHECK(m->slotSteps(1, 4) == 1u << 3, "slot 1 kept its edit");
    CHECK(m->slotSteps(0, 0) == 1, "the playing slot reads the flip-flops");
    run(*m, { selectSlot(-1), selectSlot(16) });
    CHECK(m->playingSlot() == 0, "out-of-range slots are ignored");
    CHECK(m->slotSteps(16, 0) == 0 && m->slotSteps(-1, 0) == 0 && m->slotSteps(0, 12) == 0 && m->slotSteps(0, -1) == 0,
          "out of range reads 0");
}

TEST(test_switch_lands_at_bar_end)
{
    for (int sig : { 16, 12 }) {
        const std::string at = " (time signature " + std::to_string(sig) + ")";
        auto m = barMachine(sig);
        run(*m, { { 0, PanelEvent::Start } }, 1);
        bool picked = false, wrapped = false, waitOk = true, landOk = false, bassStepOk = false;
        int snares = 0, bassBefore = 0;
        long long firstBass = -1;
        for (long long i = 0; i < 48000LL * 6 && firstBass < 0; ++i) {
            std::vector<PanelEvent> ev;
            if (!picked && m->currentStep() == 1) { ev.push_back(selectSlot(1)); picked = true; }
            run(*m, ev, 1);
            if (picked && !wrapped) {
                if (m->currentStep() == 0) {
                    wrapped = true;
                    landOk = m->playingSlot() == 1 && m->pendingSlot() == -1;
                } else if (m->pendingSlot() != 1 || m->playingSlot() != 0) waitOk = false;
            }
            int count = 0;
            const Fired* f = m->lastTriggers(count);
            for (int k = 0; k < count; ++k) {
                if (f[k].voice == Snare) ++snares;
                if (f[k].voice == BassDrum && !wrapped) ++bassBefore;
                if (f[k].voice == BassDrum && wrapped && firstBass < 0) {
                    firstBass = i;
                    bassStepOk = m->currentStep() == 0;
                }
            }
        }
        CHECK(picked && wrapped, "the bar wrapped after the pick" + at);
        CHECK(waitOk, "pending until the wrap, the old slot playing" + at);
        CHECK(landOk, "the switch lands on the wrap's sample" + at);
        CHECK(snares == 1, std::to_string(snares) + " snares: the old slot's step 3 plays out" + at);
        CHECK(bassBefore == 0, "no bass drum before the wrap" + at);
        CHECK(firstBass >= 0 && bassStepOk, "the new slot's step 0 fires on step 0" + at);
    }
}

TEST(test_switch_block_size_invariant)
{
    const long long pickAt = 2400; // within the bar's first steps
    auto render = [&](int block, long long n, long long* wrapAt) {
        auto m = barMachine(16);
        std::vector<Abs> fired;
        std::vector<float> out((size_t)n);
        for (long long pos = 0; pos < n; pos += block) {
            const int len = (int)std::min<long long>(block, n - pos);
            std::vector<PanelEvent> ev;
            if (pos == 0) ev.push_back({ 0, PanelEvent::Start });
            if (pickAt >= pos && pickAt < pos + len) ev.push_back(selectSlot(1, (int)(pickAt - pos)));
            m->process(out.data() + pos, nullptr, len, ev.data(), (int)ev.size());
            int count = 0;
            const Fired* f = m->lastTriggers(count);
            for (int k = 0; k < count; ++k) fired.push_back({ pos + f[k].offset, f[k].voice });
            if (wrapAt && *wrapAt < 0 && m->playingSlot() == 1) *wrapAt = pos;
        }
        return std::make_pair(fired, out);
    };
    long long wrapAt = -1;
    render(1, 48000LL * 4, &wrapAt);
    CHECK(wrapAt > pickAt, "the switch landed within 4 s");
    if (wrapAt < 0) return;
    const long long n = wrapAt + 4800;
    const auto ref = render(1, n, nullptr);
    bool bass = false;
    for (const Abs& a : ref.first) bass = bass || (a.voice == BassDrum && a.at >= wrapAt);
    CHECK(bass, "the new slot fired");
    for (int block : { 7, 512 }) {
        const auto r = render(block, n, nullptr);
        CHECK(r.first == ref.first, "block " + std::to_string(block) + ": the same triggers");
        CHECK(r.second == ref.second, "block " + std::to_string(block) + ": the same output");
    }
}

TEST(test_switch_pick_rules)
{
    auto m = prepared();
    run(*m, { { 0, PanelEvent::Start } });
    run(*m, { selectSlot(2, 0), selectSlot(3, 5) });
    CHECK(m->pendingSlot() == 3 && m->playingSlot() == 0, "the last pick wins");
    run(*m, { selectSlot(0) });
    CHECK(m->pendingSlot() == -1, "picking the playing slot cancels the pending one");
    for (int i = 0; i < 5; ++i) run(*m, { selectSlot(3) });
    CHECK(m->pendingSlot() == 3 && m->playingSlot() == 0, "a repeated pick stays pending");
    run(*m, { { 0, PanelEvent::Stop } });
    CHECK(m->playingSlot() == 3 && m->pendingSlot() == -1, "STOP lands the pending switch");
    run(*m, { selectSlot(4) });
    CHECK(m->playingSlot() == 4 && m->pendingSlot() == -1, "stopped: lands at once");
}

TEST(test_copy_slot)
{
    auto m = prepared();
    setCell(*m, 0, 0);
    run(*m, { copySlot(0, 5) });
    CHECK(m->slotSteps(5, 0) == 1, "copied from the flip-flops");
    CHECK(m->storedSteps(0) == 1 && m->playingSlot() == 0, "the playing slot unchanged");
    run(*m, { selectSlot(7) });
    setCell(*m, 2, 9);
    run(*m, { selectSlot(0) });
    run(*m, { copySlot(7, 0) });
    CHECK(m->storedSteps(2) == 1u << 9 && m->storedSteps(0) == 0, "onto the playing slot: the flip-flops at once");
    std::vector<uint16_t> before;
    for (int s = 0; s < 16; ++s)
        for (int r = 0; r < kVoices; ++r) before.push_back(m->slotSteps(s, r));
    run(*m, { copySlot(3, 3), copySlot(-1, 2), copySlot(2, 16), copySlot(16, 0) });
    std::vector<uint16_t> after;
    for (int s = 0; s < 16; ++s)
        for (int r = 0; r < kVoices; ++r) after.push_back(m->slotSteps(s, r));
    CHECK(after == before, "a copy onto itself or out of range changes nothing");
}

TEST(test_machine_bank_save_load)
{
    auto grids = [](const Machine& m) {
        std::vector<uint16_t> g;
        for (int s = 0; s < 16; ++s)
            for (int r = 0; r < kVoices; ++r) g.push_back(m.slotSteps(s, r));
        return g;
    };
    auto m = prepared();
    setCell(*m, 0, 0);
    run(*m, { selectSlot(1) });
    setCell(*m, 1, 1);
    run(*m, { selectSlot(2) });
    setCell(*m, 2, 2);
    run(*m, { { 0, PanelEvent::Start } });
    setCell(*m, 3, 3); // after the last switch, so only the flip-flops hold it
    run(*m, { selectSlot(6) });
    CHECK(m->pendingSlot() == 6, "a switch pending at save");
    const auto bytes = m->saveBank();
    auto m2 = prepared();
    CHECK(m2->loadBank(bytes.data(), bytes.size()), "the saved bank loads");
    CHECK(m2->playingSlot() == 2 && m2->pendingSlot() == -1, "the playing slot, no pending switch");
    CHECK(grids(*m2) == grids(*m), "every slot");
    CHECK(m2->storedSteps(2) == 1u << 2 && m2->storedSteps(3) == 1u << 3, "the flip-flops hold slot 2, late edit too");
    const auto kept = grids(*m2);
    CHECK(!m2->loadBank(bytes.data(), bytes.size() - 1), "a short block is rejected");
    CHECK(grids(*m2) == kept && m2->playingSlot() == 2, "and changes nothing");
    const auto before = grids(*m);
    CHECK(m->prepare(96000), "re-prepare");
    CHECK(grids(*m) == before && m->playingSlot() == 2 && m->pendingSlot() == 6, "re-prepare keeps the bank");
}

// A shorter time signature mid-bar resets the counter to step 0 at once (its reset reacts to level): that ends the
// bar too, so a pending switch lands there.
TEST(test_switch_lands_at_time_sig_reset)
{
    auto m = barMachine(16);
    run(*m, { { 0, PanelEvent::Start } }, 1);
    for (long long i = 0; i < 48000LL * 4 && m->currentStep() != 13; ++i) run(*m, {}, 1);
    run(*m, { selectSlot(1) }, 1);
    CHECK(m->currentStep() == 13 && m->pendingSlot() == 1, "at step 13 with a switch pending");
    m->setControls(barControls(12));
    CHECK(m->currentStep() == 0, "x12 resets the counter from step 13");
    CHECK(m->playingSlot() == 1 && m->pendingSlot() == -1, "the time signature's reset lands the switch");
}

// A re-prepare while running (the host changed rate or buffer size) restarts the clock; its power-up level must not
// count as a step. (Placed here for the machine helpers.)
TEST(test_reprepare_keeps_step)
{
    Controls c;
    c.speed = 0.9046f;
    c.on[BassDrum] = true;
    auto m = prepared(c);
    run(*m, { { 0, PanelEvent::Step, 0, 3, true }, { 1, PanelEvent::Step, 0, 3, false }, { 2, PanelEvent::Start } }, 3);
    for (long long i = 0; i < 48000LL * 4 && m->currentStep() != 5; ++i) run(*m, {}, 1);
    CHECK(m->currentStep() == 5, "reached step 5");
    for (double sr : { 48000.0, 96000.0 }) { // the same rate, then another
        for (long long i = 0; i < 48000LL * 4 && m->currentStep() != 5 + (sr > 48000); ++i) run(*m, {}, 1);
        const int at = m->currentStep();
        CHECK(m->prepare(sr), "re-prepare");
        run(*m, {}, 64);
        CHECK(m->currentStep() == at, "no extra step after the re-prepare, at " + std::to_string(m->currentStep()));
        for (long long i = 0; i < 48000LL * 4 && m->currentStep() == at; ++i) run(*m, {}, 1);
        CHECK(m->currentStep() == at + 1, "the next step follows");
    }
}

// ---- The panel's snapshot and the triple buffer.

TEST(test_panel_view)
{
    auto m = barMachine(16);   // slot 1: BASS DRUM's step 0; slot 0 (playing): SNARE's step 3
    PanelView v = m->view();
    CHECK(v.stored[Snare] == 0x0008 && v.stored[0] == 0, "stored: the playing slot's cells");
    CHECK(v.lamps[Snare] == 0 && v.lamps[0] == 0, "stopped: no lamp lit");
    CHECK(v.step == -1 && !v.running, "stopped");
    CHECK(v.playing == 0 && v.pending == -1, "slot 0 plays, nothing pending");
    CHECK(v.slotsUsed == 0x0003, "slots 0 and 1 hold cells");
    run(*m, { { 0, PanelEvent::Start } }, 1);
    // the step line is high only while the clock gates the decoder: wait for the lamp
    bool picked = false;
    for (long long i = 0; i < 48000LL * 2 && !(m->currentStep() == 3 && m->stepLamps(Snare)); ++i) {
        const bool pick = !picked && m->currentStep() == 1;
        picked |= pick;
        run(*m, pick ? std::vector<PanelEvent> { selectSlot(1) } : std::vector<PanelEvent> {}, 1);
    }
    CHECK(m->currentStep() == 3, "reached step 3 with its line high");
    v = m->view();
    CHECK(v.running && v.step == 3, "running at step 3");
    CHECK(v.lamps[Snare] == 0x0008 && v.lamps[0] == 0, "the lit lamp is the cell under the step line");
    CHECK(v.stored[Snare] == 0x0008, "stored unchanged");
    CHECK(v.playing == 0 && v.pending == 1, "slot 1 pending");
    CHECK(v.slotsUsed == 0x0003, "slotsUsed counts the playing slot from the step memory");
    for (int r = 0; r < kVoices; ++r)
        CHECK(v.lamps[r] == m->stepLamps(r) && v.stored[r] == m->storedSteps(r), "matches the accessors");
}

// The view's step is the step whose lines last rose (the gated CK's fall), not the counter, which moves on at CK's
// rise: one host sample before each trigger it shows the step before (-1 before the first), at the trigger the
// triggering step, and that step's cell is set in the trigger's row. Step k is set in row k % 12, every voice on, at
// the default SPEED (CK high about 80% of a step, so a counter-read view would lead by most of a step).
TEST(test_view_step_follows_the_sound)
{
    auto m = prepared(allOn());
    for (int k = 0; k < 16; ++k) setCell(*m, k % kVoices, k);
    CHECK(m->view().step == -1, "stopped: -1");
    run(*m, { { 0, PanelEvent::Start } }, 1);
    CHECK(m->view().step == -1, "started, before the first step's lines rise: -1");
    int prev = m->view().step, expect = 0, triggers = 0;
    bool ok = true;
    for (long long i = 0; i < 48000LL * 4 && triggers < 20; ++i) {
        run(*m, {}, 1);
        const PanelView v = m->view();
        int count = 0;
        const Fired* f = m->lastTriggers(count);
        if (count > 0) {
            const int row = f[0].voice;
            const bool good = count == 1 && prev == (triggers == 0 ? -1 : (expect + 15) % 16) && v.step == expect
                              && row == expect % kVoices && (v.stored[row] >> v.step & 1);
            if (!good && ok)
                std::printf("  trigger %d (voice %d): view step %d before, %d at it; expected %d\n", triggers,
                            (int)f[0].voice, prev, v.step, expect);
            ok = ok && good;
            expect = (expect + 1) % 16;
            ++triggers;
        } else if (v.step != prev) {
            if (ok) std::printf("  view step moved %d -> %d with no trigger, at sample %lld\n", prev, v.step, i);
            ok = false;
        }
        prev = v.step;
    }
    CHECK(triggers == 20, "20 steps played, got " + std::to_string(triggers));
    CHECK(ok, "the view's step changes only with a trigger, to the triggering step");
    run(*m, { { 0, PanelEvent::Stop } }, 1);
    CHECK(m->view().step == -1, "stopped again: -1");
}

TEST(test_triple_buffer)
{
    struct Pair { int v[32]; };   // wide enough that a copy can tear
    const auto fill = [](int i) { Pair x; for (int& e : x.v) e = i; return x; };
    const auto same = [](const Pair& x) { for (int e : x.v) if (e != x.v[0]) return false; return true; };
    TripleBuffer<Pair> tb;
    Pair p {};
    CHECK(!tb.read(p), "nothing written yet: no news");
    tb.write(fill(1));
    CHECK(tb.read(p) && p.v[0] == 1 && same(p), "reads the first write");
    CHECK(!tb.read(p), "no news the second time");
    constexpr int N = 100000;
    std::thread w([&] { for (int i = 1; i <= N; ++i) tb.write(fill(i)); });
    int last = 1, reads = 0;
    bool torn = false, back = false;
    while (last < N) {
        Pair q;
        if (tb.read(q)) {
            ++reads;
            if (!same(q)) torn = true;
            if (q.v[0] < last) back = true;
            last = q.v[0];
        } else std::this_thread::yield();
    }
    w.join();
    CHECK(!torn, "no torn struct");
    CHECK(!back, "never goes backwards");
    CHECK(reads > 0 && last == N, "ends on the last value");
}
