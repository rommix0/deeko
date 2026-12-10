// Smoke test for the JUCE processor: parameters, buses, panel events, OWN routing, headroom, oversized blocks, MIDI
// notes and program change, HOST with a fake DAW transport, saved state.
// Prints ALL PASS and exits 0, or lists failures and exits 1.
#include "../src/PluginProcessor.h"
#include "../src/PluginEditor.h"
#include <BinaryData.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

using namespace deeko;

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { ++failures; std::printf("FAIL: %s (%s)\n", msg, #cond); } } while (0)

static const char* const kIds[kVoices] = { "bassdrum", "block1", "timbale1", "block2", "clave", "triangle",
                                           "hihat", "timbale2", "snare", "cymbal2", "cymbal1", "rollingdrum" };
static const char* const kBusNames[kVoices] = { "BASS DRUM", "BLOCK 1", "TIMBALE 1", "BLOCK 2", "CLAVE", "TRIANGLE",
                                                "HI-HAT", "TIMBALE 2", "SNARE", "CYMBAL 2", "CYMBAL 1", "ROLLING DRUM" };

static void setParam(DeekoProcessor& p, const juce::String& id, float value)
{
    auto* param = p.apvts.getParameter(id);
    CHECK(param != nullptr, id.toRawUTF8());
    if (param != nullptr) param->setValueNotifyingHost(param->convertTo0to1(value));
}

static void push(DeekoProcessor& p, std::initializer_list<PanelEvent> ev)
{
    std::vector<PanelEvent> v(ev);
    CHECK(p.pushPanel(v.data(), (int)v.size()), "panel events queued");
}
static void setCell(DeekoProcessor& p, int row, int step)
{
    push(p, { { 0, PanelEvent::Step, row, step, true }, { 0, PanelEvent::Step, row, step, false } });
}
static void start(DeekoProcessor& p) { push(p, { { 0, PanelEvent::Start }, { 0, PanelEvent::Start, 0, 0, false } }); }

static juce::AudioProcessor::BusesLayout layout(juce::AudioChannelSet main, int ownEnabled = -1)
{
    juce::AudioProcessor::BusesLayout l;
    l.outputBuses.add(main);
    for (int v = 0; v < kVoices; ++v)
        l.outputBuses.add(v == ownEnabled ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled());
    return l;
}

// Peak of each channel over several blocks of a buffer laid out as the processor's enabled buses.
static std::vector<float> render(DeekoProcessor& p, int blocks, int block = 512, bool* mirrored = nullptr)
{
    const int ch = p.getTotalNumOutputChannels();
    juce::AudioBuffer<float> buf(ch, block);
    std::vector<float> peak((size_t)ch, 0.0f);
    for (int b = 0; b < blocks; ++b) {
        buf.clear();
        juce::MidiBuffer midi;
        p.processBlock(buf, midi);
        for (int c = 0; c < ch; ++c) peak[(size_t)c] = juce::jmax(peak[(size_t)c], buf.getMagnitude(c, 0, block));
        if (mirrored && ch >= 2)
            *mirrored = *mirrored && std::memcmp(buf.getReadPointer(0), buf.getReadPointer(1), sizeof(float) * (size_t)block) == 0;
    }
    return peak;
}

// A DAW's transport: tempo, position, play state and loop points; advance() moves it on after a block.
struct FakeHead : juce::AudioPlayHead
{
    bool hasTempo = true;            // false: a position without tempo or ppq (as the standalone app's)
    double ppq = 0.0, bpm = 120.0, sr = 48000.0;
    bool playing = true, looping = false;
    double loopStart = 0.0, loopEnd = 0.0;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        if (hasTempo) {
            info.setBpm(bpm);
            info.setPpqPosition(ppq);
        }
        info.setIsPlaying(playing);
        info.setIsLooping(looping);
        if (looping) info.setLoopPoints(LoopPoints { loopStart, loopEnd });
        return info;
    }
    void advance(int n)
    {
        if (!playing) return;
        ppq += n * bpm / 60.0 / sr;
        if (looping && ppq >= loopEnd) ppq -= loopEnd - loopStart;
    }
    // The host samples of the sixteenths in the next n samples (as HostSync places them; no loop wrap).
    std::vector<int> grid(int n) const
    {
        std::vector<int> g;
        if (!playing) return g;
        const double pps = bpm / 60.0 / sr;
        for (long long m = (long long)std::ceil(ppq * 4.0 - 1e-6);; ++m) {
            const int s = std::max(0, (int)std::ceil((m * 0.25 - ppq) / pps - 1e-6));
            if (s >= n) break;
            g.push_back(s);
        }
        return g;
    }
};

// Blocks through the processor, the DAW (if any) moving on after each. The sequencer's triggers at absolute samples.
struct Run
{
    DeekoProcessor& p;
    FakeHead* head = nullptr;
    long long t = 0;
    std::vector<std::pair<long long, int>> fired;   // (sample, voice)
    std::vector<float> out;                         // Main, left
    int last = 0;                                   // triggers in the last block
    void block(int n, juce::MidiBuffer midi = {})
    {
        juce::AudioBuffer<float> buf(p.getTotalNumOutputChannels(), n);
        buf.clear();
        p.processBlock(buf, midi);
        out.insert(out.end(), buf.getReadPointer(0), buf.getReadPointer(0) + n);
        int count = 0;
        const Fired* f = p.engine().lastTriggers(count);
        for (int i = 0; i < count; ++i) fired.push_back({ t + f[i].offset, (int)f[i].voice });
        last = count;
        t += n;
        if (head != nullptr) head->advance(n);
    }
    // One block of n, checked against the DAW's grid: exactly its sixteenths, each trigger within a sample.
    int onGrid(int n, const char* what, juce::MidiBuffer midi = {})
    {
        const std::vector<int> g = head->grid(n);
        const size_t from = fired.size();
        block(n, midi);
        bool ok = fired.size() - from == g.size();
        for (size_t i = 0; ok && i < g.size(); ++i) ok = std::llabs(fired[from + i].first - (t - n + g[i])) <= 1;
        if (!ok) std::printf("  %s: %zu steps, %zu expected\n", what, fired.size() - from, g.size());
        CHECK(ok, what);
        return (int)g.size();
    }
    float peak(size_t from = 0) const
    {
        float pk = 0;
        for (size_t i = from; i < out.size(); ++i) pk = juce::jmax(pk, std::abs(out[i]));
        return pk;
    }
};

static UiView viewOf(DeekoProcessor& p)
{
    UiView v {};
    p.readView(v);
    return v;
}

static juce::MemoryBlock stateOf(DeekoProcessor& p)
{
    juce::MemoryBlock mb;
    p.getStateInformation(mb);
    return mb;
}
static std::unique_ptr<juce::XmlElement> xmlOf(const juce::MemoryBlock& mb)
{
    return juce::AudioProcessor::getXmlFromBinary(mb.getData(), (int)mb.getSize());
}
static void setState(DeekoProcessor& p, const juce::XmlElement& x)
{
    juce::MemoryBlock mb;
    juce::AudioProcessor::copyXmlToBinary(x, mb);
    p.setStateInformation(mb.getData(), (int)mb.getSize());
}
static bool sameBank(const DeekoProcessor& a, const DeekoProcessor& b)
{
    for (int s = 0; s < 16; ++s)
        for (int r = 0; r < kVoices; ++r)
            if (a.engine().slotSteps(s, r) != b.engine().slotSteps(s, r)) return false;
    return a.engine().playingSlot() == b.engine().playingSlot();
}

// The first sample of Main above 1e-3 after a note 36 at `at`, in SEQUENCER mode `mode`, stopped.
static int kickOnset(int mode, int at)
{
    DeekoProcessor p;
    p.prepareToPlay(48000, 512);
    setParam(p, "seqmode", (float)mode);
    Run r { p };
    for (int b = 0; b < 4; ++b) r.block(512);
    const size_t from = r.out.size();
    juce::MidiBuffer m;
    m.addEvent(juce::MidiMessage::noteOn(10, 36, (juce::uint8)100), at);
    r.block(512, m);
    for (int b = 0; b < 3; ++b) r.block(512);
    CHECK(r.peak(0) > 0.05f, "note 36 sounds");
    float before = 0;
    for (size_t i = 0; i < from; ++i) before = juce::jmax(before, std::abs(r.out[i]));
    CHECK(before < 1e-4f, "silent before it");
    for (size_t i = from; i < r.out.size(); ++i)
        if (std::abs(r.out[i]) > 1e-3f) return (int)(i - from);
    return -1;
}

// MIDI notes and program change, and the OWN bus scale. Each group in its own function: main's frame holds every
// block's locals, and the processors would overflow the stack.
static void midiTests()
{
    // own_scale: BASS DRUM alone on its OWN bus peaks within 1 dB of BASS DRUM alone in Main
    {
        float pk[2] = {};
        for (int own = 0; own < 2; ++own) {
            DeekoProcessor p;
            CHECK(p.setBusesLayout(layout(juce::AudioChannelSet::stereo(), 0)), "BASS DRUM bus enabled");
            p.prepareToPlay(48000, 512);
            setParam(p, "seqmode", 0);
            setParam(p, "out_bassdrum", (float)own);
            setCell(p, 0, 0);
            start(p);
            pk[own] = render(p, 60)[own ? 2 : 0];
        }
        const double db = 20.0 * std::log10(pk[1] / pk[0]);
        std::printf("BASS DRUM alone: Main peak %.4f, OWN peak %.4f (%+.2f dB)\n", pk[0], pk[1], db);
        CHECK(pk[0] > 0.05f && std::abs(db) <= 1.0, "OWN within 1 dB of Main");
    }

    // midi_note: note 36 at offset 300 starts BASS DRUM at 300 + latency, in INT (stopped) and in OFF
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        const int lat = p.getLatencySamples();
        for (int mode : { 0, 2 }) {
            const int on = kickOnset(mode, 300);
            std::printf("note 36 at 300, SEQUENCER %d: onset %d (300 + latency %d = %d)\n", mode, on, lat, 300 + lat);
            CHECK(std::abs(on - (300 + lat)) <= 2, "BASS DRUM's onset at 300 + latency");
        }
    }

    // midi_flood (Review Focus 5): 1000 mapped note-ons a block (the twelve voices in turn) on a running pattern: no
    // crash, and the sequencer's steps fire exactly as without them
    {
        DeekoProcessor a, b;
        for (auto* p : { &a, &b }) {
            p->prepareToPlay(48000, 512);
            setParam(*p, "seqmode", 0);
            for (int s = 0; s < 16; ++s) setCell(*p, 0, s);
            start(*p);
        }
        const int notes[kVoices] = { 36, 45, 41, 39, 37, 44, 42, 43, 38, 46, 47, 40 };   // Voice order
        Run ra { a }, rb { b };
        for (int k = 0; k < 120; ++k) {
            juce::MidiBuffer m;
            for (int i = 0; i < 1000; ++i)
                m.addEvent(juce::MidiMessage::noteOn(1 + i % 16, notes[i % kVoices], (juce::uint8)100), i * 512 / 1000);
            ra.block(512, m);
            rb.block(512);
        }
        CHECK(rb.fired.size() >= 6, "the pattern steps");
        CHECK(ra.fired == rb.fired, "every step fires through the flood");
        CHECK(ra.peak() > 0.05f, "the flood sounds");
    }

    // midi_cap: 256 MIDI events a block, the rest dropped. 256 BASS DRUM notes (one a sample, each restarting its pulse)
    // then SNAREs: as the 256 alone; 255 alone differs (the 256th counts)
    {
        const auto kicks = [](int nKick, int nSnare) {
            DeekoProcessor p;
            p.prepareToPlay(48000, 512);
            setParam(p, "seqmode", 0);
            Run r { p };
            r.block(512);
            juce::MidiBuffer m;
            for (int i = 0; i < nKick; ++i) m.addEvent(juce::MidiMessage::noteOn(10, 36, (juce::uint8)100), i);
            for (int i = 0; i < nSnare; ++i) m.addEvent(juce::MidiMessage::noteOn(10, 38, (juce::uint8)100), 300 + i);
            r.block(512, m);
            for (int b = 0; b < 20; ++b) r.block(512);
            return r.out;
        };
        const auto capped = kicks(256, 50), full = kicks(256, 0), short1 = kicks(255, 0);
        CHECK(capped == full, "events past 256 dropped");
        CHECK(full != short1, "the 256th event plays");
    }

    // midi_ignored: a note-off and a note-on at velocity 0 play nothing
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 0);
        Run r { p };
        r.block(512);
        juce::MidiBuffer m;
        m.addEvent(juce::MidiMessage::noteOff(10, 36), 10);
        m.addEvent(juce::MidiMessage::noteOn(10, 38, (juce::uint8)0), 20);
        r.block(512, m);
        for (int b = 0; b < 10; ++b) r.block(512);
        CHECK(r.peak() < 1e-4f, "note-off and velocity 0 ignored");
    }

    // program_change: 3 while running picks slot 4 at the bar's end; 16 is ignored; while stopped it lands at once
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 0);
        setCell(p, 0, 0);
        start(p);
        Run r { p };
        r.block(512);
        juce::MidiBuffer m;
        m.addEvent(juce::MidiMessage::programChange(1, 3), 100);
        r.block(512, m);
        UiView v = viewOf(p);
        CHECK(v.v.running && v.v.playing == 0 && v.v.pending == 3, "program 3: slot 4 pending");
        bool landed = false;
        for (int b = 0; b < 300 && !landed; ++b) {
            r.block(512);
            v = viewOf(p);
            landed = v.v.playing == 3;
            if (landed) CHECK(p.engine().currentStep() == 0 && v.v.pending == -1, "slot 4 lands at the bar's end");
        }
        CHECK(landed, "slot 4 lands");
        m.clear();
        m.addEvent(juce::MidiMessage::programChange(10, 16), 0);
        r.block(512, m);
        v = viewOf(p);
        CHECK(v.v.playing == 3 && v.v.pending == -1, "program 16 ignored");
        push(p, { { 0, PanelEvent::Stop }, { 0, PanelEvent::Stop, 0, 0, false } });
        r.block(512);
        m.clear();
        m.addEvent(juce::MidiMessage::programChange(16, 5), 200);
        r.block(512, m);
        v = viewOf(p);
        CHECK(!v.v.running && v.v.playing == 5 && v.v.pending == -1, "stopped: program 5 lands at once");
    }

    // programs (VST3 has no program-change event: a host sends it to the kIsProgramChange parameter JUCE makes when
    // there is more than one program): sixteen, "Pattern 1".."Pattern 16"; setCurrentProgram(3) while running picks slot
    // 4 at the bar's end, as MIDI's does; 16 and -1 are ignored; getCurrentProgram follows the playing slot; a call from
    // another thread lands too
    {
        DeekoProcessor p;
        CHECK(p.getNumPrograms() == 16, "16 programs");
        CHECK(p.getProgramName(0) == "Pattern 1" && p.getProgramName(15) == "Pattern 16", "named Pattern 1..16");
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 0);
        setCell(p, 0, 0);
        start(p);
        Run r { p };
        r.block(512);
        CHECK(p.getCurrentProgram() == 0, "program 0 plays");
        p.setCurrentProgram(3);
        r.block(512);
        UiView v = viewOf(p);
        CHECK(v.v.running && v.v.playing == 0 && v.v.pending == 3, "setCurrentProgram(3): slot 4 pending");
        CHECK(p.getCurrentProgram() == 0, "still program 0 until it lands");
        bool landed = false;
        for (int b = 0; b < 300 && !landed; ++b) {
            r.block(512);
            v = viewOf(p);
            landed = v.v.playing == 3;
            if (landed) CHECK(p.engine().currentStep() == 0 && v.v.pending == -1, "slot 4 lands at the bar's end");
        }
        CHECK(landed, "slot 4 lands");
        CHECK(p.getCurrentProgram() == 3, "getCurrentProgram follows: 3");
        p.setCurrentProgram(16);
        r.block(512);
        p.setCurrentProgram(-1);
        r.block(512);
        v = viewOf(p);
        CHECK(v.v.playing == 3 && v.v.pending == -1 && p.getCurrentProgram() == 3, "programs 16 and -1 ignored");
        push(p, { { 0, PanelEvent::Stop }, { 0, PanelEvent::Stop, 0, 0, false } });
        r.block(512);
        std::thread([&p] { p.setCurrentProgram(7); }).join();
        r.block(512);
        v = viewOf(p);
        CHECK(!v.v.running && v.v.playing == 7 && p.getCurrentProgram() == 7, "stopped, from another thread: lands at once");
    }
}

