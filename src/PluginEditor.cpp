#include "PluginEditor.h"
#include <BinaryData.h>

using namespace deeko;

namespace {
// The original's colours: a cream case, black panels, orange step keys, small red lamps, black knobs.
const juce::Colour kBody { 0xff1b1b1d }, kCream { 0xffede4cd }, kCreamLow { 0xffd9ceb2 }, kPanel { 0xff141414 },
    kInk { 0xff222222 }, kInkDim { 0xff6e6a60 }, kLabel { 0xffe9e3d2 }, kLabelDim { 0xff8d897f },
    kStepOff { 0xff6b3b1a }, kStepSet { 0xffc4621d }, kStepLit { 0xffffb446 }, kRed { 0xffe5392b },
    kRedOff { 0xff4d1c17 }, kKey { 0xff2c2c2e }, kKnob { 0xff0d0d0e };
// Parameter IDs and panel names per Voice (Triggers.h order). CHARLESTON is shown as HI-HAT.
const char* const kVoiceId[kVoices] = { "bassdrum", "block1", "timbale1", "block2", "clave", "triangle",
                                        "hihat", "timbale2", "snare", "cymbal2", "cymbal1", "rollingdrum" };
const char* const kVoiceName[kVoices] = { "BASS DRUM", "BLOCK 1", "TIMBALE 1", "BLOCK 2", "CLAVE", "TRIANGLE",
                                          "HI-HAT", "TIMBALE 2", "SNARE", "CYMBAL 2", "CYMBAL 1", "ROLLING DRUM" };

// Layout (logical pixels; the window is 1100 x 600).
constexpr int kW = 1100, kH = 600;
const juce::Rectangle<int> kCase { 8, 4, 1084, 528 }, kGrid { 20, 16, 880, 314 }, kStrip { 20, 342, 880, 104 };
constexpr int kRowY0 = 66, kRowPitch = 44, kRowH = 26;              // the six rows
constexpr int kFaderX = 46, kFaderW = 106, kSelX = 156, kSelW = 84;   // a row's fader and its two instrument buttons
constexpr int kStepX0 = 342, kStepPitch = 31, kStepW = 27;           // 16 step keys, a gap every four
constexpr int kCancelCx = 878, kRound = 26;
constexpr int kNumY = 316;                                           // step numbers under the grid
constexpr int kRightX = 918, kRightW = 158;                          // the cream area right of the grid
constexpr int kSlotY0 = 136, kSlotPitchX = 40, kSlotPitchY = 34, kSlotW = 34, kSlotH = 28;
constexpr int kKnobY = 366, kKnobSize = 62, kSpeedX = 36, kVolumeX = 122;
constexpr int kLampY = 384, kStartX = 222, kStopX = 280, kHoldX = 338, kLampSize = 30;
constexpr int kOutY = 482, kOutX0 = 122, kOutGroup = 156, kOutW = 74;

int stepX(int s) { return kStepX0 + s * kStepPitch + (s / 4) * 6; }
int rowY(int r) { return kRowY0 + r * kRowPitch; }
const juce::Rectangle<int> kReadout { 16, 430, 120, 14 };            // SPEED's BPM

// Labels are D-DIN Bold, small print D-DIN Regular: DIN lettering, as on equipment panels.
juce::Font labelFont(float h, bool bold = true) { return juce::Font(juce::FontOptions(panelTypeface(bold)).withHeight(h)); }
}

juce::Typeface::Ptr panelTypeface(bool bold)
{
    static const auto regular = juce::Typeface::createSystemTypefaceFor(BinaryData::DDIN_ttf, BinaryData::DDIN_ttfSize);
    static const auto heavy = juce::Typeface::createSystemTypefaceFor(BinaryData::DDINBold_ttf, BinaryData::DDINBold_ttfSize);
    return bold ? heavy : regular;
}

// SwitchRow ------------------------------------------------------------------

