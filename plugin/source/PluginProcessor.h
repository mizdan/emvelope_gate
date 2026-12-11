#pragma once

#include <JuceHeader.h>

#include "AttackDetector.h"
#include "GateEngine.h"

/**
    Envelope-controlled gate. The envelope and the pick detector listen to
    either the main input or the sidechain; the gate always acts on the main
    input. Both channels get the same gain, so the stereo image stays put.
*/
class EnvelopeGateProcessor : public juce::AudioProcessor
{
public:
    EnvelopeGateProcessor();
    ~EnvelopeGateProcessor() override = default;

    void prepareToPlay (double sampleRate, int maximumExpectedSamplesPerBlock) override;
    void releaseResources() override {}
    void reset() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }

    bool acceptsMidi() const override  { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorParameter* getBypassParameter() const override { return bypassParam; }
    juce::AudioProcessorValueTreeState& getValueTreeState() { return parameters; }

    // Written by the audio thread, for the editor and the tests.
    std::atomic<float> meterEnvelope { 0.0f };
    std::atomic<float> meterFrequency { 0.0f };
    std::atomic<int>   attackCount { 0 };

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    gate::GateEngine::Parameters readGateParameters() const;
    eg::AttackDetector::Parameters readDetectorParameters() const;
    void updateTransport();

    juce::AudioProcessorValueTreeState parameters;

    gate::GateEngine engine;
    eg::AttackDetector detector;
    juce::SmoothedValue<float> outputGain;

    std::atomic<float>* minParam         = nullptr;
    std::atomic<float>* maxParam         = nullptr;
    std::atomic<float>* sensitivityParam = nullptr;
    std::atomic<float>* attackParam      = nullptr;
    std::atomic<float>* releaseParam     = nullptr;
    std::atomic<float>* blendParam       = nullptr;
    std::atomic<float>* curveParam       = nullptr;
    std::atomic<float>* dutyParam        = nullptr;
    std::atomic<float>* depthParam       = nullptr;
    std::atomic<float>* smoothingParam   = nullptr;
    std::atomic<float>* invertedParam    = nullptr;
    std::atomic<float>* retriggerParam   = nullptr;
    std::atomic<float>* thresholdParam   = nullptr;
    std::atomic<float>* sourceParam      = nullptr;
    std::atomic<float>* syncParam        = nullptr;
    std::atomic<float>* outputParam      = nullptr;
    juce::AudioProcessorParameter* bypassParam = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EnvelopeGateProcessor)
};
