// Headless functional test: checks the gate engine against the Python
// prototype and runs audio through the real plugin processor.
//
//   EnvelopeGateTest [guitar.wav]     the recording is optional

#include "../source/PluginEditor.h"
#include "../source/PluginProcessor.h"
#include "../source/Presets.h"

#include <cstdio>
#include <functional>
#include <vector>

namespace
{

int failures = 0;

void check (bool condition, const juce::String& what)
{
    std::printf ("  [%s] %s\n", condition ? " OK " : "FAIL", what.toRawUTF8());

    if (! condition)
        ++failures;
}

juce::AudioBuffer<float> loadWav (const juce::File& file, double& sampleRate)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));

    if (reader == nullptr)
        return {};

    sampleRate = reader->sampleRate;
    juce::AudioBuffer<float> buffer ((int) reader->numChannels, (int) reader->lengthInSamples);
    reader->read (&buffer, 0, buffer.getNumSamples(), 0, true, true);
    return buffer;
}

juce::AudioBuffer<float> loadReference (const char* name)
{
    double rate = 0.0;
    auto buffer = loadWav (juce::File (GATE_TEST_DATA).getChildFile (name), rate);

    if (buffer.getNumSamples() == 0)
    {
        std::fprintf (stderr, "missing %s: run make_reference.py\n", name);
        std::exit (1);
    }

    return buffer;
}

struct PlayHead : juce::AudioPlayHead
{
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setBpm (bpm);
        info.setIsPlaying (playing);
        info.setPpqPosition (ppq);
        return info;
    }

    double bpm = 120.0, ppq = 0.0;
    bool playing = true;
};

void setParam (EnvelopeGateProcessor& processor, const char* id, float value)
{
    auto* p = processor.getValueTreeState().getParameter (id);
    jassert (p != nullptr);
    p->setValueNotifyingHost (p->convertTo0to1 (value));
}

using Setup = std::function<void (EnvelopeGateProcessor&)>;

/** Runs input (main channels, then sidechain channels) through a fresh plugin. */
juce::AudioBuffer<float> run (const juce::AudioBuffer<float>& input, double rate, int blockSize,
                              const Setup& setup, PlayHead* head = nullptr,
                              int* attacks = nullptr, std::vector<float>* frequencies = nullptr)
{
    EnvelopeGateProcessor processor;
    setup (processor);
    processor.setPlayHead (head);
    processor.setRateAndBufferSizeDetails (rate, blockSize);
    processor.prepareToPlay (rate, blockSize);

    const int channels = processor.getTotalNumInputChannels();
    juce::AudioBuffer<float> output (channels, input.getNumSamples());

    for (int ch = 0; ch < channels; ++ch)
        output.copyFrom (ch, 0, input, juce::jmin (ch, input.getNumChannels() - 1), 0, input.getNumSamples());

    juce::MidiBuffer midi;
    const double startPpq = head != nullptr ? head->ppq : 0.0;

    for (int start = 0; start < output.getNumSamples(); start += blockSize)
    {
        if (head != nullptr)
            head->ppq = startPpq + start / rate * head->bpm / 60.0;

        juce::AudioBuffer<float> block (output.getArrayOfWritePointers(), channels, start,
                                        juce::jmin (blockSize, output.getNumSamples() - start));
        processor.processBlock (block, midi);

        if (frequencies != nullptr)
            frequencies->push_back (processor.meterFrequency);
    }

    if (attacks != nullptr)
        *attacks = processor.attackCount;

    if (head != nullptr)
        head->ppq = startPpq;

    return output;
}

float maxDifference (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int channels)
{
    float worst = 0.0f;

    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            worst = juce::jmax (worst, std::abs (a.getSample (ch, i) - b.getSample (ch, i)));

    return worst;
}

juce::AudioBuffer<float> constant (int channels, int samples, float value)
{
    juce::AudioBuffer<float> b (channels, samples);

    for (int ch = 0; ch < channels; ++ch)
        juce::FloatVectorOperations::fill (b.getWritePointer (ch), value, samples);

    return b;
}

/** Samples where the gain rises through one half. */
std::vector<int> openings (const juce::AudioBuffer<float>& b)
{
    std::vector<int> result;

    for (int i = 1; i < b.getNumSamples(); ++i)
        if (b.getSample (0, i - 1) < 0.5f && b.getSample (0, i) >= 0.5f)
            result.push_back (i);

    return result;
}

