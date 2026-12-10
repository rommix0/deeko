#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cmath>
#include <cstring>
#include <limits>
#include "Midi.h"

using namespace deeko;

namespace {
// Parameter and bus names per Voice (Triggers.h order; the IDs are kVoiceId). CHARLESTON is shown as HI-HAT.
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
    l.add(std::make_unique<F>(ID { "speed", 1 }, "Speed", pot, (float)knobForPeriod(164.21))); // the sale video's grid (91.35 BPM)
    l.add(std::make_unique<F>(ID { "volume", 1 }, "Volume", pot, 0.7f));
    for (int v = 0; v < kVoices; ++v)
        l.add(std::make_unique<F>(ID { juce::String("level_") + kVoiceId[v], 1 }, juce::String(kVoiceName[v]) + " Level",
                                  pot, 1.0f));
    for (int v = 0; v < kVoices; ++v)   // every voice on: a row with no steps is silent anyway
        l.add(std::make_unique<B>(ID { juce::String("sel_") + kVoiceId[v], 1 }, juce::String(kVoiceName[v]) + " On", true));
    l.add(std::make_unique<C>(ID { "timesig", 1 }, "Time Signature",
                              juce::StringArray { "x16", "x15", "x12", "x10", "x9", "x6", "x5" }, 0));
    l.add(std::make_unique<B>(ID { "hold", 1 }, "Hold", false));
    l.add(std::make_unique<C>(ID { "seqmode", 1 }, "Sequencer", juce::StringArray { "INT", "HOST", "OFF" }, 1));
    for (int v = 0; v < kVoices; ++v)
        l.add(std::make_unique<C>(ID { juce::String("out_") + kVoiceId[v], 1 }, juce::String(kVoiceName[v]) + " Output",
                                  juce::StringArray { "MAIN", "OWN" }, 1));   // OWN: in Main until the DAW enables its bus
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
    for (int v = 0; v < kVoices; ++v) {
        pLevel[v] = apvts.getRawParameterValue(juce::String("level_") + kVoiceId[v]);
        pSel[v] = apvts.getRawParameterValue(juce::String("sel_") + kVoiceId[v]);
        pOut[v] = apvts.getRawParameterValue(juce::String("out_") + kVoiceId[v]);
    }
    pTimeSig = apvts.getRawParameterValue("timesig");
    pHold = apvts.getRawParameterValue("hold");
    pSeqMode = apvts.getRawParameterValue("seqmode");
    published = saved = machine.saveBank();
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
    c.speed = (float)rotationForKnob(pSpeed->load());   // the knob is linear in BPM
    c.volume = pVolume->load();
    for (int v = 0; v < kVoices; ++v) {
        c.level[v] = pLevel[v]->load();
        c.on[v] = pSel[v]->load() > 0.5f;
    }
    c.timeSig = kTimeSig[juce::jlimit(0, 6, (int)pTimeSig->load())];
    c.hold = pHold->load() > 0.5f;
    return c;
}

void DeekoProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    if (!(sampleRate > 0.0) || samplesPerBlock <= 0) { prepared = false; return; }   // a broken host: silence
    machine.setControls(controls());   // so the DC points are solved at the knobs' settings
    std::string err;
    prepared = machine.prepare(sampleRate, &err);
    if (!prepared) { DBG("Deeko: the engine didn't prepare: " << err); }
    chunk = samplesPerBlock;
    for (auto& l : limiters) l.prepare(sampleRate);
    ownWas = {};
    setLatencySamples(machine.latencySamples() + limiters[0].latency());
    hostRate = sampleRate;
    hostSync.setSampleRate(sampleRate);
    hostSync.reset();   // a re-prepare mid-play: Start again (harmless while running), the next sixteenth places the step
    edges.assign(2 * (size_t)std::ceil(chunk / (sampleRate * 15.0 / kMaxBpm)) + 3, ClockEdge {});
    publishView();   // a panel opened before the first block shows the machine
}