SwitchRow::SwitchRow(juce::RangedAudioParameter& param, juce::StringArray labels)
    : attachment(param, [this](float v) {
          const int idx = juce::roundToInt(v);
          for (int i = 0; i < buttons.size(); ++i) buttons[i]->setToggleState(i == idx, juce::dontSendNotification);
      })
{
    for (int i = 0; i < labels.size(); ++i) {
        auto* b = buttons.add(new juce::TextButton(labels[i]));
        b->setClickingTogglesState(false);
        b->setWantsKeyboardFocus(false);
        b->setConnectedEdges((i > 0 ? juce::Button::ConnectedOnLeft : 0) | (i < labels.size() - 1 ? juce::Button::ConnectedOnRight : 0));
        b->onClick = [this, i] { attachment.setValueAsCompleteGesture((float)i); };
        addAndMakeVisible(b);
    }
    attachment.sendInitialUpdate();
}

void SwitchRow::resized()
{
    auto r = getLocalBounds();
    const int w = r.getWidth() / juce::jmax(1, buttons.size());
    for (auto* b : buttons) b->setBounds(r.removeFromLeft(w));
}

// Look and feel ---------------------------------------------------------------

DeekoLookAndFeel::DeekoLookAndFeel()
{
    setColour(juce::TextButton::buttonColourId, kKey);
    setColour(juce::TextButton::buttonOnColourId, kRed);
    setColour(juce::TextButton::textColourOffId, kLabel);
    setColour(juce::TextButton::textColourOnId, juce::Colours::white);
    setColour(juce::ComboBox::outlineColourId, juce::Colour(0xff4a4a4c));   // the buttons' outline
    setColour(juce::TooltipWindow::backgroundColourId, kPanel);
    setColour(juce::TooltipWindow::textColourId, kLabel);
}

void DeekoLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float start, float end, juce::Slider&)
{
    const auto area = juce::Rectangle<int>(x, y, w, h).toFloat().reduced(10.0f);
    const float radius = juce::jmin(area.getWidth(), area.getHeight()) * 0.5f;
    const auto c = area.getCentre();
    const float angle = start + pos * (end - start);

    g.setColour(kLabelDim);                    // scale ticks round the knob
    for (int i = 0; i <= 10; ++i) {
        const float a = start + (end - start) * (float)i / 10.0f;
        const juce::Point<float> dir(std::sin(a), -std::cos(a));
        g.drawLine(juce::Line<float>(c + dir * (radius + 2.5f), c + dir * (radius + (i % 5 == 0 ? 8.0f : 5.5f))), 1.2f);
    }
    g.setColour(juce::Colour(0xff3a3a3c));     // a grey skirt, the black cap, a faint rim highlight
    g.fillEllipse(juce::Rectangle<float>(radius * 2, radius * 2).withCentre(c));
    g.setColour(kKnob);
    g.fillEllipse(juce::Rectangle<float>(radius * 2 - 6, radius * 2 - 6).withCentre(c));
    g.setColour(juce::Colours::white.withAlpha(0.15f));
    g.drawEllipse(juce::Rectangle<float>(radius * 2 - 10, radius * 2 - 10).withCentre(c), 1.0f);
    juce::Path pointer;
    pointer.addRoundedRectangle(-1.5f, -radius + 3.0f, 3.0f, radius * 0.6f, 1.2f);
    g.setColour(kLabel);
    g.fillPath(pointer, juce::AffineTransform::rotation(angle).translated(c));
}

// The row faders: a slot, and a silver cap with a line across it.
void DeekoLookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float, float,
                                        juce::Slider::SliderStyle, juce::Slider&)
{
    const float cy = (float)y + (float)h * 0.5f;
    g.setColour(juce::Colour(0xff050505));
    g.fillRoundedRectangle((float)x, cy - 2.5f, (float)w, 5.0f, 2.5f);
    const auto cap = juce::Rectangle<float>(14.0f, (float)h - 2.0f).withCentre({ pos, cy });
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xffe4e4e2), cap.getTopLeft(), juce::Colour(0xff9a9a98),
                                           cap.getBottomLeft(), false));
    g.fillRoundedRectangle(cap, 2.0f);
    g.setColour(juce::Colour(0xff303030));
    g.drawVerticalLine(juce::roundToInt(pos), cap.getY() + 3.0f, cap.getBottom() - 3.0f);
}

juce::Typeface::Ptr DeekoLookAndFeel::getTypefaceForFont(const juce::Font& f)
{
    return panelTypeface(f.isBold() || f.getTypefaceStyle().containsIgnoreCase("Bold"));
}

