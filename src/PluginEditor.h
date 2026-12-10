// The panel: the original's look (lit step buttons, faders, lit instrument buttons, a CANCEL a row and GENERAL CANCEL,
// knobs and switches along the bottom) in our own artwork, with a row per sound where the original paired two sounds
// on each of six rows, and the pattern picker in place of the card slot. It talks to the machine only through
// pushPanel, readView and the parameter attachments.
#pragma once
#include "PluginProcessor.h"

// The panel font, D-DIN (SIL OFL 1.1), compiled in so the panel looks the same on every OS.
juce::Typeface::Ptr panelTypeface(bool bold);

// A row of radio buttons bound to one choice parameter (SEQUENCER, the time signature, a sound's MAIN/OWN).
class SwitchRow : public juce::Component
{
public:
    SwitchRow(juce::RangedAudioParameter& param, juce::StringArray labels);
    void resized() override;

private:
    juce::OwnedArray<juce::TextButton> buttons;
    juce::ParameterAttachment attachment;
};

class DeekoLookAndFeel : public juce::LookAndFeel_V4
{
public:
    DeekoLookAndFeel();
    juce::Typeface::Ptr getTypefaceForFont(const juce::Font&) override; // dialogs, tooltips: D-DIN too
    void drawRotarySlider(juce::Graphics&, int x, int y, int w, int h, float pos, float start, float end, juce::Slider&) override;
    void drawLinearSlider(juce::Graphics&, int x, int y, int w, int h, float pos, float min, float max,
                          juce::Slider::SliderStyle, juce::Slider&) override;
    juce::Font getTextButtonFont(juce::TextButton&, int buttonHeight) override;
};

// A momentary panel button: mouse down and up go to onPress, wherever the mouse is let go. state: 0 off, 1 dim, 2 lit.
class PadButton : public juce::Component, public juce::SettableTooltipClient
{
public:
    enum Style { Step, Lamp, Plain, Slot, Key };   // Lamp: red, lit; Plain: a grey round CANCEL
    PadButton(Style s, juce::String face = {}) : style(s), text(std::move(face)) {}
    std::function<void(bool down)> onPress;
    void setState(int s) { if (s != state) { state = s; repaint(); } }
    int getState() const { return state; }
    void paint(juce::Graphics&) override;
    void mouseDown(const juce::MouseEvent&) override { if (onPress) onPress(true); }
    void mouseUp(const juce::MouseEvent&) override { if (onPress) onPress(false); }

private:
    Style style;
    juce::String text;
    int state = 0;
};

class DeekoEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit DeekoEditor(DeekoProcessor&);
    ~DeekoEditor() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&) override;   // Space = START, Return = STOP, while they do something

    // The panel's handlers (the buttons call them; so do the tests).
    void stepButton(int row, int step, bool down);     // the cell sets on the up (the machine's reading)
    void cancelButton(int row, bool down);             // row kVoices: GENERAL CANCEL
    void transportButton(bool start, bool down);
    void slotButton(int slot);                         // after COPY: copies the playing slot there
    void copyButton();
    // What the 30 Hz timer does: read the newest view and redraw what changed.
    void refresh();
    int cellState(int row, int step) const { return steps[row * 16 + step]->getState(); }
    // Row v's on/off, fader and MAIN/OWN (its buttons in that order), for the tests.
    const juce::TextButton& onButton(int v) const { return selects[v]; }
    const juce::Slider& fader(int v) const { return levels[v]; }
    const juce::Component& outSwitch(int v) const { return *outs[v]; }

private:
    void timerCallback() override { refresh(); }
    bool send(std::initializer_list<deeko::PanelEvent> e);   // false: the FIFO was full, nothing sent
    bool transportActive() const { return ui.source == deeko::ClockSource::Internal; }

    DeekoProcessor& processor;
    DeekoLookAndFeel lnf;
    juce::TooltipWindow tooltips { this };

    UiView ui {};                       // the newest view read
    int shownStep = -1;                 // the step number lit under the grid
    juce::String bpmText;               // SPEED's readout
    uint16_t held[deeko::kVoices] {};   // step buttons down (released when the panel closes)
    bool copyArmed = false;

    juce::OwnedArray<PadButton> steps, cancels, slots; // steps: row * 16 + step; cancels: twelve rows, then GENERAL
    PadButton start { PadButton::Lamp }, stop { PadButton::Lamp }, hold { PadButton::Lamp };
    PadButton copy { PadButton::Key, "COPY" };
    juce::ParameterAttachment holdAtt;

    juce::Slider speed, volume, levels[deeko::kVoices];
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    std::unique_ptr<SA> speedAtt, volumeAtt, levelAtt[deeko::kVoices];
    juce::TextButton selects[deeko::kVoices];
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;
    std::unique_ptr<BA> selectAtt[deeko::kVoices];
    juce::OwnedArray<SwitchRow> outs;   // MAIN / OWN, a row each
    SwitchRow timesig, seqmode;

    std::unique_ptr<juce::Drawable> logo; // embedded assets/defbox_logo.svg
    juce::Image decal;                    // Myrtle sticker, rendered once from assets/myrtle_decal.svg
    juce::HyperlinkButton sourceLink { "github.com/rommix0/deeko", juce::URL("https://github.com/rommix0/deeko") };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DeekoEditor)
};