// The OWN default with no voice buses (its own frame).
static void ownDefaultTest()
{
    // own_default_bus_disabled_in_main: the OWN default with no voice buses enabled (the standalone's): every voice in
    // Main, bit for bit as with every output set to MAIN
    {
        std::vector<float> out[2];
        for (int k = 0; k < 2; ++k) {
            DeekoProcessor p;
            p.prepareToPlay(48000, 512);
            setParam(p, "seqmode", 0);
            if (k == 1) for (int v = 0; v < kVoices; ++v) setParam(p, juce::String("out_") + kIds[v], 0.0f);
            for (int r = 0; r < kVoices; ++r) setCell(p, r, r % 4);
            start(p);
            Run run { p };
            for (int b = 0; b < 100; ++b) run.block(512);
            CHECK(run.peak() > 0.05f, "Main sounds");
            out[k] = run.out;
        }
        CHECK(out[0] == out[1], "OWN without buses: Main as with every output MAIN");
    }
}

// Program change on twelve rows (its own frame, as midiTests' note says: the processors would overflow the stack).
static void programTwelveTest()
{
    // program_change_twelve: slot 4 holds HI-HAT (row 6) and ROLLING DRUM (row 11), slot 1 BASS DRUM (row 0): a MIDI
    // program change 3 while running plays slot 4's rows from the bar's end, and setCurrentProgram(0) brings slot 1
    // back the same way
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 0);
        push(p, { { 0, PanelEvent::SelectSlot, 0, 0, true, 3 } });
        setCell(p, 6, 8);
        setCell(p, 11, 0);
        render(p, 1);
        push(p, { { 0, PanelEvent::SelectSlot, 0, 0, true, 0 } });
        setCell(p, 0, 0);
        render(p, 1);
        CHECK(p.engine().playingSlot() == 0 && p.engine().slotSteps(3, 6) == 1u << 8 && p.engine().slotSteps(3, 11) == 1
              && p.engine().slotSteps(0, 0) == 1, "slots 1 and 4 set up on rows 0, 6 and 11");
        start(p);
        Run r { p };
        const auto voices = [&](size_t from, size_t to) {
            uint32_t mask = 0;
            for (size_t i = from; i < to; ++i) mask |= 1u << r.fired[i].second;
            return mask;
        };
        const auto landAt = [&](int slot) {   // blocks until the slot plays; the index of the landing block's first trigger
            for (int b = 0; b < 300; ++b) {
                const size_t from = r.fired.size();
                r.block(512);
                if (viewOf(p).v.playing == slot) return from;
            }
            return (size_t)-1;
        };
        for (int b = 0; b < 30; ++b) r.block(512);
        juce::MidiBuffer m;
        m.addEvent(juce::MidiMessage::programChange(1, 3), 100);
        r.block(512, m);
        const size_t at4 = landAt(3);
        CHECK(at4 != (size_t)-1 && p.engine().currentStep() == 0, "program 3: slot 4 lands at the bar's end");
        if (at4 != (size_t)-1) {
            CHECK(voices(0, at4) == 1u << BassDrum, "before: BASS DRUM only");
            for (int b = 0; b < 300; ++b) r.block(512);   // about two bars
            CHECK(voices(at4, r.fired.size()) == (1u << Charleston | 1u << RollingDrum), "after: HI-HAT and ROLLING DRUM only");
            p.setCurrentProgram(0);
            const size_t at1 = landAt(0);
            CHECK(at1 != (size_t)-1 && p.getCurrentProgram() == 0, "setCurrentProgram(0): slot 1 lands");
            for (int b = 0; at1 != (size_t)-1 && b < 300; ++b) r.block(512);
            CHECK(at1 != (size_t)-1 && voices(at1, r.fired.size()) == 1u << BassDrum, "and plays BASS DRUM only");
        }
    }
}

