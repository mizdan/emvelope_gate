#pragma once

#include <JuceHeader.h>

#include <map>

/**
    Factory presets. Each lists only what differs from the defaults; loading
    one returns the other gate controls to their defaults.

    Envelope Source, Pick Threshold, Output and Bypass depend on the rig rather
    than on the sound, so presets leave them alone.
*/
namespace presets
{

struct Preset
{
    juce::String name;
    std::map<juce::String, float> values;
};

inline const std::vector<Preset>& all()
{
    static const std::vector<Preset> list
    {
        { "Default", {} },
        { "Growl", { { "minFreq", 29.71f }, { "maxFreq", 45.9f }, { "sensitivity", 6.08f },
                     { "attack", 6.9f }, { "release", 30.0f }, { "blend", 0.83f }, { "curve", 0.38f },
                     { "duty", 0.65f }, { "depth", 0.89f }, { "smoothing", 0.11f } } },
        { "Grid Stutter", { { "sync", 1.0f }, { "minFreq", 4.0f }, { "maxFreq", 18.0f },
                            { "release", 600.0f }, { "smoothing", 0.06f } } },
        { "Slow Tremolo", { { "minFreq", 3.0f }, { "maxFreq", 8.0f }, { "release", 800.0f },
                            { "depth", 0.65f }, { "smoothing", 1.0f }, { "retrigger", 0.0f } } },
        { "Ring Decay", { { "minFreq", 60.0f }, { "maxFreq", 900.0f }, { "blend", 0.7f },
                          { "smoothing", 0.5f } } },
        { "Falling Motor", { { "inverted", 0.0f }, { "minFreq", 2.0f }, { "maxFreq", 120.0f },
                             { "release", 500.0f }, { "duty", 0.4f } } },
    };

    return list;
}

inline const juce::StringArray& controlledParameters()
{
    static const juce::StringArray ids { "minFreq", "maxFreq", "sync", "inverted", "blend", "curve",
                                         "sensitivity", "attack", "release", "retrigger",
                                         "duty", "depth", "smoothing" };
    return ids;
}

inline float normalisedValue (const Preset& preset, const juce::RangedAudioParameter& parameter,
                              const juce::String& id)
{
    const auto found = preset.values.find (id);
    return found != preset.values.end() ? parameter.convertTo0to1 (found->second) : parameter.getDefaultValue();
}

inline void load (juce::AudioProcessorValueTreeState& state, const Preset& preset)
{
    for (const auto& id : controlledParameters())
    {
        auto* parameter = state.getParameter (id);
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost (normalisedValue (preset, *parameter, id));
        parameter->endChangeGesture();
    }

    // Saved with the project, so an edited preset still shows where it came from.
    state.state.setProperty ("preset", preset.name, nullptr);
}

inline int findLastLoaded (const juce::AudioProcessorValueTreeState& state)
{
    const auto name = state.state.getProperty ("preset").toString();

    for (size_t i = 0; i < all().size(); ++i)
        if (all()[i].name == name)
            return (int) i;

    return 0;
}

/** Index of the preset the controls match, or -1 once something was changed. */
inline int findActive (juce::AudioProcessorValueTreeState& state)
{
    for (size_t i = 0; i < all().size(); ++i)
    {
        bool matches = true;

        for (const auto& id : controlledParameters())
        {
            const auto* parameter = state.getParameter (id);
            matches = matches && std::abs (parameter->getValue() - normalisedValue (all()[i], *parameter, id)) < 1.0e-4f;
        }

        if (matches)
            return (int) i;
    }

    return -1;
}

} // namespace presets
