#include "PluginProcessor.h"

using namespace deeko;

namespace {
// Parameter and bus names per Voice (Triggers.h order). CHARLESTON is shown as HI-HAT.
const char* const kVoiceId[kVoices] = { "bassdrum", "block1", "timbale1", "block2", "clave", "triangle",
                                        "hihat", "timbale2", "snare", "cymbal2", "cymbal1", "rollingdrum" };
const char* const kVoiceName[kVoices] = { "Bass Drum", "Block 1", "Timbale 1", "Block 2", "Clave", "Triangle",
                                          "Hi-Hat", "Timbale 2", "Snare", "Cymbal 2", "Cymbal 1", "Rolling Drum" };
constexpr int kTimeSig[] = { 16, 15, 12, 10, 9, 6, 5 };
}

juce::AudioProcessorValueTreeState::ParameterLayout DeekoProcessor::createLayout()
{
    using F = juce::AudioParameterFloat;
    using B = juce::AudioParameterBool;
    using C = juce::AudioParameterChoice;
    using ID = juce::ParameterID;
    juce::AudioProcessorValueTreeState::ParameterLayout l;
    const juce::NormalisableRange<float> pot(0.0f, 1.0f);   // continuous: the short constructor snaps to 0.01
    l.add(std::make_unique<F>(ID { "speed", 1 }, "Speed", pot, 0.9046f)); // 164.21 ms a step: the sale video's grid
    l.add(std::make_unique<F>(ID { "volume", 1 }, "Volume", pot, 0.7f));
    for (int r = 0; r < 6; ++r) {
        const juce::String row = juce::String::charToString(juce::juce_wchar('a' + r));
        l.add(std::make_unique<F>(ID { "level_" + row, 1 }, "Row " + row.toUpperCase() + " Level", pot, 1.0f));
    }
    for (int v = 0; v < kVoices; ++v)   // the upper of each pair on, the lower off
        l.add(std::make_unique<B>(ID { juce::String("sel_") + kVoiceId[v], 1 }, kVoiceName[v], !kLowerOf[v]));
    l.add(std::make_unique<C>(ID { "timesig", 1 }, "Time Signature",
                              juce::StringArray { "x16", "x15", "x12", "x10", "x9", "x6", "x5" }, 0));
    l.add(std::make_unique<B>(ID { "hold", 1 }, "Hold", false));
    l.add(std::make_unique<C>(ID { "seqmode", 1 }, "Sequencer", juce::StringArray { "INT", "HOST", "OFF" }, 1));
    for (int v = 0; v < kVoices; ++v)
        l.add(std::make_unique<C>(ID { juce::String("out_") + kVoiceId[v], 1 }, juce::String(kVoiceName[v]) + " Output",
                                  juce::StringArray { "MAIN", "OWN" }, 0));
    return l;
}

juce::AudioProcessor::BusesProperties DeekoProcessor::buses()
{
    auto b = BusesProperties().withOutput("Main", juce::AudioChannelSet::stereo(), true);
    for (int v = 0; v < kVoices; ++v)   // the voice outputs start disabled; the DAW enables them
        b = b.withOutput(juce::String(kVoiceName[v]).toUpperCase(), juce::AudioChannelSet::stereo(), false);
    return b;
}

DeekoProcessor::DeekoProcessor()
    : AudioProcessor(buses()), apvts(*this, nullptr, "Deeko", createLayout())
{
    pSpeed = apvts.getRawParameterValue("speed");
    pVolume = apvts.getRawParameterValue("volume");
    for (int r = 0; r < 6; ++r) pLevel[r] = apvts.getRawParameterValue(juce::String("level_") + char('a' + r));
    for (int v = 0; v < kVoices; ++v) {
        pSel[v] = apvts.getRawParameterValue(juce::String("sel_") + kVoiceId[v]);
        pOut[v] = apvts.getRawParameterValue(juce::String("out_") + kVoiceId[v]);
    }
    pTimeSig = apvts.getRawParameterValue("timesig");
    pHold = apvts.getRawParameterValue("hold");
    pSeqMode = apvts.getRawParameterValue("seqmode");
}

bool DeekoProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (layouts.outputBuses.size() != 1 + kVoices || !layouts.inputBuses.isEmpty()) return false;
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    for (int b = 1; b <= kVoices; ++b) {
        const auto set = layouts.getChannelSet(false, b);
        if (!set.isDisabled() && set != juce::AudioChannelSet::stereo()) return false;
    }
    return true;
}