// HOST: the DAW's transport through a fake playhead.
static void hostTests()
{
    // host_follows: HOST with a DAW at 120 BPM, uneven blocks: a step on each sixteenth; the view shows the DAW's tempo;
    // the DAW stopping stops the sequencer
    {
        DeekoProcessor p;
        FakeHead head;
        p.setPlayHead(&head);
        p.prepareToPlay(48000, 512);
        for (int s = 0; s < 16; ++s) setCell(p, 0, s);
        head.playing = false;
        Run r { p, &head };
        r.block(64);
        head.playing = true;
        const long long t0 = r.t;
        const int sizes[] = { 300, 512, 129, 17, 480, 1, 256 };
        for (int i = 0; r.t - t0 < 96000; ++i) r.block((int)std::min<long long>(sizes[i % 7], 96000 - (r.t - t0)));
        CHECK(r.fired.size() == 16, "2 s at 120 BPM: 16 steps");
        for (size_t k = 0; k < r.fired.size(); ++k)
            CHECK(std::llabs(r.fired[k].first - t0 - 6000 * (long long)k) <= 1, "a step on each sixteenth");
        UiView v = viewOf(p);
        CHECK(v.hostDriving && std::abs(v.bpm - 120.0) < 1e-9 && v.v.running, "view: the DAW drives at 120 BPM");
        head.playing = false;
        r.block(512);
        CHECK(!p.engine().running(), "the DAW stops: STOP");
        const size_t n = r.fired.size();
        for (int b = 0; b < 100; ++b) r.block(512);
        CHECK(r.fired.size() == n, "nothing fires while the DAW is stopped");
    }

    // host_loop: a one-beat loop (four sixteenths) wraps: BASS DRUM, TIMBALE 1, CLAVE and HI-HAT on steps 1-4 play in
    // order, on the grid
    {
        DeekoProcessor p;
        FakeHead head;
        head.looping = true;
        head.loopStart = 0.0;
        head.loopEnd = 1.0;
        p.setPlayHead(&head);
        p.prepareToPlay(48000, 512);
        for (int row = 0; row < 4; ++row) setCell(p, 2 * row, row);
        head.playing = false;
        Run r { p, &head };
        r.block(64);
        head.playing = true;
        const long long t0 = r.t;
        const int sizes[] = { 512, 333, 71, 500 };
        for (int i = 0; r.t - t0 < 144000; ++i) r.block((int)std::min<long long>(sizes[i % 4], 144000 - (r.t - t0)));
        const int upper[4] = { BassDrum, Timbal1, Clave, Charleston };
        CHECK(r.fired.size() == 24, "3 s: six loops of four steps");
        for (size_t k = 0; k < r.fired.size(); ++k) {
            CHECK(r.fired[k].second == upper[k % 4], "steps 1-4 in order, each loop");
            CHECK(std::llabs(r.fired[k].first - t0 - 6000 * (long long)k) <= 1, "on the grid across the wrap");
        }
    }

    // host_none: HOST without a DAW position (no playhead, or the standalone's, with no tempo) plays as INT
    {
        DeekoProcessor a, b;
        FakeHead head;
        head.hasTempo = false;
        b.setPlayHead(&head);
        for (auto* p : { &a, &b }) {
            p->prepareToPlay(48000, 512);
            setCell(*p, 0, 0);
            start(*p);
            CHECK(render(*p, 60)[0] > 0.05f, "HOST without a DAW: START plays");
            const UiView v = viewOf(*p);
            CHECK(v.v.running && !v.hostDriving, "view: not driven");
        }
    }

    // host_reprepare (Review Focus 2): prepareToPlay again mid-play under HOST: the first block after it holds exactly
    // the DAW's sixteenths in it (no extra step, no double step), and the steps carry on on the grid; at a new rate too
    {
        DeekoProcessor p;
        FakeHead head;
        p.setPlayHead(&head);
        p.prepareToPlay(48000, 512);
        for (int s = 0; s < 16; ++s) setCell(p, 0, s);
        head.playing = false;
        Run r { p, &head };
        r.block(64);
        head.playing = true;
        const auto onGrid = [&](int n, const char* what) { return r.onGrid(n, what); };
        for (int b = 0; b < 70; ++b) onGrid(512, "before");   // the next block holds sixteenth 6 (sample 160)
        p.prepareToPlay(48000, 512);
        CHECK(onGrid(512, "first block after a re-prepare, a sixteenth in it") == 1, "a sixteenth in that block");
        p.prepareToPlay(48000, 512);
        CHECK(onGrid(512, "first block after a re-prepare, none in it") == 0, "no sixteenth in that block");
        for (int b = 0; b < 20; ++b) onGrid(512, "after");
        head.sr = 44100.0;
        p.prepareToPlay(44100, 441);
        int steps = 0;
        for (int b = 0; b < 100; ++b) steps += onGrid(441, b == 0 ? "first block at 44.1 kHz" : "at 44.1 kHz");
        CHECK(steps == 8, "1 s at 44.1 kHz: 8 steps");
    }

    // host_stop_without_tempo: a DAW that stops and gives no tempo or ppq (as JUCE's VST3 wrapper may) stops the sequencer
    {
        DeekoProcessor p;
        FakeHead head;
        p.setPlayHead(&head);
        p.prepareToPlay(48000, 512);
        for (int s = 0; s < 16; ++s) setCell(p, 0, s);
        Run r { p, &head };
        for (int b = 0; b < 30; ++b) r.block(512);
        CHECK(p.engine().running() && !r.fired.empty(), "playing in HOST");
        head.playing = false;
        head.hasTempo = false;
        r.block(512);
        CHECK(!p.engine().running(), "stopped without a tempo: STOP");
        const size_t n = r.fired.size();
        for (int b = 0; b < 100; ++b) r.block(512);
        CHECK(r.fired.size() == n, "and silent");
    }

    // host_lost: a DAW that drove and then gives no position mid-play: the steps carry on at its last tempo, but the
    // view no longer says the DAW drives
    {
        DeekoProcessor p;
        FakeHead head;
        p.setPlayHead(&head);
        p.prepareToPlay(48000, 512);
        for (int s = 0; s < 16; ++s) setCell(p, 0, s);
        Run r { p, &head };
        for (int b = 0; b < 30; ++b) r.block(512);
        CHECK(viewOf(p).hostDriving, "the DAW drives");
        head.hasTempo = false;
        for (int b = 0; b < 30; ++b) r.onGrid(512, "carrying on at the last tempo");   // grid() still knows the DAW's
        const UiView v = viewOf(p);
        CHECK(!v.hostDriving, "the view: not driven while the DAW gives no position");
        CHECK(v.source == ClockSource::External && std::abs(v.bpm - 120.0) < 1e-9, "the view: still External, at 120 BPM");
    }

    // host_tempo_change: 120 then 90 BPM through the processor: the steps follow the new sixteenth
    {
        DeekoProcessor p;
        FakeHead head;
        p.setPlayHead(&head);
        p.prepareToPlay(48000, 512);
        for (int s = 0; s < 16; ++s) setCell(p, 0, s);
        Run r { p, &head };
        int steps = 0;
        for (int b = 0; b < 94; ++b) steps += r.onGrid(512, "at 120 BPM");
        head.bpm = 90.0;
        for (int b = 0; b < 188; ++b) steps += r.onGrid(512, "at 90 BPM");
        CHECK(steps >= 8 + 12, "both tempos stepped");
        CHECK(std::abs(viewOf(p).bpm - 90.0) < 1e-9, "the view shows 90 BPM");
    }

    // host_split: blocks of 2048 after prepareToPlay(48000, 512), a one-beat loop and a SNARE note in a later piece:
    // bit-identical to blocks of 512 (whose steps are on the grid)
    {
        DeekoProcessor a, b, c;   // c: without the SNARE note
        FakeHead ha, hb;
        Run ra { a, &ha }, rb { b, &hb };
        for (auto* h : { &ha, &hb }) {
            h->looping = true;
            h->loopStart = 0.0;
            h->loopEnd = 1.0;
        }
        a.setPlayHead(&ha);
        b.setPlayHead(&hb);
        for (auto* p : { &a, &b }) {
            p->prepareToPlay(48000, 512);
            for (int row = 0; row < 4; ++row) setCell(*p, 2 * row, row);
        }
        for (int k = 0; k < 36; ++k) {   // 1.5 s: three loops
            juce::MidiBuffer m;
            if (k == 2) m.addEvent(juce::MidiMessage::noteOn(10, 38, (juce::uint8)100), 1500);
            ra.block(2048, m);
            for (int j = 0; j < 4; ++j) {
                juce::MidiBuffer mb;
                if (k == 2 && j == 2) mb.addEvent(juce::MidiMessage::noteOn(10, 38, (juce::uint8)100), 1500 - 1024);
                rb.onGrid(512, "512 blocks on the grid", mb);
            }
        }
        CHECK(rb.fired.size() == 13, "1.5 s: three loops of four steps and the next");
        CHECK(ra.out == rb.out, "2048 blocks equal 512 blocks");
        FakeHead hc = ha;
        hc.ppq = 0.0;
        c.setPlayHead(&hc);
        c.prepareToPlay(48000, 512);
        for (int row = 0; row < 4; ++row) setCell(c, 2 * row, row);
        Run rc { c, &hc };
        for (int k = 0; k < 36; ++k) rc.block(2048);
        CHECK(rc.out != ra.out, "the SNARE note sounded");
    }
}

