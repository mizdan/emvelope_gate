#pragma once

#include <JuceHeader.h>

#include "AttackDetector.h"
#include "GateEngine.h"

/** What happened during a few samples of audio, for the editor's graphs. */
struct ScopeFrame
{
    float inputLow = 0.0f, inputHigh = 0.0f;
    float outputLow = 0.0f, outputHigh = 0.0f;
    float gain = 0.0f;
    float envelope = 0.0f;
    float frequency = 1.0f;
};

/** Lock-free queue from the audio thread to the editor. When nobody reads it,
    it fills up and new frames are dropped. */
class ScopeQueue
{
public:
    void push (const ScopeFrame& frame) noexcept
    {
        const auto scope = fifo.write (1);

        if (scope.blockSize1 > 0)
            frames[(size_t) scope.startIndex1] = frame;
        else if (scope.blockSize2 > 0)
            frames[(size_t) scope.startIndex2] = frame;
    }

    bool pop (ScopeFrame& frame) noexcept
    {
        const auto scope = fifo.read (1);

        if (scope.blockSize1 + scope.blockSize2 == 0)
            return false;

        frame = frames[(size_t) (scope.blockSize1 > 0 ? scope.startIndex1 : scope.startIndex2)];
        return true;
    }

private:
    static constexpr int capacity = 8192;
    juce::AbstractFifo fifo { capacity };
    std::array<ScopeFrame, capacity> frames {};
};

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

    gate::GateEngine::Parameters readGateParameters() const;

    // The host may leave the sidechain bus disabled; the input is used then.
    bool isUsingSidechain() const   { return *sourceParam > 0.5f && getChannelCountOfBus (true, 1) > 0; }
    bool isSidechainMissing() const { return *sourceParam > 0.5f && getChannelCountOfBus (true, 1) == 0; }

    static constexpr double scopeFrameRate = 5512.5;    // 8 samples at 44.1 kHz

    // Written by the audio thread, for the editor and the tests.
    ScopeQueue scopeQueue;
    std::atomic<float> meterTempo { 120.0f };
    std::atomic<float> meterEnvelope { 0.0f };
    std::atomic<float> meterFrequency { 0.0f };
    std::atomic<int>   attackCount { 0 };

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    eg::AttackDetector::Parameters readDetectorParameters() const;
    void updateTransport();

    juce::AudioProcessorValueTreeState parameters;

    gate::GateEngine engine;
    eg::AttackDetector detector;
    juce::SmoothedValue<float> outputGain;

    ScopeFrame scopeFrame;
    int scopeFrameLength = 8, scopeCount = 0;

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
