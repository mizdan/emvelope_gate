#include "PluginEditor.h"
#include "Presets.h"

namespace gateui
{

namespace
{
// The prototype's colours.
const juce::Colour background { 0xff101116 };
const juce::Colour panelFill  { 0xff1b1d25 };
const juce::Colour grid       { 0xff2c2f3c };
const juce::Colour text       { 0xffcdd0da };
const juce::Colour dim        { 0xff767b8c };
const juce::Colour faint      { 0xff464a5a };
const juce::Colour waveform   { 0xff555864 };
const juce::Colour lit        { 0xff46301a };
const juce::Colour orange     { 0xffff963c };
const juce::Colour green      { 0xff5adc8c };
const juce::Colour cyan       { 0xff50beff };

constexpr float axisLow = 0.1f, axisHigh = 1000.0f;
constexpr int refreshHz = 30;

juce::Font mono (float height, bool bold = false)
{
    return juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), height,
                                          bold ? juce::Font::bold : juce::Font::plain));
}

float frequencyToY (float hz, juce::Rectangle<float> area)
{
    const float t = std::log (juce::jmax (hz, axisLow) / axisLow) / std::log (axisHigh / axisLow);
    return area.getBottom() - juce::jlimit (0.0f, 1.0f, t) * area.getHeight();
}

void drawPanel (juce::Graphics& g, juce::Rectangle<float> area, const juce::String& title)
{
    g.setColour (panelFill);
    g.fillRoundedRectangle (area, 5.0f);
    g.setColour (dim);
    g.setFont (mono (13.0f));
    g.drawText (title, area.reduced (8.0f, 4.0f).removeFromTop (16.0f), juce::Justification::centredLeft, false);
}

juce::Rectangle<float> plotArea (juce::Rectangle<float> area)
{
    return area.withTrimmedTop (24.0f).reduced (6.0f, 0.0f).withTrimmedBottom (6.0f);
}

/** Polyline through count points; point (i) gives each one. */
template <typename Function>
juce::Path trace (int count, Function&& point)
{
    juce::Path path;

    for (int i = 0; i < count; ++i)
    {
        const juce::Point<float> p = point (i);

        if (i == 0)
            path.startNewSubPath (p);
        else
            path.lineTo (p);
    }

    return path;
}

juce::RangedAudioParameter& parameterOf (EnvelopeGateProcessor& processor, const char* id)
{
    auto* parameter = processor.getValueTreeState().getParameter (id);
    jassert (parameter != nullptr);
    return *parameter;
}
} // namespace

//==============================================================================
LookAndFeel::LookAndFeel()
{
    setColour (juce::PopupMenu::backgroundColourId, panelFill);
    setColour (juce::PopupMenu::textColourId, text);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, lit);
    setColour (juce::PopupMenu::highlightedTextColourId, text);
    setColour (juce::Label::textColourId, text);
    setColour (juce::Label::textWhenEditingColourId, text);
    setColour (juce::TextEditor::backgroundColourId, grid);
    setColour (juce::TextEditor::highlightColourId, orange.withAlpha (0.4f));
    setColour (juce::TextEditor::focusedOutlineColourId, orange);
    setColour (juce::CaretComponent::caretColourId, orange);
}

juce::Font LookAndFeel::getPopupMenuFont() { return mono (14.0f); }

juce::Slider::SliderLayout LookAndFeel::getSliderLayout (juce::Slider& slider)
{
    // Keep room for half a thumb at each end.
    return { slider.getLocalBounds().reduced (6, 0), {} };
}

void LookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height, float position,
                                    float, float, juce::Slider::SliderStyle, juce::Slider&)
{
    const auto track = juce::Rectangle<int> (x, y, width, height).toFloat().withSizeKeepingCentre ((float) width, 6.0f);
    g.setColour (grid);
    g.fillRoundedRectangle (track, 3.0f);
    g.setColour (orange);
    g.fillRoundedRectangle (track.withRight (position), 3.0f);
    g.setColour (text);
    g.fillEllipse (juce::Rectangle<float> (12.0f, 12.0f).withCentre ({ position, track.getCentreY() }));
}