juce::Font DeekoLookAndFeel::getTextButtonFont(juce::TextButton&, int buttonHeight)
{
    return labelFont(juce::jmin(11.5f, (float)buttonHeight * 0.5f));
}

// Panel buttons ----------------------------------------------------------------

void PadButton::paint(juce::Graphics& g)
{
    const bool down = isMouseButtonDown();
    auto r = getLocalBounds().toFloat().reduced(1.0f);
    if (down) r = r.translated(0.0f, 1.0f);
    switch (style) {
    case Step: {
        const auto face = state == 2 ? kStepLit : state == 1 ? kStepSet : kStepOff;
        if (state == 2) {                                   // the lamp's glow round the key
            g.setColour(kStepLit.withAlpha(0.35f));
            g.fillRoundedRectangle(getLocalBounds().toFloat(), 4.0f);
        }
        g.setGradientFill(juce::ColourGradient(face.brighter(0.15f), r.getTopLeft(), face.darker(down ? 0.4f : 0.2f),
                                               r.getBottomLeft(), false));
        g.fillRoundedRectangle(r.reduced(1.0f), 2.5f);
        g.setColour(juce::Colours::black.withAlpha(0.5f));
        g.drawRoundedRectangle(r.reduced(1.0f), 2.5f, 1.0f);
        break;
    }
    case Lamp:
    case Plain: {
        const auto c = style == Plain ? juce::Colour(0xffb9b9b6) : state == 2 ? kRed : kRedOff;
        if (style == Lamp && state == 2) {
            g.setColour(kRed.withAlpha(0.3f));
            g.fillEllipse(getLocalBounds().toFloat());
        }
        const auto d = r.reduced(3.0f);
        g.setColour(juce::Colour(0xff050505));
        g.fillEllipse(d.expanded(2.0f));
        g.setGradientFill(juce::ColourGradient(c.brighter(0.3f), d.getTopLeft(), c.darker(down ? 0.5f : 0.25f),
                                               d.getBottomRight(), false));
        g.fillEllipse(d);
        break;
    }
    case Slot:
    case Key: {
        const auto face = state == 2 ? kStepLit : kKey;
        g.setColour(face.darker(down ? 0.4f : 0.0f));
        g.fillRoundedRectangle(r, 3.0f);
        g.setColour(juce::Colours::black.withAlpha(0.6f));
        g.drawRoundedRectangle(r, 3.0f, 1.0f);
        g.setColour(state == 2 ? kInk : kLabel);
        g.setFont(labelFont(style == Slot ? 13.0f : 12.0f));
        g.drawText(text, r.toNearestInt(), juce::Justification::centred);
        if (style == Slot && state == 1) {                   // a slot with a pattern in it: a dot
            g.setColour(kStepSet);
            g.fillEllipse(r.getRight() - 8.0f, r.getY() + 3.0f, 5.0f, 5.0f);
        }
        break;
    }
    }
}

// Editor ---------------------------------------------------------------------