void DeekoProcessor::publishView()
{
    const ClockSource src = machine.clockSource();
    const bool daw = src == ClockSource::External && hostSync.stepMs() > 0.0;   // the DAW's tempo, or its last
    view.write({ machine.view(), src == ClockSource::External && hostSync.driving(),
                 15000.0 / (daw ? hostSync.stepMs() : clockShape(rotationForKnob(pSpeed->load())).periodMs), src });
    playingOut.store(machine.playingSlot(), std::memory_order_relaxed);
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
    buffer.clear();
    const int n = buffer.getNumSamples();
    // Unprepared (or a host's parameter flush): silence; queued panel events wait for audio, MIDI is dropped.
    if (!prepared || n == 0 || buffer.getNumChannels() < getMainBusNumOutputChannels()) {
        midi.clear();
        return;
    }

    // A bank from setStateInformation, before this block's events.
    if (Bank b; bankIn.read(b)) machine.loadBank(b.data(), b.size());

    // The panel's events at the block's start, then MIDI in offset order: a note plays its voice, a program change
    // 0-15 picks that slot (as the panel's picker); at most kMidiMax a block.
    int nEv = 0;
    panelFifo.read(panelFifo.getNumReady()).forEach([&](int at) {
        events[(size_t)nEv] = panelQueue[(size_t)at];
        events[(size_t)nEv++].offset = 0;
    });
    if (const int slot = programIn.exchange(-1); slot >= 0) {   // setCurrentProgram's: as the panel's picker
        PanelEvent e { 0, PanelEvent::SelectSlot };
        e.slot = slot;
        events[(size_t)nEv++] = e;
    }
    for (int nMidi = 0; const auto m : midi) {
        if (nMidi == kMidiMax) break;
        const auto msg = m.getMessage();
        PanelEvent e { juce::jlimit(0, n - 1, m.samplePosition), PanelEvent::Hit };
        if (msg.isNoteOn()) e.voice = voiceForNote(msg.getNoteNumber());
        else if (msg.isProgramChange()) {
            e.kind = PanelEvent::SelectSlot;
            e.slot = msg.getProgramChangeNumber();
        } else continue;
        if (e.voice < 0 || e.slot >= PatternBank::kSlots) continue;   // an unmapped note, a program past 16
        events[(size_t)nEv++] = e;
        ++nMidi;
    }
    midi.clear();

    const Controls c = controls();
    machine.setControls(c);

    // SEQUENCER: INT, HOST (the DAW's transport once it gives a tempo and position, INT until then) or OFF.
    const int mode = juce::jlimit(0, 2, (int)pSeqMode->load());
    if (mode != lastMode) {
        hostSync.reset();
        lastMode = mode;
    }
    HostTime host { false, false, 0.0, 0.0, false, 0.0, 0.0 };
    if (auto* head = mode == 1 ? getPlayHead() : nullptr)
        if (const auto pos = head->getPosition()) {
            // valid: the DAW gave a position (a stopped one is believed without a tempo); a missing tempo or ppq is NaN
            const double nan = std::numeric_limits<double>::quiet_NaN();
            host = { true, pos->getIsPlaying(), pos->getPpqPosition().orFallback(nan), pos->getBpm().orFallback(nan),
                     false, 0.0, 0.0 };
            if (const auto loop = pos->getLoopPoints(); loop.hasValue() && pos->getIsLooping()) {
                host.looping = true;
                host.loopStart = loop->ppqStart;
                host.loopEnd = loop->ppqEnd;
            }
        }
    // The DAW drives: a position with a usable tempo and ppq.
    const bool valid = host.valid && std::isfinite(host.ppq) && std::isfinite(host.bpm) && host.bpm > 0.0;
    // Once the DAW drives, HOST stays External: a block without a position carries on at the last tempo (HostSync).
    const bool external = mode == 1 && (valid || machine.clockSource() == ClockSource::External);
    machine.setClockSource(mode == 2 ? ClockSource::Held : external ? ClockSource::External : ClockSource::Internal);
    // CK's low fraction at the DAW's sixteenth (the previous tempo while it gives none).
    const double ms = valid ? 15000.0 / host.bpm : hostSync.stepMs();
    const double lowFrac = ms > 0.0 ? clockShape(rotationFor(ms)).lowFrac : 0.5;

    // Main plus each voice switched to OWN whose output the DAW has enabled; the others stay in Main.
    float* const mainOut = getBusBuffer(buffer, false, 0).getWritePointer(0);
    float* own[kVoices] = {};
    for (int v = 0; v < kVoices; ++v)
        if (auto* bus = getBus(false, v + 1); pOut[v]->load() > 0.5f && bus != nullptr && bus->isEnabled()
            && bus->getNumberOfChannels() == 2 && getChannelIndexInProcessBlockBuffer(false, v + 1, 1) < buffer.getNumChannels())
            own[v] = getBusBuffer(buffer, false, v + 1).getWritePointer(0);

    // A block longer than prepareToPlay announced is played in prepared-size pieces, each with its events and edges.
    const double pps = valid ? host.bpm / 60.0 / hostRate : 0.0;   // quarter notes a sample
    for (int at = 0, e = 0; at < n; at += chunk) {
        const int len = juce::jmin(chunk, n - at);
        int nCk = 0;
        if (external) {
            HostTime h = host;
            if (valid && at > 0) {   // the DAW's position at this piece, wrapped as the DAW loops
                h.ppq += at * pps;
                if (h.looping && h.loopEnd > h.loopStart && host.ppq < h.loopEnd && h.ppq >= h.loopEnd)
                    h.ppq = h.loopStart + std::fmod(h.ppq - h.loopEnd, h.loopEnd - h.loopStart);
            }
            nCk = hostSync.process(len, h, c.timeSig, lowFrac, edges.data(), (int)edges.size());
            machine.setStepMs(hostSync.stepMs());   // the roll's ganged half moves only when it changes
        }
        const int e0 = e;
        for (; e < nEv && events[(size_t)e].offset < at + len; ++e) events[(size_t)e].offset -= at;
        float* ownAt[kVoices];
        for (int v = 0; v < kVoices; ++v) ownAt[v] = own[v] ? own[v] + at : nullptr;
        machine.process(mainOut + at, ownAt, len, events.data() + e0, e - e0, edges.data(), nCk);
    }

    // The same mono signal on every channel of a bus, scaled and limited (each bus its own limiter; one taken into use
    // starts from silence, as the voice's tap does).
    const auto finish = [&](int bus) {
        auto b = getBusBuffer(buffer, false, bus);
        float* x = b.getWritePointer(0);
        Limiter& lim = limiters[(size_t)bus];
        for (int i = 0; i < n; ++i) x[i] = lim.process(x[i] * kOutputScale);
        for (int ch = 1; ch < b.getNumChannels(); ++ch) b.copyFrom(ch, 0, b, 0, 0, n);
    };
    finish(0);
    for (int v = 0; v < kVoices; ++v) {
        if (own[v] != nullptr) {
            if (!ownWas[(size_t)v]) limiters[(size_t)v + 1].reset();
            finish(v + 1);
        }
        ownWas[(size_t)v] = own[v] != nullptr;
    }

    publishView();
    if (const Bank b = machine.saveBank(); b != published) {
        published = b;
        bankOut.write(b);
    }
}