// Saved state: parameters and the bank.
static void stateTests()
{
    // state_round_trip: parameters and the bank (every slot, the playing one); a save straight after a load
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 2);
        setParam(p, "speed", 0.5f);
        setParam(p, "volume", 0.3f);
        setParam(p, "timesig", 2);
        setParam(p, "sel_block1", 0);
        setParam(p, "out_snare", 0);
        setParam(p, "level_cymbal1", 0.4f);
        setCell(p, 0, 2);
        setCell(p, 2, 6);
        push(p, { { 0, PanelEvent::SelectSlot, 0, 0, true, 4 } });
        setCell(p, 1, 4);
        render(p, 1);
        CHECK(p.engine().playingSlot() == 4 && p.engine().slotSteps(0, 2) == 1u << 6, "slots set up");
        const auto st = stateOf(p);
        auto x = xmlOf(st);
        CHECK(x != nullptr && x->getIntAttribute("format") == 2 && x->getStringAttribute("bank").length() == 780,
              "format 2, the bank as 390 bytes of hex");
        DeekoProcessor q;
        q.prepareToPlay(48000, 512);
        setCell(q, 5, 15);
        render(q, 1);   // its own bank published, not yet read by a save
        q.setStateInformation(st.getData(), (int)st.getSize());
        CHECK(xmlOf(stateOf(q))->getStringAttribute("bank") == x->getStringAttribute("bank"), "saved again before a block: the loaded bank");
        render(q, 1);
        bool same = true;
        for (int i = 0; i < p.getParameters().size(); ++i)
            same = same && p.getParameters()[i]->getValue() == q.getParameters()[i]->getValue();
        CHECK(same, "every parameter back");
        CHECK(sameBank(p, q), "the bank back");
        CHECK(xmlOf(stateOf(q))->getStringAttribute("bank") == x->getStringAttribute("bank"), "and saved the same");
    }

    // state_before_prepare: a load before prepareToPlay, then play: the loaded pattern sounds
    {
        DeekoProcessor src;
        src.prepareToPlay(48000, 512);
        setCell(src, 0, 0);
        render(src, 1);
        const auto st = stateOf(src);
        DeekoProcessor q;
        q.setStateInformation(st.getData(), (int)st.getSize());
        CHECK(xmlOf(stateOf(q))->getStringAttribute("bank") == xmlOf(st)->getStringAttribute("bank"), "saved before prepare: the loaded bank");
        q.prepareToPlay(48000, 512);
        setParam(q, "seqmode", 0);
        start(q);
        CHECK(render(q, 60)[0] > 0.05f, "the loaded pattern sounds");
        CHECK(q.engine().storedSteps(0) == 1, "cell A1 loaded");
    }

    // state_bad_bank and state_newer_format: the parameters load, the bank stays
    {
        DeekoProcessor src;
        src.prepareToPlay(48000, 512);
        setParam(src, "speed", 0.25f);
        setCell(src, 3, 9);
        render(src, 1);
        const auto good = xmlOf(stateOf(src));
        auto valid = good->getStringAttribute("bank");
        const juce::String badMagic = "00" + valid.substring(2);
        for (int k = 0; k < 4; ++k) {
            DeekoProcessor q;
            q.prepareToPlay(48000, 512);
            setCell(q, 0, 1);
            render(q, 1);
            juce::XmlElement x(*good);
            const char* what = "";
            switch (k) {
            case 0: x.setAttribute("bank", "00ff"); what = "a short bank keeps the bank"; break;
            case 1: x.setAttribute("bank", badMagic); what = "a bad bank keeps the bank"; break;
            case 2: x.setAttribute("bank", "not hex"); what = "a bank that isn't hex keeps the bank"; break;
            case 3: x.setAttribute("format", 3); what = "a newer format keeps the bank"; break;
            }
            setState(q, x);
            render(q, 1);
            CHECK(q.engine().storedSteps(0) == 2 && q.engine().storedSteps(3) == 0, what);
            CHECK(std::abs(q.apvts.getRawParameterValue("speed")->load() - 0.25f) < 1e-6f, "and loads the parameters");
        }
    }

    // state_v1_refused: a format-1 state (piece 5's six rows, a 198-byte bank), or one with no format, is refused
    // whole: the parameters stay at their defaults, the bank as it was, nothing crashes
    {
        DeekoProcessor src;
        src.prepareToPlay(48000, 512);
        setParam(src, "speed", 0.25f);
        setParam(src, "sel_snare", 0);
        setCell(src, 3, 9);
        render(src, 1);
        const auto good = xmlOf(stateOf(src));
        // version 1: "DKPM", 1, the playing slot, then 16 slots x 6 rows of 16 bits (every cell set)
        juce::String v1 = "444b504d0100";
        for (int i = 0; i < 16 * 6; ++i) v1 += "ffff";
        for (int k = 0; k < 3; ++k) {
            DeekoProcessor q;
            q.prepareToPlay(48000, 512);
            setCell(q, 0, 1);
            render(q, 1);
            juce::XmlElement x(*good);
            const char* what = "";
            switch (k) {
            case 0: x.setAttribute("format", 1); x.setAttribute("bank", v1); what = "format 1, a v1 bank: refused"; break;
            case 1: x.setAttribute("format", 1); what = "format 1, a v2 bank: refused"; break;
            case 2: x.removeAttribute("format"); what = "no format: refused"; break;
            }
            setState(q, x);
            render(q, 1);
            CHECK(q.engine().storedSteps(0) == 2 && q.engine().storedSteps(3) == 0, what);
            for (int s = 0; s < 16; ++s)
                for (int r = 0; r < kVoices; ++r)
                    if (q.engine().slotSteps(s, r) != (s == 0 && r == 0 ? 2u : 0u)) CHECK(false, "no slot half-loaded");
            CHECK(std::abs(q.apvts.getRawParameterValue("speed")->load() - (float)knobForPeriod(164.21)) < 1e-6f
                  && q.apvts.getRawParameterValue("sel_snare")->load() == 1.0f, "the parameters stay at their defaults");
        }
    }
}