//==============================================================================
void testAgainstPrototype()
{
    std::printf ("gate gain against the Python prototype:\n");

    const auto input = loadReference ("ref_input.wav");
    using P = gate::GateEngine::Parameters;

    P growl;
    growl.minHz = 29.71;  growl.maxHz = 45.9;     growl.sensitivity = 6.08;
    growl.attackMs = 6.9; growl.releaseMs = 30.0; growl.blend = 0.83;
    growl.curve = 0.38;   growl.duty = 0.65;      growl.depth = 0.89;
    growl.smoothing = 0.11;

    P normal;
    normal.inverted = false; normal.blend = 0.3; normal.curve = 2.0;
    normal.duty = 0.3;       normal.depth = 0.7; normal.smoothing = 0.5;

    struct Case { const char* file; P parameters; int onset; };

    for (const auto& c : { Case { "ref_gate_default.wav", {}, -1 },
                           Case { "ref_gate_growl.wav", growl, -1 },
                           Case { "ref_gate_normal.wav", normal, -1 },
                           Case { "ref_gate_retrigger.wav", {}, 3001 } })
    {
        const auto reference = loadReference (c.file);
        constexpr int delay = gate::GateEngine::controlInterval;

        gate::GateEngine engine;
        engine.setParameters (c.parameters);
        engine.prepare (44100.0);

        double worst = 0.0;

        for (int i = 0; i < input.getNumSamples(); ++i)
        {
            const int onset = c.onset + delay;
            const double gain = engine.nextGain (std::abs (input.getSample (0, i)), c.onset >= 0 && i == onset);

            // The plugin fades its phase jump over 0.5 ms; the prototype does not.
            const bool fading = c.onset >= 0 && i >= onset && i < onset + 23;

            if (i >= delay && ! fading)
                worst = std::max (worst, std::abs (gain - (double) reference.getSample (0, i - delay)));
        }

        check (worst < 1.0e-4, juce::String (c.file) + "  max error " + juce::String (worst, 8));
    }
}

void testPassthrough()
{
    std::printf ("\npassthrough and block size:\n");

    const auto input = loadReference ("ref_input.wav");
    auto differenceFromInput = [&] (const Setup& setup)
    {
        const auto out = run (input, 44100.0, 512, setup);
        float worst = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < input.getNumSamples(); ++i)
                worst = juce::jmax (worst, std::abs (out.getSample (ch, i) - input.getSample (0, i)));
        return worst;
    };

    check (differenceFromInput ([] (auto& p) { setParam (p, "bypass", 1.0f); setParam (p, "output", 6.0f); }) == 0.0f,
           "bypass is bit exact");
    check (differenceFromInput ([] (auto& p) { setParam (p, "depth", 0.0f); }) == 0.0f, "zero depth is bit exact");

    for (float sync : { 0.0f, 1.0f })
    {
        PlayHead head;
        const Setup setup = [sync] (auto& p) { setParam (p, "sync", sync); };
        const auto reference = run (input, 44100.0, 512, setup, &head);
        float difference = 0.0f;

        for (int size : { 1, 37, 64, 1000, 4096 })
            difference = juce::jmax (difference, maxDifference (reference, run (input, 44100.0, size, setup, &head), 2));

        check (difference < 1.0e-4f, juce::String ("block sizes 1 to 4096 agree, sync ")
                                         + (sync > 0.5f ? "on" : "off") + "  max difference " + juce::String (difference, 8));
    }
}

void testSidechain()
{
    std::printf ("\nsidechain:\n");

    // Loud main input, silent sidechain: the source decides the gate speed.
    auto input = constant (4, 44100, 0.8f);
    input.clear (2, 0, 44100);
    input.clear (3, 0, 44100);

    auto finalFrequency = [&] (float source)
    {
        std::vector<float> f;
        run (input, 44100.0, 512, [source] (auto& p) { setParam (p, "source", source); }, nullptr, nullptr, &f);
        return f.back();
    };

    check (std::abs (finalFrequency (0.0f) - 1.5f) < 0.01f, "source Input follows the loud main input");
    check (std::abs (finalFrequency (1.0f) - 450.0f) < 0.1f, "source Sidechain follows the silent sidechain");

    const Setup noSidechain = [] (auto& p)
    {
        setParam (p, "source", 1.0f);
        auto layout = p.getBusesLayout();
        layout.inputBuses.getReference (1) = juce::AudioChannelSet::disabled();
        check (p.setBusesLayout (layout), "accepts a disabled sidechain bus");
    };

    std::vector<float> f;
    run (input, 44100.0, 512, noSidechain, nullptr, nullptr, &f);
    check (std::abs (f.back() - 1.5f) < 0.01f, "falls back to the input without a sidechain bus");

    const Setup mono = [] (auto& p)
    {
        auto layout = p.getBusesLayout();
        layout.inputBuses.getReference (0) = juce::AudioChannelSet::mono();
        layout.inputBuses.getReference (1) = juce::AudioChannelSet::mono();
        layout.outputBuses.getReference (0) = juce::AudioChannelSet::mono();
        check (p.setBusesLayout (layout), "accepts mono with a mono sidechain");
    };

    check (run (input, 44100.0, 512, mono).getNumChannels() == 2, "runs mono");
}

