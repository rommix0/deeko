// The plugin and standalone app: parameters -> Controls each block, the panel's events through a FIFO, Main plus
// twelve voice outputs, the view published for the editor.
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include "Handoff.h"
#include "Machine.h"

// What the editor draws, published by the audio thread after each block.
struct UiView { deeko::PanelView v; bool hostDriving; double bpm; };

class DeekoProcessor : public juce::AudioProcessor
{
public:
    // Every output (Main and each OWN bus): the 1.195 peak of all twelve struck at once lands at 0.884, under -1 dBFS.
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

    juce::AudioProcessorValueTreeState apvts;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    static BusesProperties buses();
    deeko::Controls controls() const;

    deeko::Machine machine;
    bool prepared = false;
    int chunk = 512;                                     // the prepared block size: longer blocks are split

    // Panel events: one writer (message thread), one reader (audio thread).
    static constexpr int kPanelQueue = 256;
    juce::AbstractFifo panelFifo { kPanelQueue + 1 };   // an AbstractFifo holds one less than its size
    std::array<deeko::PanelEvent, kPanelQueue + 1> panelQueue {};
    std::array<deeko::PanelEvent, kPanelQueue> panelBlock {};

    deeko::TripleBuffer<UiView> view;

    std::atomic<float>* pSpeed = nullptr; std::atomic<float>* pVolume = nullptr;
    std::atomic<float>* pLevel[6] = {};
    std::atomic<float>* pSel[deeko::kVoices] = {};
    std::atomic<float>* pOut[deeko::kVoices] = {};
    std::atomic<float>* pTimeSig = nullptr; std::atomic<float>* pHold = nullptr; std::atomic<float>* pSeqMode = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DeekoProcessor)
};