static std::unique_ptr<DeekoEditor> editorOf(DeekoProcessor& p)
{
    std::unique_ptr<DeekoEditor> ed(dynamic_cast<DeekoEditor*>(p.createEditor()));
    CHECK(ed != nullptr, "the panel is a DeekoEditor");
    return ed;
}
static void click(DeekoEditor& ed, int row, int step)
{
    ed.stepButton(row, step, true);
    ed.stepButton(row, step, false);
}

// The panel's handlers, driven directly (the GUI can't be clicked from here).
static void editorTests()
{
    const juce::KeyPress space(juce::KeyPress::spaceKey), ret(juce::KeyPress::returnKey);

    // editor_steps: a step button's down and up reach the machine as Step events, the cell set after the up; pressed
    // again it stays set; CANCEL clears its row, GENERAL CANCEL every row
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 2);   // OFF: the grid still edits
        auto ed = editorOf(p);
        if (!ed) return;
        ed->stepButton(2, 5, true);
        render(p, 1);
        CHECK(p.engine().storedSteps(2) == 0, "step down: not set yet");
        ed->stepButton(2, 5, false);
        render(p, 1);
        CHECK(p.engine().storedSteps(2) == 1u << 5 && p.engine().storedSteps(3) == 0, "step up: set, its row only");
        click(*ed, 2, 5);
        render(p, 1);
        CHECK(p.engine().storedSteps(2) == 0, "pressed again: cleared (the keys toggle)");
        click(*ed, 2, 5);
        click(*ed, 3, 0);
        ed->cancelButton(2, true);
        ed->cancelButton(2, false);
        render(p, 1);
        CHECK(p.engine().storedSteps(2) == 0 && p.engine().storedSteps(3) == 1, "CANCEL clears its row only");
        ed->cancelButton(kVoices, true);
        ed->cancelButton(kVoices, false);
        render(p, 1);
        CHECK(p.engine().storedSteps(3) == 0, "GENERAL CANCEL clears every row");
    }

    // editor_twelve_rows: a step key in row 11 (ROLLING DRUM) lands in voice 11's row and no other, shown on its row;
    // its CANCEL clears it
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 2);
        auto ed = editorOf(p);
        if (!ed) return;
        click(*ed, RollingDrum, 6);
        click(*ed, Cymbal1, 2);
        render(p, 1);
        ed->refresh();
        CHECK(p.engine().storedSteps(RollingDrum) == 1u << 6 && p.engine().storedSteps(Cymbal1) == 1u << 2,
              "row 11's key: voice 11's row; row 10's: voice 10's");
        int others = 0;
        for (int r = 0; r < Cymbal1; ++r) others += p.engine().storedSteps(r) != 0;
        CHECK(others == 0, "no other row");
        CHECK(ed->cellState(RollingDrum, 6) == 1 && ed->cellState(Cymbal1, 6) == 0 && ed->cellState(RollingDrum, 2) == 0,
              "shown on its own row");
        ed->cancelButton(RollingDrum, true);
        ed->cancelButton(RollingDrum, false);
        render(p, 1);
        ed->refresh();
        CHECK(p.engine().storedSteps(RollingDrum) == 0 && p.engine().storedSteps(Cymbal1) == 1u << 2,
              "row 11's CANCEL clears row 11 only");
        CHECK(ed->cellState(RollingDrum, 6) == 0, "and the panel shows it cleared");
    }

    // editor_rows_attached: for each of the twelve voices, a step key in row v lands in voice v's row only, and setting
    // sel_/level_/out_<voice v> (this file's own ID table) moves row v's on/off, fader and MAIN/OWN and no other row's
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 2);
        auto ed = editorOf(p);
        if (!ed) return;
        const auto own = [&](int r) {
            return static_cast<const juce::Button*>(ed->outSwitch(r).getChildren()[1])->getToggleState();
        };
        for (int v = 0; v < kVoices; ++v) {
            const juce::String id = kIds[v];
            ed->cancelButton(kVoices, true);
            ed->cancelButton(kVoices, false);
            click(*ed, v, v);
            render(p, 1);
            bool only = true;
            for (int r = 0; r < kVoices; ++r) only = only && p.engine().storedSteps(r) == (r == v ? 1u << v : 0u);
            CHECK(only, ("row " + id + "'s step key: its voice's row only").toRawUTF8());
            setParam(p, "sel_" + id, 0);
            setParam(p, "level_" + id, 0.25f);
            setParam(p, "out_" + id, 0);
            bool sel = true, level = true, out = true;
            for (int r = 0; r < kVoices; ++r) {
                sel = sel && ed->onButton(r).getToggleState() == (r != v);
                level = level && std::abs(ed->fader(r).getValue() - (r == v ? 0.25 : 1.0)) < 1e-6;
                out = out && own(r) == (r != v);
            }
            CHECK(sel, ("sel_" + id + " moves its row's on/off only").toRawUTF8());
            CHECK(level, ("level_" + id + " moves its row's fader only").toRawUTF8());
            CHECK(out, ("out_" + id + " moves its row's MAIN/OWN only").toRawUTF8());
            setParam(p, "sel_" + id, 1);
            setParam(p, "level_" + id, 1);
            setParam(p, "out_" + id, 1);
        }
    }

    // editor_slots: a slot click sends SelectSlot (stopped: lands at once); COPY then a slot sends CopySlot from the
    // playing slot
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 2);
        auto ed = editorOf(p);
        if (!ed) return;
        click(*ed, 0, 0);
        ed->copyButton();
        ed->slotButton(4);
        render(p, 1);
        CHECK(p.engine().slotSteps(4, 0) == 1 && p.engine().playingSlot() == 0, "COPY, slot 5: slot 1 copied there");
        ed->slotButton(7);
        render(p, 1);
        CHECK(p.engine().playingSlot() == 7 && p.engine().storedSteps(0) == 0, "slot 8 clicked: playing at once");
        ed->slotButton(4);
        render(p, 1);
        CHECK(p.engine().playingSlot() == 4 && p.engine().storedSteps(0) == 1, "slot 5 holds the copy");
        click(*ed, 1, 1);
        ed->copyButton();
        ed->slotButton(9);
        render(p, 1);
        CHECK(p.engine().slotSteps(9, 0) == 1 && p.engine().slotSteps(9, 1) == 2, "COPY copies the playing slot (5)");
        ed->slotButton(2);
        render(p, 1);
        CHECK(p.engine().playingSlot() == 2, "after a copy, a slot click selects again");
    }

    // editor_close_releases: a step button held when the panel closes sends its up (the cell sets)
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 2);
        {
            auto ed = editorOf(p);
            if (!ed) return;
            ed->stepButton(1, 9, true);
            render(p, 1);
            CHECK(p.engine().storedSteps(1) == 0, "held: not set");
        }
        render(p, 1);
        CHECK(p.engine().storedSteps(1) == 1u << 9, "the panel closed: the up sent, the cell set");
    }

    // editor_keys: START/STOP buttons; Space = START and Return = STOP while the clock is the panel's (INT), not in OFF
    // or while the DAW drives (then they go to the host)
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 0);
        auto ed = editorOf(p);
        if (!ed) return;
        click(*ed, 0, 0);
        ed->transportButton(true, true);
        ed->transportButton(true, false);
        render(p, 1);
        CHECK(p.engine().running(), "START button: running");
        ed->transportButton(false, true);
        ed->transportButton(false, false);
        render(p, 1);
        CHECK(!p.engine().running(), "STOP button: stopped");
        CHECK(ed->keyPressed(space), "INT: Space is START");
        render(p, 1);
        CHECK(p.engine().running(), "and starts");
        CHECK(ed->keyPressed(ret), "INT: Return is STOP");
        render(p, 1);
        CHECK(!p.engine().running(), "and stops");
        setParam(p, "seqmode", 2);
        render(p, 1);
        CHECK(!ed->keyPressed(space) && !ed->keyPressed(ret), "OFF: Space and Return go to the host");
        FakeHead head;
        p.setPlayHead(&head);
        setParam(p, "seqmode", 1);
        render(p, 2);
        CHECK(!ed->keyPressed(space) && !ed->keyPressed(ret), "HOST, the DAW driving: Space and Return go to the host");
        CHECK(p.engine().running(), "(the DAW plays)");
    }

    // editor_reopen: a panel opened again with no block in between (no audio running) shows the pattern and the BPM;
    // so does the first panel after prepareToPlay alone (a state loaded before it)
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 0);
        {
            auto ed = editorOf(p);
            if (!ed) return;
            click(*ed, 0, 3);
            render(p, 2);
            ed->refresh();
            CHECK(ed->cellState(0, 3) == 1, "the first panel: the cell set");
        }
        auto ed = editorOf(p);
        if (!ed) return;
        ed->refresh();
        CHECK(ed->cellState(0, 3) == 1, "reopened, no audio: the cell still shown");
        UiView v {};
        p.readView(v);
        CHECK(v.bpm > 0.0 && (v.v.stored[0] >> 3 & 1), "and the view keeps the BPM and the grid");

        DeekoProcessor q;
        setState(q, *xmlOf(stateOf(p)));
        q.prepareToPlay(48000, 512);
        auto eq = editorOf(q);
        if (!eq) return;
        CHECK(eq->cellState(0, 3) == 1, "prepared, no block yet: the loaded pattern shown");
    }

    // editor_full_fifo: a step key's up that the full FIFO refused is kept held, so it is sent again when the panel
    // closes (the down and up stay paired): the cell sets
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 2);
        {
            auto ed = editorOf(p);
            if (!ed) return;
            ed->stepButton(1, 9, true);
            // the down took one place of 256; row 12: ignored
            std::vector<PanelEvent> fill(255, PanelEvent { 0, PanelEvent::Step, 12, 0, true });
            CHECK(p.pushPanel(fill.data(), 255), "the FIFO filled");
            ed->stepButton(1, 9, false);   // refused
            render(p, 1);
            CHECK(p.engine().storedSteps(1) == 0, "the up refused: not set");
        }
        render(p, 1);
        CHECK(p.engine().storedSteps(1) == 1u << 9, "the panel closed: the up sent, the cell set");
    }

    // editor_lamps: the current step's set cells lit, other set cells dim, unset cells off (from the step and the stored
    // cells: steady, where the real lamps pulse with CK); HOST: no step lit between the DAW's start and its first
    // sixteenth (the step reads 0 there); every row's cells from its own voice's row (rows 0 and 11 set, 10 empty)
    {
        DeekoProcessor p;
        FakeHead head;
        head.ppq = 0.05;                     // the first sixteenth (ppq 0.25, step 2) 4800 samples on
        p.setPlayHead(&head);
        p.prepareToPlay(48000, 512);
        auto ed = editorOf(p);
        if (!ed) return;
        for (int s = 0; s < 16; ++s) if (s != 7) { click(*ed, 0, s); click(*ed, RollingDrum, s); }
        Run r { p, &head };
        r.block(512);
        ed->refresh();
        CHECK(ed->cellState(0, 0) == 1 && ed->cellState(0, 1) == 1, "before the first sixteenth: nothing lit");
        CHECK(ed->cellState(0, 7) == 0, "an unset cell: off");
        while (r.t < 6144) r.block(512);
        ed->refresh();
        CHECK(ed->cellState(0, 1) == 2, "step 2 playing: its cell lit");
        CHECK(ed->cellState(0, 0) == 1 && ed->cellState(0, 2) == 1, "the others dim");
        CHECK(ed->cellState(RollingDrum, 1) == 2 && ed->cellState(RollingDrum, 0) == 1 && ed->cellState(RollingDrum, 7) == 0,
              "row 11 the same");
        CHECK(ed->cellState(Cymbal1, 1) == 0, "row 10, empty: off at the playing step");
        head.playing = false;
        r.block(512);
        ed->refresh();
        CHECK(ed->cellState(0, 1) == 1 && ed->cellState(RollingDrum, 1) == 1, "stopped: dim");
    }

    // panel_snapshot: the panel with every state showing, for the eye (build/renders/panel_states.png, 1.5x): set and
    // empty cells, the playing column, two sounds off, BASS DRUM on MAIN, START lit
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 0);
        auto ed = editorOf(p);
        if (!ed) return;
        const int pat[][4] = { { 0, 0, 4, 8 }, { 3, 2, 6, 14 }, { 4, 3, 9, 11 }, { 6, 0, 2, 4 }, { 8, 4, 12, 13 },
                               { 9, 1, 7, 15 }, { 11, 10, 11, 12 } };
        for (const auto& r : pat) for (int i = 1; i < 4; ++i) click(*ed, r[0], r[i]);
        setParam(p, "sel_triangle", 0);
        setParam(p, "sel_timbale2", 0);
        setParam(p, "out_bassdrum", 0);
        start(p);
        render(p, 75);   // about 0.8 s: the playing column a few steps in
        ed->refresh();
        const auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.5f);
        const auto dir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory()
                             .getParentDirectory().getParentDirectory().getChildFile("renders");
        dir.createDirectory();
        const auto f = dir.getChildFile("panel_states.png");
        f.deleteFile();
        juce::FileOutputStream out(f);
        CHECK(out.openedOk() && juce::PNGImageFormat().writeImageToStream(img, out), "panel_states.png written");
    }

    // panel_readme: the README's picture (build/renders/panel.png, 1.5x; copied to docs/images/panel.png by hand): a
    // groove on the twelve rows, every sound on, playing a few steps in
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 0);
        auto ed = editorOf(p);
        if (!ed) return;
        const std::vector<std::vector<int>> groove = {
            { 0, 6, 8, 10 },                  // BASS DRUM
            { 7, 15 },                        // BLOCK 1
            { 14 },                           // TIMBALE 1
            { 11 },                           // BLOCK 2
            { 0, 3, 6, 10, 12 },              // CLAVE
            { 2 },                            // TRIANGLE
            { 0, 2, 4, 6, 8, 10, 12, 14 },    // HI-HAT
            { 13, 15 },                       // TIMBALE 2
            { 4, 12 },                        // SNARE
            { 8 },                            // CYMBAL 2
            { 0 },                            // CYMBAL 1
            { 15 },                           // ROLLING DRUM
        };
        for (int r = 0; r < (int)groove.size(); ++r) for (int s : groove[(size_t)r]) click(*ed, r, s);
        start(p);
        render(p, 60);
        ed->refresh();
        const auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.5f);
        const auto f = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory()
                           .getParentDirectory().getParentDirectory().getChildFile("renders").getChildFile("panel.png");
        f.getParentDirectory().createDirectory();
        f.deleteFile();
        juce::FileOutputStream out(f);
        CHECK(out.openedOk() && juce::PNGImageFormat().writeImageToStream(img, out), "panel.png written");
    }

    // editor_lamps (HOLD): HOLD raises every step line, so each row's lamps are its set cells, row by row
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 2);
        auto ed = editorOf(p);
        if (!ed) return;
        click(*ed, Charleston, 4);
        click(*ed, RollingDrum, 9);
        setParam(p, "hold", 1);
        render(p, 4);
        ed->refresh();
        const UiView v = viewOf(p);
        CHECK(v.v.lamps[RollingDrum] == 1u << 9 && v.v.lamps[Charleston] == 1u << 4 && v.v.lamps[Cymbal1] == 0,
              "HOLD: the lamps are each row's set cells");
        CHECK(ed->cellState(RollingDrum, 9) == 2 && ed->cellState(Charleston, 4) == 2, "both lit on their own rows");
        CHECK(ed->cellState(Charleston, 9) == 0 && ed->cellState(RollingDrum, 4) == 0, "and not on each other's");
    }
}

