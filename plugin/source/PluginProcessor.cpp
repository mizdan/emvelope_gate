#include "PluginProcessor.h"
#include "PluginEditor.h"

//==============================================================================
juce::AudioProcessorValueTreeState::ParameterLayout
EnvelopeGateProcessor::createParameterLayout()
{
    using Range = juce::NormalisableRange<float>;

    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    auto logRange = [] (float low, float high)
    {
        return Range { low, high,
                       [] (float lo, float hi, float t) { return lo * std::pow (hi / lo, t); },
                       [] (float lo, float hi, float v) { return std::log (v / lo) / std::log (hi / lo); } };
    };

    auto addFloat = [&layout] (const char* id, const char* name, Range range,
                               float initial, const char* unit, int decimals)
    {
        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { id, 1 }, name, range, initial,
            juce::AudioParameterFloatAttributes()
                .withLabel (unit)
                .withStringFromValueFunction ([decimals] (float v, int) { return juce::String (v, decimals); })));
    };

    auto addPercent = [&layout] (const char* id, const char* name, float low, float high, float initial)
    {
        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { id, 1 }, name, Range { low, high }, initial,
            juce::AudioParameterFloatAttributes()
                .withLabel ("%")
                .withStringFromValueFunction ([] (float v, int) { return juce::String (v * 100.0f, 0); })
                .withValueFromStringFunction ([] (const juce::String& s) { return s.getFloatValue() / 100.0f; })));
    };

    auto addBool = [&layout] (const char* id, const char* name, bool initial)
    {
        layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id, 1 }, name, initial));
    };

    // Ranges and defaults are those of the Python prototype.
    addFloat ("minFreq",     "Min Gate Freq",     logRange (0.1f, 1000.0f), 1.5f,   "Hz", 2);
    addFloat ("maxFreq",     "Max Gate Freq",     logRange (0.1f, 1000.0f), 450.0f, "Hz", 2);
    addBool  ("sync",        "Tempo Sync",        false);
    addBool  ("inverted",    "Inverted",          true);
    addFloat ("blend",       "Lin/Exp Blend",     Range { 0.0f, 1.0f },     1.0f,   "",   2);
    addFloat ("curve",       "Mapping Curvature", logRange (0.1f, 5.0f),    1.0f,   "",   2);

    layout.add (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "source", 1 }, "Envelope Source",
        juce::StringArray { "Input", "Sidechain" }, 0));

    addFloat ("sensitivity", "Env Sensitivity",   logRange (0.1f, 10.0f),   2.2f,   "x",  2);
    addFloat ("attack",      "Env Attack",        logRange (0.1f, 200.0f),  4.0f,   "ms", 1);
    addFloat ("release",     "Env Release",       logRange (5.0f, 3000.0f), 350.0f, "ms", 0);

    addBool  ("retrigger",   "Pick Retrigger",    true);
    addFloat ("threshold",   "Pick Threshold",    Range { 1.05f, 8.0f },    2.2f,   "",   2);

    addPercent ("duty",      "Duty Cycle",        0.05f, 0.95f, 0.5f);
    addPercent ("depth",     "Gate Depth",        0.0f,  1.0f,  1.0f);
    addFloat ("smoothing",   "Edge Smoothing",    Range { 0.0f, 1.0f },     0.12f,  "",   2);
    addFloat ("output",      "Output",            Range { -24.0f, 24.0f },  0.0f,   "dB", 1);
    addBool  ("bypass",      "Bypass",            false);

    return layout;
}

//==============================================================================
EnvelopeGateProcessor::EnvelopeGateProcessor()
    : juce::AudioProcessor (BusesProperties()
                                .withInput  ("Input",     juce::AudioChannelSet::stereo(), true)
                                .withInput  ("Sidechain", juce::AudioChannelSet::stereo(), true)
                                .withOutput ("Output",    juce::AudioChannelSet::stereo(), true)),
      parameters (*this, nullptr, "PARAMETERS", createParameterLayout())
{
    auto raw = [this] (const char* id) { return parameters.getRawParameterValue (id); };

    minParam         = raw ("minFreq");
    maxParam         = raw ("maxFreq");
    sensitivityParam = raw ("sensitivity");
    attackParam      = raw ("attack");
    releaseParam     = raw ("release");
    blendParam       = raw ("blend");
    curveParam       = raw ("curve");
    dutyParam        = raw ("duty");
    depthParam       = raw ("depth");
    smoothingParam   = raw ("smoothing");
    invertedParam    = raw ("inverted");
    retriggerParam   = raw ("retrigger");
    thresholdParam   = raw ("threshold");
    sourceParam      = raw ("source");
    syncParam        = raw ("sync");
    outputParam      = raw ("output");
    bypassParam      = parameters.getParameter ("bypass");
}

//==============================================================================
gate::GateEngine::Parameters EnvelopeGateProcessor::readGateParameters() const
{
    const bool bypassed = bypassParam->getValue() > 0.5f;

    gate::GateEngine::Parameters p;
    p.minHz       = *minParam;
    p.maxHz       = *maxParam;
    p.sensitivity = *sensitivityParam;
    p.attackMs    = *attackParam;
    p.releaseMs   = *releaseParam;
    p.blend       = *blendParam;
    p.curve       = *curveParam;
    p.duty        = *dutyParam;
    p.depth       = bypassed ? 0.0 : static_cast<double> (*depthParam);
    p.smoothing   = *smoothingParam;
    p.inverted    = *invertedParam > 0.5f;
    p.retrigger   = *retriggerParam > 0.5f;
    p.sync        = *syncParam > 0.5f;
    return p;
}

