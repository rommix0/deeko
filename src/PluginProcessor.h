// The plugin and standalone app: parameters -> Controls each block, the panel's events through a FIFO, MIDI notes and
// program changes, the DAW's transport under HOST, Main plus twelve voice outputs, the view published for the editor,
// the saved state (parameters and the pattern bank).
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <vector>
#include "Handoff.h"
#include "Machine.h"

// What the editor draws, published by the audio thread after each block. source: the machine's clock source (START,
// STOP and SPEED do nothing under External). bpm: the step rate as BPM, SPEED's or, under External, the DAW's (its last
// tempo once it stops giving one).
struct UiView { deeko::PanelView v; bool hostDriving; double bpm; deeko::ClockSource source; };

// Each Voice's parameter IDs, level_/sel_/out_<id> (Triggers.h order; CHARLESTON is hihat), for the processor and the
// panel alike. Fixed once a VST3 ships.
inline constexpr const char* kVoiceId[deeko::kVoices] = { "bassdrum", "block1", "timbale1", "block2", "clave", "triangle",
                                                          "hihat", "timbale2", "snare", "cymbal2", "cymbal1",
                                                          "rollingdrum" };

class DeekoProcessor : public juce::AudioProcessor
{
public:
    // Every output (Main and each OWN bus): all twelve struck at once, every level and VOLUME at 1, peak at 1.142
    // unscaled (measured), so Main at 0.845 (-1.46 dBFS).
    static constexpr float kOutputScale = 1.48f;   // the try-out's "a bit quiet": twice piece 5's 0.74 (+6 dB)
    // Untouched to 0.7 (-3.1 dBFS), then a tanh knee that never reaches -1 dBFS: all twelve struck at once with every
    // level and VOLUME at 1 (1.69 after the scale) stays under it.
    static float softClip(float x)
    {
        constexpr float k = 0.7f, c = 0.89f - k;   // the ceiling: 0.89, just under -1 dBFS
        const float a = std::abs(x);
        return a <= k ? x : std::copysign(k + c * std::tanh((a - k) / c), x);
    }

    DeekoProcessor();

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Deeko"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    // The sixteen pattern slots as programs: VST3 has no program-change event, and JUCE's wrapper makes the host's
    // program-change parameter only for more than one program. setCurrentProgram (any thread) asks for a slot, picked
    // at the next block's start as the panel's picker does (while running, at the bar's end); out of range is ignored.
    // getCurrentProgram: the playing slot as last published.
    int getNumPrograms() override { return deeko::PatternBank::kSlots; }
    int getCurrentProgram() override { return playingOut.load(std::memory_order_relaxed); }
    void setCurrentProgram(int i) override { if (i >= 0 && i < deeko::PatternBank::kSlots) programIn.store(i); }
    const juce::String getProgramName(int i) override
    {
        return i >= 0 && i < deeko::PatternBank::kSlots ? "Pattern " + juce::String(i + 1) : juce::String();
    }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    // Panel interface (message thread). pushPanel: false if the FIFO can't take them all (nothing queued).
    bool pushPanel(const deeko::PanelEvent* e, int n);
    // The newest view, or the last one read if none is newer (a panel reopened with no audio running still shows it).
    // true if newer than the last read. One reader: the message thread.
    bool readView(UiView& v)
    {
        const bool fresh = view.read(lastView);
        v = lastView;
        return fresh;
    }
    // Tests only, on the thread that calls processBlock (lastTriggers: the last prepared-size piece of the block).
    const deeko::Machine& engine() const { return machine; }

    juce::AudioProcessorValueTreeState apvts;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    static BusesProperties buses();
    deeko::Controls controls() const;
    void publishView();   // the writer side of `view`: the audio thread, or prepareToPlay

    deeko::Machine machine;
    std::atomic<bool> prepared { false };
    int chunk = 512;                                     // the prepared block size: longer blocks are split
    double hostRate = 48000.0;

    // Panel events: one writer (message thread), one reader (audio thread).
    static constexpr int kPanelQueue = 256;
    juce::AbstractFifo panelFifo { kPanelQueue + 1 };   // an AbstractFifo holds one less than its size
    std::array<deeko::PanelEvent, kPanelQueue + 1> panelQueue {};
    // A block's events: the panel's and a setCurrentProgram's at offset 0, then up to kMidiMax MIDI notes and program
    // changes (extras dropped).
    static constexpr int kMidiMax = 256;
    std::array<deeko::PanelEvent, kPanelQueue + 1 + kMidiMax> events {};
    std::atomic<int> programIn { -1 };                   // setCurrentProgram's slot, -1 for none
    std::atomic<int> playingOut { 0 };                   // the playing slot, published with the view

    // HOST: the DAW's sixteenths as CK edges. Room for the prepared block at kMaxBpm; past it HostSync drops edges and
    // re-derives the position next block.
    static constexpr double kMaxBpm = 2000.0;
    deeko::HostSync hostSync;
    std::vector<deeko::ClockEdge> edges;                 // sized in prepareToPlay
    int lastMode = -1;

    // The bank across threads: the audio thread publishes it after a block that changed it; getStateInformation reads
    // the newest. setStateInformation hands a loaded bank to the audio thread for the next block's start.
    static constexpr int kFormat = 2;   // 2: twelve sections (a level, on and output per voice), bank v2
    using Bank = std::array<uint8_t, deeko::kBankBytes>;
    deeko::TripleBuffer<Bank> bankOut, bankIn;
    Bank published {};                                   // audio thread: the last bank written to bankOut
    Bank saved {};                                       // state calls: the newest bank they know
    // The state calls may come from more than one thread (some hosts save from a worker): they share bankOut's reader
    // side, bankIn's writer side and `saved` under this lock. The audio thread never takes it.
    juce::CriticalSection stateLock;

    deeko::TripleBuffer<UiView> view;
    UiView lastView {};                                  // readView's: the last view read

    std::atomic<float>* pSpeed = nullptr; std::atomic<float>* pVolume = nullptr;
    std::atomic<float>* pLevel[deeko::kVoices] = {};
    std::atomic<float>* pSel[deeko::kVoices] = {};
    std::atomic<float>* pOut[deeko::kVoices] = {};
    std::atomic<float>* pTimeSig = nullptr; std::atomic<float>* pHold = nullptr; std::atomic<float>* pSeqMode = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DeekoProcessor)
};