//==============================================================================
void ParameterSlider::Track::mouseDown (const juce::MouseEvent& event)
{
    if (event.mods.isPopupMenu())
        onReset();
    else
        juce::Slider::mouseDown (event);
}

ParameterSlider::ParameterSlider (juce::RangedAudioParameter& p, juce::String captionText)
    : parameter (p), caption (std::move (captionText)), attachment (p, slider)
{
    slider.setSliderStyle (juce::Slider::LinearHorizontal);
    slider.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    slider.setDoubleClickReturnValue (true, p.convertFrom0to1 (p.getDefaultValue()));
    slider.onReset = [this] { slider.setValue (slider.getDoubleClickReturnValue(), juce::sendNotificationSync); };
    slider.onValueChange = [this] { updateText(); };
    addAndMakeVisible (slider);

    value.setFont (mono (13.0f));
    value.setJustificationType (juce::Justification::centredRight);
    value.setBorderSize ({});
    value.setEditable (false, true, true);
    value.onTextChange = [this]
    {
        const auto typed = value.getText().trim();

        if (typed.containsAnyOf ("0123456789"))
            slider.setValue (parameter.convertFrom0to1 (parameter.getValueForText (typed)), juce::sendNotificationSync);

        updateText();
    };
    addAndMakeVisible (value);
    updateText();
}

void ParameterSlider::updateText()
{
    const auto shown = parameter.getText (parameter.convertTo0to1 ((float) slider.getValue()), 0);
    const auto unit = parameter.getLabel();
    value.setText (unit.isEmpty() || unit == "x" || unit == "%" ? shown + unit : shown + " " + unit,
                   juce::dontSendNotification);
}

void ParameterSlider::paint (juce::Graphics& g)
{
    g.setColour (dim);
    g.setFont (mono (13.0f));
    g.drawText (caption, 6, 0, getWidth(), 16, juce::Justification::centredLeft, false);
}

void ParameterSlider::resized()
{
    value.setBounds (getWidth() - 116, 0, 110, 16);
    slider.setBounds (0, 15, getWidth(), 18);
}

//==============================================================================
ToggleButton::ToggleButton (juce::RangedAudioParameter& p, juce::String on, juce::String off)
    : onText (std::move (on)), offText (std::move (off)),
      attachment (p, [this] (float v) { current = v; repaint(); })
{
    attachment.sendInitialUpdate();
}

ToggleButton::ToggleButton (juce::RangedAudioParameter& p, juce::String label, int choiceIndex)
    : onText (label), offText (label), choice (choiceIndex),
      attachment (p, [this] (float v) { current = v; repaint(); })
{
    attachment.sendInitialUpdate();
}

bool ToggleButton::isOn() const
{
    return choice >= 0 ? juce::roundToInt (current) == choice : current > 0.5f;
}

void ToggleButton::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);
    const bool on = isOn();

    g.setColour (on ? lit : panelFill);
    g.fillRoundedRectangle (bounds, 4.0f);
    g.setColour (on ? orange : grid);
    g.drawRoundedRectangle (bounds, 4.0f, 1.0f);
    g.setColour (on ? text : dim);
    g.setFont (mono (13.0f));
    g.drawText (on ? onText : offText, getLocalBounds(), juce::Justification::centred, false);
}

void ToggleButton::mouseDown (const juce::MouseEvent& event)
{
    if (event.mods.isLeftButtonDown())
        attachment.setValueAsCompleteGesture (choice >= 0 ? (float) choice : (isOn() ? 0.0f : 1.0f));
}

//==============================================================================
MappingPlot::MappingPlot (EnvelopeGateProcessor& p)
    : processor (p),
      curveParameter (parameterOf (p, "curve")),
      blendParameter (parameterOf (p, "blend")),
      curve (curveParameter, [this] (float) { repaint(); }),
      blend (blendParameter, [this] (float) { repaint(); })
{
}

void MappingPlot::setLevels (float newEnvelope, float newFrequency)
{
    envelope = newEnvelope;
    frequency = newFrequency;
    repaint();
}

