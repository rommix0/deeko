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

class DeekoProcessor : public juce::AudioProcessor
{
public:
    // Every output (Main and each OWN bus): all twelve struck at once, every level and VOLUME at 1, peak at 1.142
    // unscaled (measured), so Main at 0.845 (-1.46 dBFS).
    static constexpr float kOutputScale = 0.74f;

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

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    // Panel interface (message thread). pushPanel: false if the FIFO can't take them all (nothing queued).
    bool pushPanel(const deeko::PanelEvent* e, int n);
    bool readView(UiView& v) { return view.read(v); }   // true if newer than the last read
    // Tests only, on the thread that calls processBlock (lastTriggers: the last prepared-size piece of the block).
    const deeko::Machine& engine() const { return machine; }

    juce::AudioProcessorValueTreeState apvts;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    static BusesProperties buses();
    deeko::Controls controls() const;

    deeko::Machine machine;
    std::atomic<bool> prepared { false };
    int chunk = 512;                                     // the prepared block size: longer blocks are split
    double hostRate = 48000.0;

    // Panel events: one writer (message thread), one reader (audio thread).
    static constexpr int kPanelQueue = 256;
    juce::AbstractFifo panelFifo { kPanelQueue + 1 };   // an AbstractFifo holds one less than its size
    std::array<deeko::PanelEvent, kPanelQueue + 1> panelQueue {};
    // A block's events: the panel's at offset 0, then up to kMidiMax MIDI notes and program changes (extras dropped).
    static constexpr int kMidiMax = 256;
    std::array<deeko::PanelEvent, kPanelQueue + kMidiMax> events {};

    // HOST: the DAW's sixteenths as CK edges. Room for the prepared block at kMaxBpm; past it HostSync drops edges and
    // re-derives the position next block.
    static constexpr double kMaxBpm = 2000.0;
    deeko::HostSync hostSync;
    std::vector<deeko::ClockEdge> edges;                 // sized in prepareToPlay
    int lastMode = -1;

    // The bank across threads: the audio thread publishes it after a block that changed it; getStateInformation reads
    // the newest. setStateInformation hands a loaded bank to the audio thread for the next block's start.
    static constexpr int kFormat = 1;
    using Bank = std::array<uint8_t, deeko::kBankBytes>;
    deeko::TripleBuffer<Bank> bankOut, bankIn;
    Bank published {};                                   // audio thread: the last bank written to bankOut
    Bank saved {};                                       // state calls: the newest bank they know
    // The state calls may come from more than one thread (some hosts save from a worker): they share bankOut's reader
    // side, bankIn's writer side and `saved` under this lock. The audio thread never takes it.
    juce::CriticalSection stateLock;

    deeko::TripleBuffer<UiView> view;

    std::atomic<float>* pSpeed = nullptr; std::atomic<float>* pVolume = nullptr;
    std::atomic<float>* pLevel[6] = {};
    std::atomic<float>* pSel[deeko::kVoices] = {};
    std::atomic<float>* pOut[deeko::kVoices] = {};
    std::atomic<float>* pTimeSig = nullptr; std::atomic<float>* pHold = nullptr; std::atomic<float>* pSeqMode = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DeekoProcessor)
};