void testSync()
{
    std::printf ("\ntempo sync:\n");

    // A steady 5.5 Hz target at 120 BPM lands on 1/8 (4 Hz), 11025 samples apart.
    const Setup steady = [] (auto& p)
    {
        setParam (p, "minFreq", 5.5f);
        setParam (p, "maxFreq", 5.5f);
        setParam (p, "sync", 1.0f);
        setParam (p, "retrigger", 0.0f);
    };

    PlayHead head;
    head.ppq = 16.0;
    auto input = constant (4, 44100 * 4, 1.0f);
    auto opens = openings (run (input, 44100.0, 480, steady, &head));
    int worst = 0;

    for (int o : opens)
    {
        const int offset = o % 11025;
        worst = juce::jmax (worst, juce::jmin (offset, 11025 - offset));
    }

    check (opens.size() >= 14 && worst <= 1, "gate opens on host eighths, " + juce::String ((int) opens.size())
                                                + " openings, worst offset " + juce::String (worst) + " samples");

    head.playing = false;
    head.ppq = 0.3;
    opens = openings (run (input, 44100.0, 480, steady, &head));
    bool even = opens.size() >= 14;
    for (size_t i = 1; i < opens.size(); ++i)
        even = even && std::abs (opens[i] - opens[i - 1] - 11025) <= 1;
    check (even, "keeps time at the host tempo while stopped");

    // Pick off the grid: with retrigger on, later cycles count from the pick.
    gate::GateEngine::Parameters p;
    p.minHz = p.maxHz = 5.5;
    p.sync = true;
    gate::GateEngine engine;
    engine.setParameters (p);
    engine.prepare (44100.0);
    engine.setTempo (120.0);
    constexpr int pick = 17000;
    std::vector<int> after;
    double previous = 0.0;
    bool held = true;

    for (int i = 0; i < pick + 50000; ++i)
    {
        const double g = engine.nextGain (1.0, i == pick);
        if (i > pick + 22 && i < pick + 1600)
            held = held && g > 0.99;
        if (i > pick + 22 && previous < 0.5 && g >= 0.5)
            after.push_back (i - pick);
        previous = g;
    }

    bool onPick = after.size() >= 4;
    for (size_t i = 0; i < after.size(); ++i)
        onPick = onPick && std::abs (after[i] - 11025 * (int) (i + 1)) <= 1;
    check (held, "gate is open right after a pick");
    check (onPick, "cycles repeat from the pick");

    // A decaying note: below the ceiling only divisions, above it a free glide.
    const int n = 44100 * 4;
    juce::AudioBuffer<float> decay (4, n);
    for (int ch = 0; ch < 4; ++ch)
        for (int i = 0; i < n; ++i)
            decay.setSample (ch, i, std::exp (-1.5f * (float) i / 44100.0f));

    std::vector<float> f;
    PlayHead running;
    run (decay, 44100.0, 64, [] (auto& q) { setParam (q, "sync", 1.0f); }, &running, nullptr, &f);

    bool stepped = true, rising = true;
    std::vector<float> steps;
    const size_t settled = 44100 / 10 / 64;

    for (size_t i = settled; i < f.size(); ++i)
    {
        if (f[i] < 19.0f)
        {
            const float octave = std::log2 (f[i] / 2.0f);
            stepped = stepped && std::abs (octave - std::round (octave)) < 1.0e-4f;
            if (steps.empty() || steps.back() != f[i])
                steps.push_back (f[i]);
        }
        rising = rising && f[i] >= f[i - 1] - 1.0e-3f;
    }

    juce::String list;
    for (float s : steps)
        list << s << " ";
    check (stepped && steps.size() >= 3, "below 20 Hz it steps through divisions: " + list + "Hz");
    check (rising && f.back() > 100.0f, "then glides freely up to " + juce::String (f.back(), 1) + " Hz");
}