eg::AttackDetector::Parameters EnvelopeGateProcessor::readDetectorParameters() const
{
    eg::AttackDetector::Parameters p;
    p.ratio = *thresholdParam;
    p.refractoryMs = 50.0f;   // a second trigger inside one pick would only prolong the hold
    return p;
}

void EnvelopeGateProcessor::prepareToPlay (double sampleRate, int)
{
    detector.setParameters (readDetectorParameters());
    detector.prepare (sampleRate);

    engine.setParameters (readGateParameters());
    engine.prepare (sampleRate);

    const bool bypassed = bypassParam->getValue() > 0.5f;
    scopeFrameLength = juce::jmax (1, juce::roundToInt (sampleRate / scopeFrameRate));
    scopeCount = 0;

    outputGain.reset (sampleRate, 0.02);
    outputGain.setCurrentAndTargetValue (bypassed ? 1.0f : juce::Decibels::decibelsToGain (outputParam->load()));
}

void EnvelopeGateProcessor::reset()
{
    detector.reset();
    engine.reset();
}

bool EnvelopeGateProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto mono = juce::AudioChannelSet::mono();
    const auto stereo = juce::AudioChannelSet::stereo();
    const auto out = layouts.getMainOutputChannelSet();

    if ((out != mono && out != stereo) || layouts.getMainInputChannelSet() != out)
        return false;

    const auto sidechain = layouts.getChannelSet (true, 1);
    return sidechain.isDisabled() || sidechain == mono || sidechain == stereo;
}

//==============================================================================
void EnvelopeGateProcessor::updateTransport()
{
    auto* playHead = getPlayHead();

    if (playHead == nullptr)
        return;

    const auto position = playHead->getPosition();

    if (! position.hasValue())
        return;

    if (const auto bpm = position->getBpm())
        engine.setTempo (*bpm);

    if (position->getIsPlaying())
        if (const auto ppq = position->getPpqPosition())
            engine.setBeatPosition (*ppq);
}

void EnvelopeGateProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();

    detector.setParameters (readDetectorParameters());
    engine.setParameters (readGateParameters());
    updateTransport();

    const bool bypassed = bypassParam->getValue() > 0.5f;
    outputGain.setTargetValue (bypassed ? 1.0f : juce::Decibels::decibelsToGain (outputParam->load()));

    auto main = getBusBuffer (buffer, true, 0);
    auto sidechain = getBusBuffer (buffer, true, 1);

    // With no sidechain bus, listen to the input rather than to silence.
    const auto& control = isUsingSidechain() ? sidechain : main;

    const int mainChannels = main.getNumChannels();
    const int controlChannels = control.getNumChannels();
    int attacks = 0;

    for (int i = 0; i < numSamples; ++i)
    {
        // Peak of the channels for the envelope, mono sum for the detector.
        double level = 0.0, mono = 0.0;

        for (int ch = 0; ch < controlChannels; ++ch)
        {
            const double x = control.getSample (ch, i);

            if (std::isfinite (x))      // one bad sample must not poison the state
            {
                level = juce::jmax (level, std::abs (x));
                mono += x;
            }
        }

        const bool attack = detector.processSample (mono / juce::jmax (1, controlChannels));
        attacks += attack ? 1 : 0;

        const float engineGain = static_cast<float> (engine.nextGain (level, attack));
        const float gain = engineGain * outputGain.getNextValue();

        const float input = mainChannels > 0 ? main.getSample (0, i) : 0.0f;

        for (int ch = 0; ch < mainChannels; ++ch)
            main.getWritePointer (ch)[i] *= gain;

        const float output = input * gain;

        if (scopeCount == 0)
        {
            scopeFrame.inputLow = scopeFrame.inputHigh = input;
            scopeFrame.outputLow = scopeFrame.outputHigh = output;
        }

        scopeFrame.inputLow   = juce::jmin (scopeFrame.inputLow, input);
        scopeFrame.inputHigh  = juce::jmax (scopeFrame.inputHigh, input);
        scopeFrame.outputLow  = juce::jmin (scopeFrame.outputLow, output);
        scopeFrame.outputHigh = juce::jmax (scopeFrame.outputHigh, output);

        if (++scopeCount >= scopeFrameLength)
        {
            scopeCount = 0;
            scopeFrame.gain = engineGain;
            scopeFrame.envelope = static_cast<float> (engine.getEnvelope());
            scopeFrame.frequency = static_cast<float> (engine.getFrequency());
            scopeQueue.push (scopeFrame);
        }
    }

    meterEnvelope.store (static_cast<float> (engine.getEnvelope()), std::memory_order_relaxed);
    meterFrequency.store (static_cast<float> (engine.getFrequency()), std::memory_order_relaxed);
    meterTempo.store (static_cast<float> (engine.getTempo()), std::memory_order_relaxed);
    attackCount.fetch_add (attacks, std::memory_order_relaxed);
}

//==============================================================================
juce::AudioProcessorEditor* EnvelopeGateProcessor::createEditor()
{
    return new EnvelopeGateEditor (*this);
}

void EnvelopeGateProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto state = parameters.copyState().createXml())
        copyXmlToBinary (*state, destData);
}

void EnvelopeGateProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (parameters.state.getType()))
            parameters.replaceState (juce::ValueTree::fromXml (*xml));
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new EnvelopeGateProcessor();
}