#ifdef NDEBUG
// CPU figures through the processor (spec 2026-12-09-app, CPU risks): the engine's busy pattern (all twelve on and
// struck every step, 164.21 ms grid, 48 kHz, 512-sample blocks), busy = wall time / audio time, best of three runs
// (as test_voices_cpu_report); the slowest block is each block's minimum over the runs, then the maximum over blocks.
// Guarded (sections spec): twelve OWN busy <= kTwelveOwnBusy; Main only: the slowest block < 10.67 ms. Twelve OWN's
// slowest block is printed, not guarded (the user's call: "Leave it for now"). Release only.
// Task 2 measured twelve OWN busy 0.86-0.90; the limit is that plus 0.1, capped at 1.0 of a core.
constexpr double kTwelveOwnBusy = 1.0;
struct CpuRun { double busy, worstMs; };
static CpuRun cpuRun(bool own)   // own: all twelve OWN on enabled buses; else Main only
{
    juce::AudioProcessor::BusesLayout l;
    l.outputBuses.add(juce::AudioChannelSet::stereo());
    for (int v = 0; v < kVoices; ++v)
        l.outputBuses.add(own ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled());
    const int block = 512, warm = 94, timed = 281;   // 1 s, then 3 s
    std::vector<double> best((size_t)timed, 1e300);
    double busy = 1e300;
    for (int run = 0; run < 3; ++run) {
        DeekoProcessor p;
        CHECK(p.setBusesLayout(l), "CPU layout");
        p.prepareToPlay(48000, block);
        setParam(p, "seqmode", 0);
        for (int r = 0; r < kVoices; ++r) {   // a row at a time: 192 cells overflow the panel FIFO (256)
            for (int s = 0; s < 16; ++s) setCell(p, r, s);
            render(p, 1);
        }
        start(p);
        juce::AudioBuffer<float> buf(p.getTotalNumOutputChannels(), block);
        juce::MidiBuffer midi;
        for (int b = 0; b < warm; ++b) { buf.clear(); p.processBlock(buf, midi); }
        double total = 0;
        for (int b = 0; b < timed; ++b) {
            buf.clear();
            const auto t0 = std::chrono::steady_clock::now();
            p.processBlock(buf, midi);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            total += ms;
            best[(size_t)b] = std::min(best[(size_t)b], ms);
        }
        busy = std::min(busy, total / (timed * block / 48.0));
    }
    return { busy, *std::max_element(best.begin(), best.end()) };
}