// The APVTS state, plus the bank (saveBank's block as hex) and the format.
void DeekoProcessor::getStateInformation(juce::MemoryBlock& dest)
{
    const juce::ScopedLock lock(stateLock);
    bankOut.read(saved);   // newer from the audio thread, if any
    auto state = apvts.copyState();
    state.setProperty("bank", juce::String::toHexString(saved.data(), (int)saved.size(), 0), nullptr);
    state.setProperty("format", kFormat, nullptr);
    if (auto xml = state.createXml()) copyXmlToBinary(*xml, dest);
}

// Format 2 (twelve sections): the parameters, and the bank unless it is bad. A newer format: the parameters only (the
// bank is kept). An older one, or none (piece 5's six rows): refused whole, nothing changes.
void DeekoProcessor::setStateInformation(const void* data, int size)
{
    auto xml = getXmlFromBinary(data, size);
    if (xml == nullptr || !xml->hasTagName(apvts.state.getType())) return;
    auto state = juce::ValueTree::fromXml(*xml);
    const int format = state.getProperty("format", 0);
    if (format < kFormat) {
        DBG("Deeko: an older state (format " << format << "): not loaded");
        return;
    }
    const juce::String hex = state.getProperty("bank").toString();
    state.removeProperty("bank", nullptr);
    state.removeProperty("format", nullptr);
    apvts.replaceState(state);
    if (format > kFormat) {
        DBG("Deeko: a newer state (format " << format << "): the parameters loaded, the patterns kept");
        return;
    }
    if (hex.isEmpty()) return;   // no bank saved
    juce::MemoryBlock mb;
    mb.loadFromHexString(hex);
    PatternBank check;
    if (mb.getSize() != kBankBytes || !deeko::loadBank(check, static_cast<const uint8_t*>(mb.getData()), mb.getSize())) {
        DBG("Deeko: the saved patterns are damaged: the current ones kept");
        return;
    }
    const juce::ScopedLock lock(stateLock);
    // Keep this read: it drops a snapshot the audio thread published before this load, which a save before the next
    // block would otherwise take as newer than the loaded bank.
    bankOut.read(saved);
    std::memcpy(saved.data(), mb.getData(), kBankBytes);
    if (prepared) bankIn.write(saved);   // applied at the next block's start
    else machine.loadBank(saved.data(), saved.size());   // no audio running
}

juce::AudioProcessorEditor* DeekoProcessor::createEditor() { return new DeekoEditor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new DeekoProcessor(); }