void MappingPlot::paint (juce::Graphics& g)
{
    drawPanel (g, getLocalBounds().toFloat(), "mapping  drag: curve  wheel: blend");

    const auto area = getLocalBounds().toFloat().withTrimmedLeft (44.0f).withTrimmedRight (14.0f)
                                                .withTrimmedTop (48.0f).withTrimmedBottom (26.0f);
    g.setFont (mono (12.0f));

    for (float decade : { 0.1f, 1.0f, 10.0f, 100.0f, 1000.0f })
    {
        const float y = frequencyToY (decade, area);
        g.setColour (grid);
        g.drawHorizontalLine (juce::roundToInt (y), area.getX(), area.getRight());
        g.setColour (dim);
        g.drawText (juce::String (decade, decade < 1.0f ? 1 : 0),
                    juce::Rectangle<float> (0.0f, y - 7.0f, area.getX() - 5.0f, 14.0f),
                    juce::Justification::centredRight, false);
    }

    auto parameters = processor.readGateParameters();
    const double tempo = processor.meterTempo;
    constexpr int points = 240;

    auto draw = [&] (double blendAmount, juce::Colour colour, float thickness, bool quantise)
    {
        parameters.blend = blendAmount;
        g.setColour (colour);
        g.strokePath (trace (points, [&] (int i)
        {
            const float x = (float) i / (points - 1);
            double hz = gate::GateEngine::mapFrequency (x, parameters);

            if (quantise && hz < gate::GateEngine::syncCeilingHz)
                hz = gate::GateEngine::divisionFrequency (gate::GateEngine::nearestDivision (hz, tempo), tempo);

            return juce::Point<float> (area.getX() + x * area.getWidth(), frequencyToY ((float) hz, area));
        }), juce::PathStrokeType (thickness));
    };

    const double chosen = parameters.blend;
    draw (0.0, faint, 1.0f, false);
    draw (1.0, faint, 1.0f, false);
    draw (chosen, orange, 2.0f, parameters.sync);

    g.setColour (green);
    g.fillEllipse (juce::Rectangle<float> (12.0f, 12.0f)
                       .withCentre ({ area.getX() + envelope * area.getWidth(), frequencyToY (frequency, area) }));

    g.setColour (dim);
    g.drawText ("env 0", area.withY (area.getBottom() + 5.0f).withHeight (14.0f), juce::Justification::centredLeft, false);
    g.drawText ("env 1", area.withY (area.getBottom() + 5.0f).withHeight (14.0f), juce::Justification::centredRight, false);
    g.setColour (text);
    g.drawText ("curve " + curveParameter.getCurrentValueAsText() + "  blend " + blendParameter.getCurrentValueAsText(),
                getLocalBounds().reduced (8, 0).withY (22).withHeight (16), juce::Justification::centredRight, false);
}

void MappingPlot::mouseDown (const juce::MouseEvent& event)
{
    if (event.mods.isPopupMenu())
    {
        curve.setValueAsCompleteGesture (curveParameter.convertFrom0to1 (curveParameter.getDefaultValue()));
        blend.setValueAsCompleteGesture (blendParameter.convertFrom0to1 (blendParameter.getDefaultValue()));
        return;
    }

    dragging = true;
    dragStart = curveParameter.convertFrom0to1 (curveParameter.getValue());
    curve.beginGesture();
}

void MappingPlot::mouseDrag (const juce::MouseEvent& event)
{
    if (dragging)
        curve.setValueAsPartOfGesture (juce::jlimit (0.1f, 5.0f,
            dragStart * std::exp ((float) event.getDistanceFromDragStartY() * 0.01f)));
}

void MappingPlot::mouseUp (const juce::MouseEvent&)
{
    if (dragging)
        curve.endGesture();

    dragging = false;
}

void MappingPlot::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& wheel)
{
    const float direction = wheel.isReversed ? -1.0f : 1.0f;
    blend.setValueAsCompleteGesture (juce::jlimit (0.0f, 1.0f, blendParameter.getValue() + direction * wheel.deltaY * 0.2f));
}

//==============================================================================
Scopes::Scopes() { setInterceptsMouseClicks (false, false); }

void Scopes::add (const ScopeFrame& frame)
{
    recent[(size_t) recentPosition] = frame;
    recentPosition = (recentPosition + 1) % scopeLength;

    if (++historyCount >= framesPerHistoryPoint)
    {
        historyCount = 0;
        history[(size_t) historyPosition] = frame;
        historyPosition = (historyPosition + 1) % historyLength;
    }
}