DeekoEditor::DeekoEditor(DeekoProcessor& p)
    : AudioProcessorEditor(p), processor(p),
      holdAtt(*p.apvts.getParameter("hold"), [this](float v) { hold.setState(v > 0.5f ? 2 : 0); }),
      timesig(*p.apvts.getParameter("timesig"), { "x16", "x15", "x12", "x10", "x9", "x6", "x5" }),
      seqmode(*p.apvts.getParameter("seqmode"), { "INT", "HOST", "OFF" })
{
    setLookAndFeel(&lnf);

    logo = juce::Drawable::createFromImageData(BinaryData::defbox_logo_svg, BinaryData::defbox_logo_svgSize);
    if (auto art = juce::Drawable::createFromImageData(BinaryData::myrtle_decal_svg, BinaryData::myrtle_decal_svgSize)) {
        art->replaceColour(juce::Colours::black, kLabel); // drawn black in the file; rendered once at 3x for HiDPI
        constexpr int px = 120;
        decal = juce::Image(juce::Image::ARGB, px, px, true);
        juce::Graphics dg(decal);
        art->drawWithin(dg, juce::Rectangle<float>((float)px, (float)px), juce::RectanglePlacement::centred, 1.0f);
    }
    sourceLink.setFont(labelFont(10.5f, false), false, juce::Justification::centredLeft);
    sourceLink.setColour(juce::HyperlinkButton::textColourId, kStepSet.brighter(0.3f));
    sourceLink.setTooltip("Source code (opens in your browser)");
    sourceLink.setWantsKeyboardFocus(false);
    addAndMakeVisible(sourceLink);

    const auto add = [this](juce::Component& c) {
        c.setWantsKeyboardFocus(false);
        addAndMakeVisible(c);
    };
    for (int r = 0; r < 6; ++r)
        for (int s = 0; s < 16; ++s) {
            auto* b = steps.add(new PadButton(PadButton::Step));
            b->onPress = [this, r, s](bool down) { stepButton(r, s, down); };
            add(*b);
        }
    for (int r = 0; r <= 6; ++r) {
        auto* b = cancels.add(new PadButton(PadButton::Plain));
        b->onPress = [this, r](bool down) { cancelButton(r, down); };
        b->setTooltip(r == 6 ? "GENERAL CANCEL: clears every row" : "CANCEL: clears this row");
        add(*b);
    }
    for (int s = 0; s < 16; ++s) {
        auto* b = slots.add(new PadButton(PadButton::Slot, juce::String(s + 1)));
        b->onPress = [this, s](bool down) { if (down) slotButton(s); };
        add(*b);
    }
    copy.onPress = [this](bool down) { if (down) copyButton(); };
    copy.setTooltip("COPY, then a slot: copies the playing pattern onto it");
    start.onPress = [this](bool down) { transportButton(true, down); };
    stop.onPress = [this](bool down) { transportButton(false, down); };
    start.setTooltip("START (Space)");
    stop.setTooltip("STOP (Return)");
    hold.onPress = [this](bool down) { if (down) holdAtt.setValueAsCompleteGesture(hold.getState() == 2 ? 0.0f : 1.0f); };
    holdAtt.sendInitialUpdate();
    for (auto* c : { &copy, &start, &stop, &hold }) add(*c);

    for (auto* k : { &speed, &volume }) {
        k->setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        k->setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        add(*k);
    }
    speedAtt = std::make_unique<SA>(p.apvts, "speed", speed);
    volumeAtt = std::make_unique<SA>(p.apvts, "volume", volume);
    for (int r = 0; r < 6; ++r) {
        levels[r].setSliderStyle(juce::Slider::LinearHorizontal);
        levels[r].setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        add(levels[r]);
        // ponytail: until the twelve-row panel (sections Task 4), panel row r's fader is its pair's first voice's level.
        levelAtt[r] = std::make_unique<SA>(p.apvts, juce::String("level_") + kVoiceId[2 * r], levels[r]);
    }
    for (int v = 0; v < kVoices; ++v) {
        selects[v].setButtonText(kVoiceName[v]);
        selects[v].setClickingTogglesState(true);
        add(selects[v]);
        selectAtt[v] = std::make_unique<BA>(p.apvts, juce::String("sel_") + kVoiceId[v], selects[v]);
        outs[v].setButtonText(kVoiceName[v]);
        outs[v].setClickingTogglesState(true);
        outs[v].setColour(juce::TextButton::buttonColourId, kCreamLow);
        outs[v].setColour(juce::TextButton::buttonOnColourId, kStepSet);
        outs[v].setColour(juce::TextButton::textColourOffId, kInk);
        outs[v].setTooltip("Lit: on its own output (when the DAW has it enabled), out of Main");
        add(outs[v]);
        outAtt[v] = std::make_unique<BA>(p.apvts, juce::String("out_") + kVoiceId[v], outs[v]);
    }
    add(timesig);
    add(seqmode);

    setWantsKeyboardFocus(true);
    setSize(kW, kH);
    refresh();
    startTimerHz(30);
}

DeekoEditor::~DeekoEditor()
{
    // Nothing stays held down once the panel is gone.
    for (int r = 0; r < 6; ++r)
        for (int s = 0; s < 16; ++s)
            if (held[r] >> s & 1) stepButton(r, s, false);
    setLookAndFeel(nullptr);
}

bool DeekoEditor::send(std::initializer_list<PanelEvent> e)
{
    return processor.pushPanel(e.begin(), (int)e.size());   // ponytail: a full FIFO (256) drops the click
}