static void cpuReport()
{
    const CpuRun main = cpuRun(false), twelve = cpuRun(true);
    std::printf("CPU at 48 kHz through the processor (busy x real time; slowest 512 block of 10.67 ms):\n"
                "  Main only  busy %.3f  slowest %.2f ms\n  twelve OWN busy %.3f  slowest %.2f ms\n",
                main.busy, main.worstMs, twelve.busy, twelve.worstMs);
    CHECK(twelve.busy <= kTwelveOwnBusy, "twelve OWN: busy within 1.0 of a core");
    CHECK(main.worstMs < 10.67, "Main only: the slowest 512-sample block fits its 10.67 ms");
}
#endif

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // a crash keeps what was printed
    juce::ScopedJuceInitialiser_GUI juceInit;

    // assets
    {
        CHECK(juce::Drawable::createFromImageData(BinaryData::defbox_logo_svg, BinaryData::defbox_logo_svgSize) != nullptr, "logo loads");
        CHECK(juce::Drawable::createFromImageData(BinaryData::myrtle_decal_svg, BinaryData::myrtle_decal_svgSize) != nullptr, "decal loads");
        for (auto [data, size] : { std::pair { BinaryData::DDIN_ttf, BinaryData::DDIN_ttfSize },
                                   std::pair { BinaryData::DDINBold_ttf, BinaryData::DDINBold_ttfSize } }) {
            auto tf = juce::Typeface::createSystemTypefaceFor(data, (size_t)size);
            CHECK(tf != nullptr && tf->getName() == "D-DIN", "D-DIN loads");
        }
    }

    // params_sections: every ID and default (sections spec): a level, an on/off and an output per voice
    {
        DeekoProcessor p;
        CHECK(p.getName() == "Deeko", "name");
        CHECK(p.acceptsMidi() && !p.producesMidi(), "MIDI in, no MIDI out");
        const auto value = [&](const juce::String& id) {
            auto* v = p.apvts.getRawParameterValue(id);
            CHECK(v != nullptr, id.toRawUTF8());
            return v ? v->load() : -1.0f;
        };
        CHECK(std::abs(value("speed") - (float)knobForPeriod(164.21)) < 1e-6f, "speed defaults to the sale video's grid");
        CHECK(std::abs(value("volume") - 0.7f) < 1e-6f, "volume 0.7");
        for (int v = 0; v < kVoices; ++v) {
            CHECK(value(juce::String("level_") + kIds[v]) == 1.0f, "levels 1");
            CHECK(value(juce::String("sel_") + kIds[v]) == 1.0f, "every voice on");
            CHECK(value(juce::String("out_") + kIds[v]) == 1.0f, "outputs OWN");
        }
        CHECK(p.apvts.getParameter("level_a") == nullptr, "no six-row levels");
        CHECK(value("timesig") == 0.0f, "x16");
        CHECK(value("hold") == 0.0f, "hold off");
        CHECK(value("seqmode") == 1.0f, "HOST");
        const auto name = [&](const char* id) {
            auto* q = p.apvts.getParameter(id);
            return q != nullptr ? q->getName(64) : juce::String();
        };
        CHECK(name("sel_hihat") == "Hi-Hat On", "Hi-Hat on/off's name");
        CHECK(name("out_hihat") == "Hi-Hat Output", "Hi-Hat output's name");
        CHECK(name("level_hihat") == "Hi-Hat Level", "Hi-Hat level's name");
        CHECK(name("level_rollingdrum") == "Rolling Drum Level", "Rolling Drum level's name");
        auto* ts = dynamic_cast<juce::AudioParameterChoice*>(p.apvts.getParameter("timesig"));
        CHECK(ts && ts->choices == juce::StringArray({ "x16", "x15", "x12", "x10", "x9", "x6", "x5" }), "time signatures");
        auto* sm = dynamic_cast<juce::AudioParameterChoice*>(p.apvts.getParameter("seqmode"));
        CHECK(sm && sm->choices == juce::StringArray({ "INT", "HOST", "OFF" }), "sequencer modes");
        auto* oc = dynamic_cast<juce::AudioParameterChoice*>(p.apvts.getParameter("out_snare"));
        CHECK(oc && oc->choices == juce::StringArray({ "MAIN", "OWN" }), "output choices");
        CHECK(p.getParameters().size() == 2 + 12 + 12 + 3 + 12, "41 parameters");
    }

    ownDefaultTest();

    // buses: Main plus twelve stereo voice outputs, disabled by default
    {
        DeekoProcessor p;
        CHECK(p.getBusCount(false) == 13, "13 output buses");
        CHECK(p.getBus(false, 0)->getName() == "Main" && p.getBus(false, 0)->isEnabled(), "Main enabled");
        for (int v = 0; v < kVoices; ++v) {
            auto* b = p.getBus(false, v + 1);
            CHECK(b->getName() == kBusNames[v], kBusNames[v]);
            CHECK(!b->isEnabled(), "voice output disabled by default");
        }
        CHECK(p.checkBusesLayoutSupported(layout(juce::AudioChannelSet::mono())), "mono Main");
        CHECK(p.checkBusesLayoutSupported(layout(juce::AudioChannelSet::stereo())), "stereo Main");
        CHECK(p.checkBusesLayoutSupported(layout(juce::AudioChannelSet::stereo(), 6)), "a stereo voice output");
        auto monoOwn = layout(juce::AudioChannelSet::stereo());
        monoOwn.outputBuses.getReference(1) = juce::AudioChannelSet::mono();
        CHECK(!p.checkBusesLayoutSupported(monoOwn), "a mono voice output refused");
    }

    // processBlock before prepareToPlay: silence, no crash
    {
        DeekoProcessor p;
        setParam(p, "seqmode", 0);
        setCell(p, 0, 0);
        start(p);
        juce::AudioBuffer<float> buf(2, 512);
        buf.setSample(0, 7, 0.5f);
        juce::MidiBuffer midi;
        p.processBlock(buf, midi);
        CHECK(buf.getMagnitude(0, 512) == 0.0f, "silent before prepareToPlay");
    }

    // bad_prepare: a sample rate or block size <= 0 leaves the processor unprepared (silent, no crash); a good one after
    // it plays
    {
        DeekoProcessor p;
        setParam(p, "seqmode", 0);
        setCell(p, 0, 0);
        start(p);
        for (auto [sr, bs] : { std::pair { 0.0, 512 }, std::pair { -48000.0, 512 }, std::pair { 48000.0, 0 },
                               std::pair { 48000.0, -1 } }) {
            p.prepareToPlay(sr, bs);
            CHECK(render(p, 20)[0] == 0.0f, "a bad prepareToPlay: silent");
        }
        p.prepareToPlay(48000, 512);
        CHECK(render(p, 60)[0] > 0.05f, "then a good one plays");
    }

    // latency: the machine's plus the limiter's look-ahead
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        Machine m;
        m.prepare(48000);
        CHECK(p.getLatencySamples() == m.latencySamples() + 72 && m.latencySamples() > 0, "latency reported: the machine's and the limiter's");
    }

    // panel_fifo: 256 events, then full
    {
        DeekoProcessor p;
        std::vector<PanelEvent> ev(256, PanelEvent { 0, PanelEvent::GeneralCancel });
        CHECK(p.pushPanel(ev.data(), 256), "256 events fit");
        CHECK(!p.pushPanel(ev.data(), 1), "the 257th doesn't");
    }

    // int_plays: a set cell and START through the panel FIFO; Main sounds, both channels equal; the view follows
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 0);
        setCell(p, 0, 0);
        start(p);
        bool mirrored = true;
        const auto pk = render(p, 60, 512, &mirrored);
        CHECK(pk[0] > 0.05f, "BASS DRUM sounds in Main");
        CHECK(mirrored, "both Main channels equal");
        UiView v {};
        CHECK(p.readView(v), "a view published");
        CHECK(v.v.running && (v.v.stored[0] & 1) && !v.hostDriving, "view: running, cell A1 set");
        CHECK(std::abs(v.bpm - 91.35) < 0.1, "view: SPEED's BPM, the sale video's grid");
    }

    // speed_linear (try-out): the SPEED knob is linear in BPM, the clock's slowest to its fastest
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 0);
        const double lo = 15000.0 / maxPeriodMs(), hi = 15000.0 / minPeriodMs();
        for (const float k : { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f }) {
            setParam(p, "speed", k);
            render(p, 1);
            UiView v {};
            CHECK(p.readView(v), "a view published");
            const double want = lo + k * (hi - lo);
            CHECK(std::abs(v.bpm - want) <= 0.001 * want, ("SPEED " + std::to_string(k) + ": " + std::to_string(v.bpm)
                  + " BPM, want " + std::to_string(want)).c_str());
        }
        // and the clock runs at it: half a turn is about 182 BPM (82 ms a step), 49 steps in 4 s (the audio taper: 12)
        setParam(p, "speed", 0.5f);
        start(p);
        int steps = 0, last = p.engine().currentStep();
        for (int b = 0; b < 375; ++b) {   // 4 s of 512s
            render(p, 1);
            if (const int s = p.engine().currentStep(); s != last) { ++steps; last = s; }
        }
        const double want = 4000.0 / (15000.0 / (lo + 0.5 * (hi - lo)));
        CHECK(std::abs(steps - want) <= 2.0, ("SPEED 0.5: " + std::to_string(steps) + " steps in 4 s, want " + std::to_string(want)).c_str());
    }

    // oversized block (Review Focus 1): 4096 after prepareToPlay(48000, 512) renders as eight 512s do
    {
        DeekoProcessor a, b;
        for (auto* p : { &a, &b }) {
            p->prepareToPlay(48000, 512);
            setParam(*p, "seqmode", 0);
            setCell(*p, 0, 0);
            start(*p);
        }
        juce::AudioBuffer<float> big(2, 4096), small(2, 512);
        float peak = 0;
        bool same = true;
        for (int k = 0; k < 6; ++k) {
            juce::MidiBuffer midi;
            big.clear();
            a.processBlock(big, midi);
            peak = juce::jmax(peak, big.getMagnitude(0, 0, 4096));
            for (int j = 0; j < 8; ++j) {
                small.clear();
                b.processBlock(small, midi);
                same = same && std::memcmp(small.getReadPointer(0), big.getReadPointer(0, j * 512), sizeof(float) * 512) == 0;
            }
        }
        CHECK(peak > 0.05f, "the 4096 blocks sound");
        CHECK(same, "4096 blocks equal 512 blocks");
    }

    // output_level (try-out: "a bit quiet", then "still too quiet" and "overdriven white noise bursts" from the soft
    // clip): four times piece 5's scale (+12 dB) into a look-ahead limiter, not a clip. BASS DRUM alone at the defaults
    // peaks at 0.533 in Main (0.133 in piece 5), untouched by the limiter.
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 0);
        setCell(p, 0, 0);
        start(p);
        const float peak = render(p, 60)[0];
        std::printf("BASS DRUM alone at the defaults: Main peak %.4f (%.2f dBFS)\n", peak, 20.0 * std::log10(peak));
        CHECK(std::abs(peak - 0.5328f) < 0.015f, "BASS DRUM alone: four times piece 5's level");
    }

    // limiter: below its ceiling the input, delayed by its look-ahead; a burst three times too loud stays under -1 dBFS
    // and is only turned down (the gain moves slowly: no clipped waveform); a second after it, full level again
    {
        Limiter lim;
        lim.prepare(48000);
        const int L = lim.latency();
        CHECK(L == 72, "look-ahead 1.5 ms at 48 kHz");
        std::vector<float> x(48000 * 3), y(x.size());
        for (size_t i = 0; i < x.size(); ++i) {
            const double s = std::sin(2 * 3.14159265358979 * 997.0 * (double)i / 48000.0);
            x[i] = (float)(s * (i >= 48000 && i < 52800 ? 3.0 : 0.5));   // 100 ms at 3.0 one second in
        }
        for (size_t i = 0; i < x.size(); ++i) y[i] = lim.process(x[i]);
        float quietErr = 0, peak = 0, gainStep = 0, lateErr = 0;
        for (size_t i = (size_t)L; i < x.size(); ++i) {
            const float in = x[i - (size_t)L];
            if (i < 48000 - 200) quietErr = std::max(quietErr, std::abs(y[i] - in));
            peak = std::max(peak, std::abs(y[i]));
            if (i > 48000 && i < 52800 + 200 && std::abs(in) > 0.3f && std::abs(x[i - L - 1]) > 0.3f)
                gainStep = std::max(gainStep, std::abs(y[i] / in - y[i - 1] / x[i - L - 1]));
            if (i > 52800 + 48000) lateErr = std::max(lateErr, std::abs(y[i] - in));
        }
        std::printf("limiter: below the ceiling off by %.2g, peak %.4f, largest gain step %.4f, a second later off by %.2g\n",
                    quietErr, peak, gainStep, lateErr);
        CHECK(quietErr < 1e-6f, "transparent below the ceiling");
        CHECK(peak <= 0.891f && peak > 0.85f, "the burst held just under -1 dBFS");
        CHECK(gainStep < 0.01f, "turned down smoothly, not clipped");
        CHECK(lateErr < 1e-3f, "full level again after the burst");
    }

    // headroom: all twelve struck at once, every level and VOLUME at 1: Main under -1 dBFS
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 0);
        setParam(p, "volume", 1.0f);
        for (int v = 0; v < kVoices; ++v) setParam(p, juce::String("sel_") + kIds[v], 1.0f);
        for (int r = 0; r < kVoices; ++r) setCell(p, r, 0);
        start(p);
        const float peak = render(p, 150)[0];   // 1.6 s: step 1 and its tails
        std::printf("all twelve at once: Main peak %.4f (%.2f dBFS; unscaled %.4f)\n", peak,
                    20.0 * std::log10(peak), peak / DeekoProcessor::kOutputScale);
        CHECK(peak > 0.5f, "all twelve sound");
        CHECK(peak <= 0.891f, "Main peak <= -1 dBFS");
    }

    // own (Review Focus 4): BASS DRUM OWN on its enabled bus, not in Main; its bus disabled: back in Main next block
    {
        DeekoProcessor p;
        CHECK(p.setBusesLayout(layout(juce::AudioChannelSet::stereo(), 0)), "BASS DRUM bus enabled");
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 0);
        setParam(p, "out_bassdrum", 1);
        for (int s = 0; s < 16; ++s) setCell(p, 0, s);   // every step: it never stops sounding for long
        start(p);
        CHECK(p.getTotalNumOutputChannels() == 4, "Main and BASS DRUM");
        bool mirrored = true;
        float mainPk = 0, ownPk = 0;
        juce::AudioBuffer<float> buf(4, 512);
        bool sounding = false;
        for (int b = 0; b < 100 || !sounding; ++b) {
            buf.clear();
            juce::MidiBuffer midi;
            p.processBlock(buf, midi);
            mainPk = juce::jmax(mainPk, buf.getMagnitude(0, 0, 512), buf.getMagnitude(1, 0, 512));
            const float o = buf.getMagnitude(2, 0, 512);
            ownPk = juce::jmax(ownPk, o);
            mirrored = mirrored && std::memcmp(buf.getReadPointer(2), buf.getReadPointer(3), sizeof(float) * 512) == 0;
            sounding = b >= 100 && o > 0.05f;   // stop right after a hit, so it still rings
            if (b > 400) break;
        }
        CHECK(ownPk > 0.05f && mirrored, "BASS DRUM on its own bus, both channels");
        CHECK(mainPk < 1e-4f, "and not in Main");
        CHECK(sounding, "a hit to switch on");
        CHECK(p.setBusesLayout(layout(juce::AudioChannelSet::stereo())), "BASS DRUM bus disabled mid-play");
        CHECK(render(p, 1)[0] > 0.01f, "back in Main at the next block");

        // OWN chosen but the bus never enabled: stays in Main
        DeekoProcessor q;
        q.prepareToPlay(48000, 512);
        setParam(q, "seqmode", 0);
        setParam(q, "out_bassdrum", 1);
        setCell(q, 0, 0);
        start(q);
        CHECK(render(q, 60)[0] > 0.05f, "OWN without its bus: in Main");
    }

    midiTests();
    programTwelveTest();
    hostTests();
    stateTests();

    editorTests();
#ifdef NDEBUG
    cpuReport();
#endif

    if (failures == 0) std::printf("ALL PASS\n");
    return failures == 0 ? 0 : 1;
}