void Scopes::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    const juce::PathStrokeType thin (1.0f), thick (2.0f);

    auto past = [this] (int i) -> const ScopeFrame& { return history[(size_t) ((historyPosition + i) % historyLength)]; };
    auto now  = [this] (int i) -> const ScopeFrame& { return recent[(size_t) ((recentPosition + i) % scopeLength)]; };

    {
        const auto box = bounds.withHeight (160.0f);
        drawPanel (g, box, "envelope (green)  /  gate freq, log 0.1-1000 Hz (orange)  4 s");
        const auto area = plotArea (box);
        auto x = [area] (int i) { return area.getX() + area.getWidth() * (float) i / (historyLength - 1); };

        g.setColour (green);
        g.strokePath (trace (historyLength, [&] (int i)
            { return juce::Point<float> (x (i), area.getBottom() - past (i).envelope * area.getHeight()); }), thick);
        g.setColour (orange);
        g.strokePath (trace (historyLength, [&] (int i)
            { return juce::Point<float> (x (i), frequencyToY (past (i).frequency, area)); }), thin);
    }

    auto scopeX = [] (juce::Rectangle<float> area, int i)
        { return area.getX() + area.getWidth() * (float) i / (scopeLength - 1); };

    {
        const auto box = bounds.withY (168.0f).withHeight (140.0f);
        drawPanel (g, box, "gate gain   last 93 ms");
        const auto area = plotArea (box).reduced (0.0f, 3.0f);
        g.setColour (cyan);
        g.strokePath (trace (scopeLength, [&] (int i)
            { return juce::Point<float> (scopeX (area, i), area.getBottom() - now (i).gain * area.getHeight()); }), thin);
    }

    {
        const auto box = bounds.withY (316.0f).withBottom (bounds.getBottom());
        drawPanel (g, box, "output (orange)   input (grey)");
        const auto area = plotArea (box);
        g.setColour (grid);
        g.drawHorizontalLine (juce::roundToInt (area.getCentreY()), area.getX(), area.getRight());

        auto wave = [&] (juce::Colour colour, auto low, auto high)
        {
            g.setColour (colour);
            g.strokePath (trace (scopeLength * 2, [&] (int i)
            {
                const auto& frame = now (i / 2);
                const float v = juce::jlimit (-1.0f, 1.0f, i % 2 == 0 ? high (frame) : low (frame));
                return juce::Point<float> (scopeX (area, i / 2), area.getCentreY() - v * area.getHeight() * 0.5f);
            }), thin);
        };

        wave (waveform, [] (const ScopeFrame& f) { return f.inputLow; },  [] (const ScopeFrame& f) { return f.inputHigh; });
        wave (orange,   [] (const ScopeFrame& f) { return f.outputLow; }, [] (const ScopeFrame& f) { return f.outputHigh; });
    }
}

//==============================================================================
PresetSelector::PresetSelector (juce::AudioProcessorValueTreeState& s) : state (s) { refresh(); }

void PresetSelector::refresh()
{
    const int found = presets::findActive (state);
    const int shown = found >= 0 ? found : presets::findLastLoaded (state);

    if (found != active || shown != last)
    {
        active = found;
        last = shown;
        repaint();
    }
}

void PresetSelector::step (int direction)
{
    const int count = (int) presets::all().size();
    last = (last + direction + count) % count;
    presets::load (state, presets::all()[(size_t) last]);
    refresh();
}

void PresetSelector::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (panelFill);
    g.fillRoundedRectangle (bounds, 4.0f);
    g.setColour (grid);
    g.drawRoundedRectangle (bounds, 4.0f, 1.0f);

    g.setFont (mono (14.0f));
    g.setColour (dim);
    g.drawText ("<", getLocalBounds().removeFromLeft (getHeight()), juce::Justification::centred, false);
    g.drawText (">", getLocalBounds().removeFromRight (getHeight()), juce::Justification::centred, false);

    // A star marks a preset whose controls have been changed since.
    g.setColour (text);
    g.drawText (presets::all()[(size_t) last].name + (active < 0 ? " *" : ""),
                getLocalBounds(), juce::Justification::centred, false);
}

