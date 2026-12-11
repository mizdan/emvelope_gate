#pragma once

#include <JuceHeader.h>

#include "PluginProcessor.h"

namespace gateui
{

class LookAndFeel : public juce::LookAndFeel_V4
{
public:
    LookAndFeel();

    juce::Slider::SliderLayout getSliderLayout (juce::Slider&) override;
    void drawLinearSlider (juce::Graphics&, int x, int y, int width, int height, float position,
                           float minimum, float maximum, juce::Slider::SliderStyle, juce::Slider&) override;
    juce::Font getPopupMenuFont() override;
};

/** Caption, value and track. Right-click or double-click the track to reset;
    double-click the value to type one. */
class ParameterSlider : public juce::Component
{
public:
    ParameterSlider (juce::RangedAudioParameter&, juce::String caption);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Track : juce::Slider
    {
        void mouseDown (const juce::MouseEvent&) override;
        std::function<void()> onReset;
    };

    void updateText();

    juce::RangedAudioParameter& parameter;
    juce::String caption;
    juce::Label value;
    Track slider;
    juce::SliderParameterAttachment attachment;
};

/** Lit while on. Follows a bool parameter, or one value of a choice. */
class ToggleButton : public juce::Component
{
public:
    ToggleButton (juce::RangedAudioParameter&, juce::String onText, juce::String offText);
    ToggleButton (juce::RangedAudioParameter&, juce::String text, int choice);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    bool isOn() const;

    juce::String onText, offText;
    int choice = -1;
    float current = 0.0f;
    juce::ParameterAttachment attachment;
};

/** The envelope-to-frequency curve with the live operating point. */
class MappingPlot : public juce::Component
{
public:
    explicit MappingPlot (EnvelopeGateProcessor&);

    void setLevels (float newEnvelope, float newFrequency);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    EnvelopeGateProcessor& processor;
    juce::RangedAudioParameter& curveParameter;
    juce::RangedAudioParameter& blendParameter;
    juce::ParameterAttachment curve, blend;
    float envelope = 0.0f, frequency = 1.0f;
    float dragStart = 1.0f;
    bool dragging = false;
};

/** Envelope and speed history, gate shape, and input against output. */
class Scopes : public juce::Component
{
public:
    Scopes();

    void add (const ScopeFrame&);
    void paint (juce::Graphics&) override;

    static constexpr int scopeLength = 512;     // 93 ms of frames
    static constexpr int historyLength = 360;   // 4 s
    static constexpr int framesPerHistoryPoint = 61;

private:
    std::array<ScopeFrame, scopeLength> recent {};
    std::array<ScopeFrame, historyLength> history {};
    int recentPosition = 0, historyPosition = 0, historyCount = 0;
};

/** Previous / name / next. The name opens the full list. */
class PresetSelector : public juce::Component
{
public:
    explicit PresetSelector (juce::AudioProcessorValueTreeState&);

    void refresh();
    void step (int direction);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    void showMenu();

    juce::AudioProcessorValueTreeState& state;
    int active = -1, last = 0;
};

//==============================================================================
/** The whole face, laid out in a fixed design space and scaled by the editor. */
class Panel : public juce::Component
{
public:
    static constexpr int designWidth = 1180;
    static constexpr int designHeight = 580;

    explicit Panel (EnvelopeGateProcessor&);
    ~Panel() override;

    /** Pulls new data from the processor. Called by the editor's timer. */
    void refresh();

    void paint (juce::Graphics&) override;
    void resized() override;

    PresetSelector& getPresetSelector() { return presetSelector; }
    MappingPlot& getMappingPlot() { return mapping; }

private:
    juce::String describeStatus() const;

    EnvelopeGateProcessor& processor;
    LookAndFeel lookAndFeel;

    juce::OwnedArray<ParameterSlider> sliders;
    ToggleButton inverted, retrigger, sync, bypass, sourceInput, sourceSidechain;
    PresetSelector presetSelector;
    MappingPlot mapping;
    Scopes scopes;

    float envelope = 0.0f, frequency = 1.0f;
    float pickGlow = 0.0f;
    int lastAttackCount = 0;
    juce::String status;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Panel)
};

} // namespace gateui

//==============================================================================
class EnvelopeGateEditor : public juce::AudioProcessorEditor,
                           private juce::Timer
{
public:
    explicit EnvelopeGateEditor (EnvelopeGateProcessor&);

    void paint (juce::Graphics&) override;
    void resized() override;

    gateui::Panel& getPanel() { return panel; }

private:
    void timerCallback() override { panel.refresh(); }

    gateui::Panel panel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EnvelopeGateEditor)
};