void testRobustness()
{
    std::printf ("\nrobustness:\n");

    auto input = loadReference ("ref_input.wav");

    for (double rate : { 22050.0, 48000.0, 96000.0, 192000.0 })
    {
        const auto out = run (input, rate, 256, [] (auto&) {});
        bool finite = true;
        for (int i = 0; i < out.getNumSamples(); ++i)
            finite = finite && std::isfinite (out.getSample (0, i)) && std::abs (out.getSample (0, i)) <= 1.0f;
        check (finite, juce::String (rate, 0) + " Hz stays finite and bounded");
    }

    input.setSample (0, 5000, std::numeric_limits<float>::quiet_NaN());
    const auto out = run (input, 44100.0, 512, [] (auto&) {});
    bool recovered = true;
    for (int i = 5001; i < out.getNumSamples(); ++i)
        recovered = recovered && std::isfinite (out.getSample (0, i));
    check (recovered, "recovers from a NaN sample");

    EnvelopeGateProcessor a, b;
    setParam (a, "minFreq", 29.71f);
    setParam (a, "source", 1.0f);
    juce::MemoryBlock state;
    a.getStateInformation (state);
    b.setStateInformation (state.getData(), (int) state.getSize());
    auto& tree = b.getValueTreeState();
    check (std::abs (*tree.getRawParameterValue ("minFreq") - 29.71f) < 0.01f
               && *tree.getRawParameterValue ("source") > 0.5f, "state survives save and load");
    check (a.getLatencySamples() == 0, "reports zero latency");
}

void testPresets()
{
    std::printf ("\npresets:\n");

    EnvelopeGateProcessor processor;
    auto& state = processor.getValueTreeState();
    check (presets::findActive (state) == 0, "a new instance shows Default");

    setParam (processor, "source", 1.0f);
    bool allMatch = true;

    for (size_t i = 0; i < presets::all().size(); ++i)
    {
        presets::load (state, presets::all()[i]);
        allMatch = allMatch && presets::findActive (state) == (int) i;

        for (const auto& [id, value] : presets::all()[i].values)
            allMatch = allMatch && presets::controlledParameters().contains (id)
                                && std::abs (*state.getRawParameterValue (id) - value) < 1.0e-3f * juce::jmax (1.0f, value);
    }

    check (allMatch, juce::String ((int) presets::all().size()) + " presets load their exact values");
    check (*state.getRawParameterValue ("source") > 0.5f, "presets leave the envelope source alone");

    presets::load (state, presets::all()[1]);
    setParam (processor, "duty", 0.3f);
    juce::MemoryBlock saved;
    processor.getStateInformation (saved);
    EnvelopeGateProcessor restored;
    restored.setStateInformation (saved.getData(), (int) saved.getSize());
    check (presets::findActive (restored.getValueTreeState()) == -1
               && presets::findLastLoaded (restored.getValueTreeState()) == 1, "an edited preset keeps its name in the project");
}

juce::MouseEvent mouse (juce::Component& target, juce::Point<float> position, juce::Point<float> down,
                        juce::ModifierKeys mods = juce::ModifierKeys::leftButtonModifier)
{
    const auto now = juce::Time::getCurrentTime();
    return { juce::Desktop::getInstance().getMainMouseSource(), position, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
             &target, &target, now, down, now, 1, position != down };
}