void PresetSelector::mouseDown (const juce::MouseEvent& event)
{
    if (event.x < getHeight())
        step (-1);
    else if (event.x >= getWidth() - getHeight())
        step (1);
    else
        showMenu();
}

void PresetSelector::showMenu()
{
    juce::PopupMenu menu;

    for (int i = 0; i < (int) presets::all().size(); ++i)
        menu.addItem (i + 1, presets::all()[(size_t) i].name, true, i == active);

    menu.setLookAndFeel (&getLookAndFeel());
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withParentComponent (getTopLevelComponent()),
                        [safe = juce::Component::SafePointer<PresetSelector> (this)] (int result)
                        {
                            if (safe != nullptr && result > 0)
                            {
                                safe->last = result - 1;
                                safe->step (0);
                            }
                        });
}

//==============================================================================
Panel::Panel (EnvelopeGateProcessor& p)
    : processor (p),
      inverted  (parameterOf (p, "inverted"),  "Inverted", "Normal"),
      retrigger (parameterOf (p, "retrigger"), "Pick Retrigger", "Pick Retrigger"),
      sync      (parameterOf (p, "sync"),      "Tempo Sync", "Tempo Sync"),
      bypass    (parameterOf (p, "bypass"),    "Bypassed", "Bypass"),
      sourceInput     (parameterOf (p, "source"), "Input", 0),
      sourceSidechain (parameterOf (p, "source"), "Sidechain", 1),
      presetSelector (p.getValueTreeState()),
      mapping (p)
{
    setLookAndFeel (&lookAndFeel);

    const std::pair<const char*, const char*> controls[] =
    {
        { "minFreq", "Min gate freq" },     { "maxFreq", "Max gate freq" },
        { "sensitivity", "Env sensitivity" }, { "attack", "Env attack" },
        { "release", "Env release" },       { "blend", "Lin <-> Exp blend" },
        { "curve", "Mapping curvature" },   { "duty", "Duty cycle" },
        { "depth", "Gate depth" },          { "smoothing", "Edge smoothing" },
        { "threshold", "Pick threshold" },  { "output", "Output" },
    };

    for (const auto& [id, caption] : controls)
        addAndMakeVisible (sliders.add (new ParameterSlider (parameterOf (p, id), caption)));

    for (auto* c : std::initializer_list<juce::Component*> { &inverted, &retrigger, &sync, &bypass, &sourceInput,
                                                             &sourceSidechain, &presetSelector, &mapping, &scopes })
        addAndMakeVisible (c);

    // Whatever queued up while no editor was open is out of date.
    for (ScopeFrame stale; processor.scopeQueue.pop (stale);) {}

    lastAttackCount = processor.attackCount;
    setSize (designWidth, designHeight);
    refresh();
}

Panel::~Panel() { setLookAndFeel (nullptr); }

void Panel::refresh()
{
    bool fresh = false;

    for (ScopeFrame frame; processor.scopeQueue.pop (frame);)
    {
        scopes.add (frame);
        fresh = true;
    }

    envelope = processor.meterEnvelope;
    frequency = juce::jmax (axisLow, processor.meterFrequency.load());

    const int attacks = processor.attackCount;
    pickGlow = attacks != lastAttackCount ? 1.0f : juce::jmax (0.0f, pickGlow - 5.0f / refreshHz);
    lastAttackCount = attacks;

    if (fresh)
        scopes.repaint();

    mapping.setLevels (envelope, frequency);
    presetSelector.refresh();
    status = describeStatus();
    repaint (330, 0, 530, 58);      // readouts
    repaint (872, 506, 296, 64);    // status
}

juce::String Panel::describeStatus() const
{
    const auto parameters = processor.readGateParameters();
    juce::String result;

    if (processor.isSidechainMissing())
        result << "Sidechain not connected: using input\n";
    else if (processor.isUsingSidechain() && envelope < 0.001f)
        result << "No signal on the sidechain\n";

    if (parameters.sync)
    {
        const double tempo = processor.meterTempo;
        result << juce::String (tempo, 1) << " BPM  ";

        if (frequency <= gate::GateEngine::syncCeilingHz)
        {
            const int division = gate::GateEngine::nearestDivision (frequency, tempo);
            result << (division >= -2 ? "1/" + juce::String (juce::roundToInt (4.0 * std::exp2 (division)))
                                      : juce::String (juce::roundToInt (std::exp2 (-2 - division))) + " bars");
        }
        else
        {
            result << "free above 20 Hz";
        }
    }

    return result;
}