void DeekoEditor::stepButton(int row, int step, bool down)
{
    const auto bit = uint16_t(1u << step);
    if (down == ((held[row] & bit) != 0)) return;   // a second down, or an up without its down
    // ponytail: until the twelve-row panel (sections Task 4), a panel row r is both its pair's rows, 2r and 2r + 1.
    if (send({ { 0, PanelEvent::Step, 2 * row, step, down }, { 0, PanelEvent::Step, 2 * row + 1, step, down } }))
        held[row] ^= bit;   // refused: the key stays as it was
}

void DeekoEditor::cancelButton(int row, bool down)
{
    if (row == 6) send({ { 0, PanelEvent::GeneralCancel, row, 0, down } });
    else send({ { 0, PanelEvent::RowCancel, 2 * row, 0, down }, { 0, PanelEvent::RowCancel, 2 * row + 1, 0, down } });
}

void DeekoEditor::transportButton(bool isStart, bool down)
{
    send({ { 0, isStart ? PanelEvent::Start : PanelEvent::Stop, 0, 0, down } });
}

void DeekoEditor::slotButton(int slot)
{
    refresh();   // the playing slot, newest
    PanelEvent e { 0, copyArmed ? PanelEvent::CopySlot : PanelEvent::SelectSlot };
    e.slot = copyArmed ? ui.v.playing : slot;
    e.to = slot;
    copyArmed = false;
    copy.setState(0);
    send({ e });
}

void DeekoEditor::copyButton()
{
    copyArmed = !copyArmed;
    copy.setState(copyArmed ? 2 : 0);
}

bool DeekoEditor::keyPressed(const juce::KeyPress& key)
{
    refresh();
    if (!transportActive()) return false;   // they'd do nothing here: let the DAW have Space / Return
    bool isStart;
    if (key == juce::KeyPress::spaceKey) isStart = true;
    else if (key == juce::KeyPress::returnKey) isStart = false;
    else return false;
    transportButton(isStart, true);
    transportButton(isStart, false);
    return true;
}

void DeekoEditor::refresh()
{
    processor.readView(ui);
    const PanelView& v = ui.v;
    const juce::uint32 now = juce::Time::getMillisecondCounter();

    const int cur = v.step;   // the step whose line last rose: -1 while stopped and until a START's first step

    // A cell is lit while its step plays (from the step and the stored cells: the real lamp pulses with CK, which a
    // 30 Hz panel would show as flicker) or while its lamp is lit (HOLD); a set cell otherwise dim.
    for (int r = 0; r < 6; ++r)
        for (int s = 0; s < 16; ++s) {
            const bool set = v.stored[2 * r] >> s & 1, lamp = v.lamps[2 * r] >> s & 1;   // the pair's first row
            steps[r * 16 + s]->setState(lamp || (set && s == cur) ? 2 : set ? 1 : 0);
        }
    if (cur != shownStep) {
        shownStep = cur;
        repaint(kGrid.getX(), kNumY - 2, kGrid.getWidth(), 18);
    }

    // The playing slot lit, a pending one blinking until it lands, a slot with a pattern marked.
    const bool blink = (now / 250) % 2 == 0;
    for (int s = 0; s < 16; ++s)
        slots[s]->setState(s == v.playing || (s == v.pending && blink) ? 2 : (v.slotsUsed >> s & 1) ? 1 : 0);
    start.setState(v.running ? 2 : 0);

    // Controls that do nothing right now are dimmed, not hidden: SPEED while the DAW clocks the machine, START and
    // STOP whenever the clock isn't the panel's.
    const bool speedActive = ui.source != ClockSource::External;
    if (speed.isEnabled() != speedActive) {
        speed.setEnabled(speedActive);
        speed.setAlpha(speedActive ? 1.0f : 0.4f);
    }
    for (auto* b : { &start, &stop }) b->setAlpha(transportActive() ? 1.0f : 0.4f);

    const juce::String text = juce::String(ui.bpm, 1) + (speedActive ? " BPM" : " BPM DAW");
    if (text != bpmText) {
        bpmText = text;
        repaint(kReadout);
    }
}