void testEditor()
{
    std::printf ("\neditor:\n");

    EnvelopeGateProcessor processor;
    auto& state = processor.getValueTreeState();
    processor.setRateAndBufferSizeDetails (44100.0, 512);
    processor.prepareToPlay (44100.0, 512);

    juce::AudioBuffer<float> block (4, 512);
    juce::MidiBuffer midi;
    block.clear();

    for (int i = 0; i < 400; ++i)       // long enough to overflow the queue with no editor
        processor.processBlock (block, midi);

    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
        auto& panel = dynamic_cast<EnvelopeGateEditor&> (*editor).getPanel();
        ScopeFrame frame;
        check (! processor.scopeQueue.pop (frame), "opening the editor discards stale graph data");
        processor.processBlock (block, midi);
        check (processor.scopeQueue.pop (frame), "graph data flows again");

        auto& plot = panel.getMappingPlot();
        plot.mouseDown (mouse (plot, { 100, 100 }, { 100, 100 }));
        plot.mouseDrag (mouse (plot, { 100, 150 }, { 100, 100 }));
        plot.mouseUp (mouse (plot, { 100, 150 }, { 100, 100 }));
        check (std::abs (*state.getRawParameterValue ("curve") - std::exp (0.5f)) < 0.01f, "dragging the plot bends the curve");
        plot.mouseDown (mouse (plot, { 100, 100 }, { 100, 100 }, juce::ModifierKeys::rightButtonModifier));
        check (std::abs (*state.getRawParameterValue ("curve") - 1.0f) < 0.001f, "right-click resets it");

        auto& selector = panel.getPresetSelector();
        selector.mouseDown (mouse (selector, { 290, 10 }, { 290, 10 }));
        check (presets::findActive (state) == 1, "next arrow loads the second preset");
        selector.mouseDown (mouse (selector, { 5, 10 }, { 5, 10 }));
        selector.mouseDown (mouse (selector, { 5, 10 }, { 5, 10 }));
        check (presets::findActive (state) == (int) presets::all().size() - 1, "previous arrow wraps around");

        editor->setSize (590, 290);
        panel.refresh();
        check (editor->createComponentSnapshot (editor->getLocalBounds()).isValid(), "draws at half size");
    }

    auto* minimum = state.getParameter ("minFreq");
    check (std::abs (minimum->convertFrom0to1 (minimum->getValueForText ("29.71 Hz")) - 29.71f) < 0.001f
               && std::abs (state.getParameter ("duty")->getValueForText ("65%")
                            - state.getParameter ("duty")->convertTo0to1 (0.65f)) < 0.001f, "typed values are read back");
}

void testRecording (const juce::File& file)
{
    std::printf ("\nrecording %s:\n", file.getFileName().toRawUTF8());

    double rate = 0.0;
    const auto input = loadWav (file, rate);

    if (input.getNumSamples() == 0)
    {
        check (false, "could not read the file");
        return;
    }

    // Reference picks: the same detector on its own, with the plugin's settings.
    eg::AttackDetector detector;
    eg::AttackDetector::Parameters dp;
    dp.refractoryMs = 50.0f;
    detector.setParameters (dp);
    detector.prepare (rate);
    std::vector<int> picks;

    for (int i = 0; i < input.getNumSamples(); ++i)
    {
        double mono = 0.0;
        for (int ch = 0; ch < input.getNumChannels(); ++ch)
            mono += input.getSample (ch, i);
        if (detector.processSample (mono / input.getNumChannels()))
            picks.push_back (i);
    }

    // Loud guitar on the sidechain, ones on the main input: output is the gain.
    auto fraction = [&] (float retrigger, int& attacks, double& seconds)
    {
        juce::AudioBuffer<float> routed (4, input.getNumSamples());
        for (int ch = 0; ch < 2; ++ch)
        {
            juce::FloatVectorOperations::fill (routed.getWritePointer (ch), 1.0f, input.getNumSamples());
            routed.copyFrom (ch + 2, 0, input, juce::jmin (ch, input.getNumChannels() - 1), 0, input.getNumSamples());
        }

        const auto started = juce::Time::getMillisecondCounterHiRes();
        const auto out = run (routed, rate, 256, [retrigger] (auto& p)
        {
            setParam (p, "source", 1.0f);
            setParam (p, "retrigger", retrigger);
        }, nullptr, &attacks);
        seconds = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;

        int heard = 0;
        const int from = (int) (0.001 * rate), to = (int) (0.03 * rate);

        for (int p : picks)
        {
            float lowest = 1.0f;
            for (int i = p + from; i < juce::jmin (p + to, out.getNumSamples()); ++i)
                lowest = juce::jmin (lowest, out.getSample (0, i));
            heard += lowest > 0.99f ? 1 : 0;
        }

        return heard;
    };

    int attacks = 0, ignored = 0;
    double seconds = 0.0, unused = 0.0;
    const int on = fraction (1.0f, attacks, seconds);
    const int off = fraction (0.0f, ignored, unused);
    const int total = (int) picks.size();

    check (total > 0 && attacks == total, juce::String (attacks) + " picks detected");
    check (on == total, "retrigger on: gate open for the first 30 ms of " + juce::String (on) + "/" + juce::String (total)
                            + " picks (off: " + juce::String (off) + ")");
    std::printf ("         %.0fx realtime\n", input.getNumSamples() / rate / seconds);
}

} // namespace

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    testAgainstPrototype();
    testPassthrough();
    testSidechain();
    testSync();
    testRobustness();
    testPresets();
    testEditor();

    if (argc > 1)
        testRecording (juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]));

    std::printf ("\n%s\n", failures == 0 ? "all checks passed" : "SOME CHECKS FAILED");
    return failures == 0 ? 0 : 1;
}
