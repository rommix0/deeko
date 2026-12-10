// Smoke test for the JUCE processor: parameters, buses, panel events, OWN routing, headroom, oversized blocks.
// Prints ALL PASS and exits 0, or lists failures and exits 1.
#include "../src/PluginProcessor.h"
#include <BinaryData.h>
#include <array>
#include <cstdio>
#include <cstring>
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
    param->setValueNotifyingHost(param->convertTo0to1(value));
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

    // params: every ID and default of the spec's table
    {
        DeekoProcessor p;
        CHECK(p.getName() == "Deeko", "name");
        CHECK(p.acceptsMidi() && !p.producesMidi(), "MIDI in, no MIDI out");
        const auto value = [&](const juce::String& id) {
            auto* v = p.apvts.getRawParameterValue(id);
            CHECK(v != nullptr, id.toRawUTF8());
            return v ? v->load() : -1.0f;
        };
        CHECK(std::abs(value("speed") - 0.9046f) < 1e-6f, "speed defaults to the sale video's grid");
        CHECK(std::abs(value("volume") - 0.7f) < 1e-6f, "volume 0.7");
        for (char r = 'a'; r <= 'f'; ++r) CHECK(value(juce::String("level_") + r) == 1.0f, "levels 1");
        for (int v = 0; v < kVoices; ++v) {
            CHECK(value(juce::String("sel_") + kIds[v]) == (v % 2 == 0 ? 1.0f : 0.0f), "upper selects on, lower off");
            CHECK(value(juce::String("out_") + kIds[v]) == 0.0f, "outputs MAIN");
        }
        CHECK(value("timesig") == 0.0f, "x16");
        CHECK(value("hold") == 0.0f, "hold off");
        CHECK(value("seqmode") == 1.0f, "HOST");
        CHECK(p.apvts.getParameter("sel_hihat")->getName(64) == "Hi-Hat", "Hi-Hat select's name");
        CHECK(p.apvts.getParameter("out_hihat")->getName(64) == "Hi-Hat Output", "Hi-Hat output's name");
        CHECK(p.apvts.getParameter("level_a")->getName(64) == "Row A Level", "row level's name");
        auto* ts = dynamic_cast<juce::AudioParameterChoice*>(p.apvts.getParameter("timesig"));
        CHECK(ts && ts->choices == juce::StringArray({ "x16", "x15", "x12", "x10", "x9", "x6", "x5" }), "time signatures");
        auto* sm = dynamic_cast<juce::AudioParameterChoice*>(p.apvts.getParameter("seqmode"));
        CHECK(sm && sm->choices == juce::StringArray({ "INT", "HOST", "OFF" }), "sequencer modes");
        auto* oc = dynamic_cast<juce::AudioParameterChoice*>(p.apvts.getParameter("out_snare"));
        CHECK(oc && oc->choices == juce::StringArray({ "MAIN", "OWN" }), "output choices");
        CHECK(p.getParameters().size() == 2 + 6 + 12 + 3 + 12, "35 parameters");
    }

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

    // latency: the machine's
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        Machine m;
        m.prepare(48000);
        CHECK(p.getLatencySamples() == m.latencySamples() && m.latencySamples() > 0, "latency reported");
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
        CHECK(std::abs(v.bpm - 15000.0 / clockShape(0.9046f).periodMs) < 1e-9 && std::abs(v.bpm - 91.35) < 0.1, "view: SPEED's BPM");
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

    // headroom: all twelve struck at once, every level and VOLUME at 1: Main under -1 dBFS
    {
        DeekoProcessor p;
        p.prepareToPlay(48000, 512);
        setParam(p, "seqmode", 0);
        setParam(p, "volume", 1.0f);
        for (int v = 0; v < kVoices; ++v) setParam(p, juce::String("sel_") + kIds[v], 1.0f);
        for (int r = 0; r < 6; ++r) setCell(p, r, 0);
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

    // editor: opens and closes
    {
        DeekoProcessor p;
        std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
        CHECK(ed != nullptr, "editor");
    }

    if (failures == 0) std::printf("ALL PASS\n");
    return failures == 0 ? 0 : 1;
}
