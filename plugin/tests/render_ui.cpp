// Renders the editor to a PNG so the interface can be inspected without a DAW.
//   EnvelopeGateRender out.png [width] [preset=Name] [id=value ...]
// The graphs show the first part of ref_input.wav.
#include "../source/PluginEditor.h"
#include "../source/Presets.h"

#include <cstdio>

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    const auto out = juce::File::getCurrentWorkingDirectory().getChildFile (argc > 1 ? argv[1] : "ui.png");
    const int width = argc > 2 ? juce::String (argv[2]).getIntValue() : gateui::Panel::designWidth;

    EnvelopeGateProcessor processor;
    auto& state = processor.getValueTreeState();

    for (int i = 3; i < argc; ++i)
    {
        const juce::String pair (argv[i]);
        const auto id = pair.upToFirstOccurrenceOf ("=", false, false);
        const auto value = pair.fromFirstOccurrenceOf ("=", false, false);

        if (id == "preset")
        {
            for (const auto& preset : presets::all())
                if (preset.name == value)
                    presets::load (state, preset);
        }
        else if (auto* parameter = state.getParameter (id))
            parameter->setValueNotifyingHost (parameter->convertTo0to1 (value.getFloatValue()));
        else
            std::fprintf (stderr, "unknown parameter: %s\n", id.toRawUTF8());
    }

    processor.setRateAndBufferSizeDetails (44100.0, 512);
    processor.prepareToPlay (44100.0, 512);

    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    auto& panel = dynamic_cast<EnvelopeGateEditor&> (*editor).getPanel();

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (
        formats.createReaderFor (juce::File (GATE_TEST_DATA).getChildFile ("ref_input.wav")));

    if (reader == nullptr)
        return 1;

    juce::AudioBuffer<float> block (processor.getTotalNumInputChannels(), 512);
    juce::MidiBuffer midi;

    for (int position = 0; position < 26000; position += 512)
    {
        block.clear();
        reader->read (&block, 0, 512, position, true, true);
        block.copyFrom (1, 0, block, 0, 0, 512);
        processor.processBlock (block, midi);
        panel.refresh();
    }

    editor->setSize (width, juce::roundToInt (width * (double) gateui::Panel::designHeight / gateui::Panel::designWidth));
    const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), false, 1.0f);

    out.deleteFile();
    juce::FileOutputStream stream (out);

    if (! stream.openedOk() || ! juce::PNGImageFormat().writeImageToStream (image, stream))
        return 1;

    std::printf ("wrote %s (%d x %d)\n", out.getFullPathName().toRawUTF8(), image.getWidth(), image.getHeight());
    return 0;
}