Controls DeekoProcessor::controls() const
{
    Controls c;
    c.speed = pSpeed->load();
    c.volume = pVolume->load();
    for (int r = 0; r < 6; ++r) c.rowLevel[r] = pLevel[r]->load();
    for (int v = 0; v < kVoices; ++v) c.select[kPairOf[v]][kLowerOf[v]] = pSel[v]->load() > 0.5f;
    c.timeSig = kTimeSig[juce::jlimit(0, 6, (int)pTimeSig->load())];
    c.hold = pHold->load() > 0.5f;
    return c;
}

void DeekoProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    machine.setControls(controls());   // so the DC points are solved at the knobs' settings
    std::string err;
    prepared = machine.prepare(sampleRate, &err);
    if (!prepared) { DBG("Deeko: the engine didn't prepare: " << err); }
    chunk = juce::jmax(1, samplesPerBlock);
    setLatencySamples(machine.latencySamples());
}

bool DeekoProcessor::pushPanel(const PanelEvent* e, int n)
{
    if (n <= 0) return true;
    if (panelFifo.getFreeSpace() < n) return false;
    int i = 0;
    panelFifo.write(n).forEach([&](int at) { panelQueue[(size_t)at] = e[i++]; });
    return true;
}

void DeekoProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    midi.clear();
    buffer.clear();
    const int n = buffer.getNumSamples();
    // Unprepared (or a host's parameter flush): silence; queued panel events wait for audio.
    if (!prepared || n == 0 || buffer.getNumChannels() < getMainBusNumOutputChannels()) return;

    // The panel's events, all at the block's start.
    int nEv = 0;
    panelFifo.read(panelFifo.getNumReady()).forEach([&](int at) {
        panelBlock[(size_t)nEv] = panelQueue[(size_t)at];
        panelBlock[(size_t)nEv++].offset = 0;
    });

    machine.setControls(controls());
    // HOST follows the DAW from Task 9; until then (and with no host position) it plays as INT.
    machine.setClockSource((int)pSeqMode->load() == 2 ? ClockSource::Held : ClockSource::Internal);

    // Main plus each voice switched to OWN whose output the DAW has enabled; the others stay in Main.
    float* const mainOut = getBusBuffer(buffer, false, 0).getWritePointer(0);
    float* own[kVoices] = {};
    for (int v = 0; v < kVoices; ++v)
        if (auto* bus = getBus(false, v + 1); pOut[v]->load() > 0.5f && bus != nullptr && bus->isEnabled()
            && bus->getNumberOfChannels() == 2 && getChannelIndexInProcessBlockBuffer(false, v + 1, 1) < buffer.getNumChannels())
            own[v] = getBusBuffer(buffer, false, v + 1).getWritePointer(0);

    // A block longer than prepareToPlay announced is played in prepared-size pieces.
    for (int at = 0; at < n; at += chunk) {
        float* ownAt[kVoices];
        for (int v = 0; v < kVoices; ++v) ownAt[v] = own[v] ? own[v] + at : nullptr;
        machine.process(mainOut + at, ownAt, juce::jmin(chunk, n - at), panelBlock.data(), at == 0 ? nEv : 0);
    }

    // The same mono signal on every channel of a bus, scaled for headroom.
    const auto finish = [&](int bus) {
        auto b = getBusBuffer(buffer, false, bus);
        b.applyGain(0, 0, n, kOutputScale);
        for (int ch = 1; ch < b.getNumChannels(); ++ch) b.copyFrom(ch, 0, b, 0, 0, n);
    };
    finish(0);
    for (int v = 0; v < kVoices; ++v) if (own[v] != nullptr) finish(v + 1);

    view.write({ machine.view(), false, 15000.0 / clockShape(pSpeed->load()).periodMs });
}

// Task 9 adds the pattern bank to the saved state.
void DeekoProcessor::getStateInformation(juce::MemoryBlock& dest)
{
    if (auto xml = apvts.copyState().createXml()) copyXmlToBinary(*xml, dest);
}

void DeekoProcessor::setStateInformation(const void* data, int size)
{
    auto xml = getXmlFromBinary(data, size);
    if (xml != nullptr && xml->hasTagName(apvts.state.getType())) apvts.replaceState(juce::ValueTree::fromXml(*xml));
}

// A placeholder until the panel (Task 10).
juce::AudioProcessorEditor* DeekoProcessor::createEditor() { return new juce::GenericAudioProcessorEditor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new DeekoProcessor(); }