void DeekoEditor::resized()
{
    for (int r = 0; r < 6; ++r) {
        const int y = rowY(r);
        levels[r].setBounds(kFaderX, y, kFaderW, kRowH);
        for (int s = 0; s < 16; ++s) steps[r * 16 + s]->setBounds(stepX(s), y, kStepW, kRowH);
        cancels[r]->setBounds(kCancelCx - kRound / 2, y, kRound, kRound);
    }
    for (int v = 0; v < kVoices; ++v) {
        const int r = kPairOf[v], lower = kLowerOf[v];
        selects[v].setBounds(kSelX + lower * (kSelW + 4), rowY(r) + 1, kSelW, kRowH - 2);
        outs[v].setBounds(kOutX0 + r * kOutGroup + lower * (kOutW + 4), kOutY, kOutW, 24);
    }
    cancels[6]->setBounds(kCancelCx - kRound / 2, 26, kRound, kRound);
    for (int s = 0; s < 16; ++s)
        slots[s]->setBounds(kRightX + (s % 4) * kSlotPitchX, kSlotY0 + (s / 4) * kSlotPitchY, kSlotW, kSlotH);
    copy.setBounds(kRightX, kSlotY0 + 4 * kSlotPitchY + 4, 3 * kSlotPitchX + kSlotW, kSlotH);
    speed.setBounds(kSpeedX, kKnobY, kKnobSize, kKnobSize);
    volume.setBounds(kVolumeX, kKnobY, kKnobSize, kKnobSize);
    start.setBounds(kStartX, kLampY, kLampSize, kLampSize);
    stop.setBounds(kStopX, kLampY, kLampSize, kLampSize);
    hold.setBounds(kHoldX, kLampY, kLampSize, kLampSize);
    timesig.setBounds(410, 386, 7 * 34, 26);
    seqmode.setBounds(690, 386, 3 * 62, 26);
    sourceLink.setBounds(64, 563, 190, 13);
}