void Panel::paint (juce::Graphics& g)
{
    g.fillAll (background);

    g.setColour (orange);
    g.setFont (mono (18.0f, true));
    g.drawText ("ENVELOPE GATE", 18, 12, 300, 22, juce::Justification::centredLeft, false);
    g.setColour (dim);
    g.setFont (mono (13.0f));
    g.drawText ("gate speed follows your picking", 18, 34, 300, 16, juce::Justification::centredLeft, false);

    const bool audioRate = frequency >= 20.0f;
    g.setColour (audioRate ? cyan : orange);
    g.setFont (mono (30.0f, true));
    g.drawText (juce::String (frequency, 2) + " Hz", 338, 12, 200, 36, juce::Justification::centredRight, false);
    g.setFont (mono (13.0f));
    g.drawText (audioRate ? "audio-rate" : "rhythmic chop", 556, 14, 120, 16, juce::Justification::centredLeft, false);
    g.setColour (dim);
    g.drawText ("period " + juce::String (1000.0f / frequency, 1) + " ms", 556, 32, 140, 16, juce::Justification::centredLeft, false);

    const juce::Rectangle<float> bar (700.0f, 16.0f, 90.0f, 12.0f);
    g.setColour (grid);
    g.fillRoundedRectangle (bar, 3.0f);
    g.setColour (green);
    g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * envelope), 3.0f);
    g.setColour (text);
    g.drawText ("env", 796, 14, 60, 16, juce::Justification::centredLeft, false);

    const auto lamp = juce::Rectangle<float> (12.0f, 12.0f).withPosition (700.0f, 34.0f);
    g.setColour (orange.withAlpha (0.25f * pickGlow));
    g.fillEllipse (lamp.expanded (4.0f));
    g.setColour (grid.interpolatedWith (orange, pickGlow));
    g.fillEllipse (lamp);
    g.setColour (text);
    g.drawText ("pick", 720, 32, 60, 16, juce::Justification::centredLeft, false);

    g.setColour (dim);
    g.drawText ("Envelope source", 872, 442, 296, 16, juce::Justification::centredLeft, false);
    g.drawFittedText (status, 872, 508, 296, 56, juce::Justification::topLeft, 3, 1.0f);
}

void Panel::resized()
{
    for (int i = 0; i < sliders.size(); ++i)
        sliders[i]->setBounds (12, 62 + i * 42, 308, 34);

    scopes.setBounds (338, 62, 524, 504);
    mapping.setBounds (872, 62, 296, 290);
    presetSelector.setBounds (872, 16, 296, 30);

    inverted.setBounds  (872, 362, 146, 28);
    retrigger.setBounds (1022, 362, 146, 28);
    sync.setBounds      (872, 398, 146, 28);
    bypass.setBounds    (1022, 398, 146, 28);
    sourceInput.setBounds     (872, 464, 146, 28);
    sourceSidechain.setBounds (1022, 464, 146, 28);
}

} // namespace gateui

//==============================================================================
EnvelopeGateEditor::EnvelopeGateEditor (EnvelopeGateProcessor& p)
    : juce::AudioProcessorEditor (&p), panel (p)
{
    using gateui::Panel;
    addAndMakeVisible (panel);

    setResizable (true, false);
    setResizeLimits (Panel::designWidth / 2, Panel::designHeight / 2, Panel::designWidth * 2, Panel::designHeight * 2);

    if (auto* constrainer = getConstrainer())
        constrainer->setFixedAspectRatio ((double) Panel::designWidth / (double) Panel::designHeight);

    setSize (Panel::designWidth, Panel::designHeight);
    startTimerHz (gateui::refreshHz);
}

void EnvelopeGateEditor::paint (juce::Graphics& g) { g.fillAll (gateui::background); }

void EnvelopeGateEditor::resized()
{
    panel.setTransform (juce::AffineTransform::scale ((float) getWidth() / (float) gateui::Panel::designWidth));
    panel.setBounds (0, 0, gateui::Panel::designWidth, gateui::Panel::designHeight);
}