void DeekoEditor::paint(juce::Graphics& g)
{
    g.fillAll(kBody);
    g.setGradientFill(juce::ColourGradient(kCream, 0.0f, (float)kCase.getY(), kCreamLow, 0.0f, (float)kCase.getBottom(), false));
    g.fillRoundedRectangle(kCase.toFloat(), 8.0f);
    for (auto r : { kGrid, kStrip }) {
        g.setColour(kPanel);
        g.fillRoundedRectangle(r.toFloat(), 5.0f);
    }

    const auto text = [&](const juce::String& s, juce::Rectangle<int> r, float size, juce::Colour c, bool bold = true,
                          juce::Justification j = juce::Justification::centred) {
        g.setColour(c);
        g.setFont(labelFont(size, bold));
        g.drawText(s, r, j);
    };

    // The grid: column titles, row letters, step numbers (the playing step's lit), CANCEL and GENERAL CANCEL.
    text("LEVEL", { kFaderX, 34, kFaderW, 14 }, 11.0f, kLabel);
    text("INSTRUMENTS", { kSelX, 34, 2 * kSelW + 4, 14 }, 11.0f, kLabel);
    text("GENERAL CANCEL", { 700, 32, kCancelCx - kRound / 2 - 8 - 700, 14 }, 11.0f, kLabel, true,
         juce::Justification::centredRight);
    for (int r = 0; r < 6; ++r) text(juce::String::charToString(juce::juce_wchar('A' + r)), { 26, rowY(r), 18, kRowH }, 14.0f, kLabel);
    for (int s = 0; s < 16; ++s)
        text(juce::String(s + 1), { stepX(s), kNumY, kStepW, 12 }, 11.0f, s == shownStep ? kStepLit : kLabelDim);
    text("CANCEL", { kCancelCx - 26, kNumY, 52, 12 }, 10.0f, kLabel);
    g.setColour(juce::Colour(0xff3a3a3a));          // the line joining the row CANCELs, as on the original
    g.drawVerticalLine(kCancelCx + kRound / 2 + 6, (float)rowY(0) + 6.0f, (float)rowY(5) + kRowH - 6.0f);

    // The bottom strip.
    text("SPEED", { kSpeedX - 10, 350, kKnobSize + 20, 14 }, 11.0f, kLabel);
    text("VOLUME", { kVolumeX - 10, 350, kKnobSize + 20, 14 }, 11.0f, kLabel);
    text(bpmText, kReadout, 11.0f, ui.source == ClockSource::External ? kStepLit : kLabel);
    const char* lampNames[3] = { "START", "STOP", "HOLD" };
    const int lampX[3] = { kStartX, kStopX, kHoldX };
    for (int i = 0; i < 3; ++i) text(lampNames[i], { lampX[i] - 12, kLampY + kLampSize + 4, kLampSize + 24, 14 }, 11.0f, kLabel);
    text("TIME SIGNATURE", { 410, 366, 7 * 34, 14 }, 11.0f, kLabel);
    text("SEQUENCER", { 690, 366, 3 * 62, 14 }, 11.0f, kLabel);
    text("SPACE = START    RETURN = STOP", { 196, 352, 196, 12 }, 9.5f, kLabelDim, false);
    text("STEPS COUNTED PER BAR", { 410, 418, 7 * 34, 12 }, 9.5f, kLabelDim, false);
    text(juce::String::fromUTF8("INT  \xc2\xb7  HOST (THE DAW'S TEMPO)  \xc2\xb7  OFF"),{ 670, 418, 226, 12 }, 9.5f, kLabelDim, false);

    // Right: the logo with a striped DEEKO under it, then the pattern picker in place of the card slot.
    if (logo != nullptr) {
        const juce::Rectangle<float> logoArea { (float)kRightX, 26.0f, (float)kRightW, 22.0f };
        logo->drawWithin(g, logoArea, juce::RectanglePlacement::centred, 1.0f);
        juce::GlyphArrangement glyphs;
        glyphs.addLineOfText(labelFont(100.0f), "DEEKO", 0.0f, 0.0f);
        juce::Path name;
        glyphs.createPath(name);
        const auto nb = name.getBounds();
        const float h = 38.0f, slant = 0.2f, w = nb.getWidth() * h / nb.getHeight() + slant * h;
        name.applyTransform(juce::AffineTransform::translation(-nb.getX(), -nb.getY())
                                .scaled(h / nb.getHeight())
                                .followedBy(juce::AffineTransform::shear(-slant, 0.0f))
                                .translated((float)kRightX + ((float)kRightW - w) * 0.5f + slant * h, 58.0f));
        g.setColour(kStepSet);
        g.fillPath(name);
        g.setColour(kCream);                           // the logo's speed-stripes cut through the name
        const auto nr = name.getBounds().expanded(2.0f, 0.0f);
        for (float f : { 0.709f, 0.777f, 0.849f, 0.925f })
            g.fillRect(juce::Rectangle<float>(nr.getX(), 58.0f + f * h, nr.getWidth(), 0.037f * h));
    }
    text("PATTERN", { kRightX, kSlotY0 - 20, kRightW, 14 }, 12.0f, kInk);
    g.setFont(labelFont(10.0f, false));
    g.setColour(kInkDim);
    g.drawFittedText("Lit: playing.\nBlinking: next, at the bar's end.\nCOPY, then a slot: the playing\npattern copied onto it.",
                     juce::Rectangle<int>(kRightX, kSlotY0 + 5 * kSlotPitchY + 2, kRightW, 56),
                     juce::Justification::topLeft, 4);

    // OWN outputs, grouped by row.
    text("OWN OUTPUTS", { 24, kOutY - 2, 96, 14 }, 11.0f, kInk, true, juce::Justification::centredLeft);
    text("lit: its own output", { 24, kOutY + 12, 96, 12 }, 9.5f, kInkDim, false, juce::Justification::centredLeft);
    for (int r = 0; r < 6; ++r)
        text(juce::String::charToString(juce::juce_wchar('A' + r)), { kOutX0 + r * kOutGroup, kOutY - 18, 2 * kOutW + 4, 14 },
             11.0f, kInk);

    // Credits, below the case: Myrtle decal, copyright, source link (a component), licence.
    if (decal.isValid())
        g.drawImage(decal, juce::Rectangle<float>(18.0f, 542.0f, 40.0f, 40.0f), juce::RectanglePlacement::centred);
    text(juce::String::fromUTF8("\xc2\xa9 2026 Anthony C. Bartman"), { 64, 548, 220, 13 }, 10.5f, kLabel, true,
         juce::Justification::centredLeft);
    text(juce::String::fromUTF8("AGPLv3 \xc2\xb7 provided without warranty"), { 64, 578, 220, 12 }, 10.0f,
         juce::Colour(0xff9a9690), false, juce::Justification::centredLeft);
}
