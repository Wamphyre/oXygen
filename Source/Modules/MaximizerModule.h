#pragma once

#include <JuceHeader.h>
#include "../DSP/SmoothedBypass.h"
#include "../MasteringModule.h"
#include <cstdint>
#include <vector>

namespace oxygen
{
    class MaximizerModule : public MasteringModule
    {
    public:
        static constexpr double lookaheadTimeMs = 5.0;
        static constexpr size_t oversamplingFactorExponent = 2;

        enum class Mode
        {
            Transparent = 0,
            Loud,
            Safe
        };

        MaximizerModule();
        ~MaximizerModule() override;

        void prepareToPlay(double sampleRate, int samplesPerBlock) override;
        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
        void processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages) override;

        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override;

        static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
        juce::AudioProcessorValueTreeState apvts;
        juce::RangedAudioParameter* getBypassParameter() const override { return apvts.getParameter("Bypass"); }

    private:
        static constexpr double parameterSmoothingMs = 20.0;
        static constexpr size_t maxSupportedChannels = 2;

        template <typename SampleType>
        struct DspState
        {
            juce::dsp::Oversampling<SampleType> oversampling
            {
                maxSupportedChannels,
                oversamplingFactorExponent,
                juce::dsp::Oversampling<SampleType>::filterHalfBandFIREquiripple,
                true,
                true
            };
            juce::LinearSmoothedValue<SampleType> inputDrive;
            juce::LinearSmoothedValue<SampleType> ceilingGain;
            juce::LinearSmoothedValue<SampleType> releaseMs;
            juce::LinearSmoothedValue<SampleType> modeMorph;
            dsp::SmoothedBypass<SampleType> bypass;
            juce::AudioBuffer<SampleType> lookaheadDelay;
            juce::AudioBuffer<SampleType> latencyDelay;
            juce::AudioBuffer<SampleType> alignedDry;
            std::vector<SampleType> minimumValues;
            std::vector<std::int64_t> minimumIndices;
            std::vector<SampleType> previousDrivenSamples;
            double sampleRate = 44100.0;
            double oversampledRate = 176400.0;
            SampleType currentGain = 1;
            SampleType shortPower = 0;
            SampleType longPower = 0;
            int oversampledLookaheadSamples = 1;
            int totalLatencySamples = 0;
            int lookaheadWritePosition = 0;
            int latencyWritePosition = 0;
            int minimumHead = 0;
            int minimumTail = 0;
            int minimumCapacity = 0;
            int maximumBlockSize = 0;
            std::int64_t sampleCounter = 0;
        };

        DspState<float> floatState;
        DspState<double> doubleState;

        template <typename SampleType>
        void prepareState(DspState<SampleType>& state, double sampleRate, int samplesPerBlock);

        template <typename SampleType>
        void resetState(DspState<SampleType>& state);

        template <typename SampleType>
        void updateTargets(DspState<SampleType>& state, bool snap);

        template <typename SampleType>
        void processBlockInternal(juce::AudioBuffer<SampleType>& buffer, DspState<SampleType>& state);

        template <typename SampleType>
        void renderLatencyMatchedDry(const juce::AudioBuffer<SampleType>& input,
                                     DspState<SampleType>& state);

        template <typename SampleType>
        void pushMinimum(DspState<SampleType>& state, SampleType value);

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MaximizerModule)
    };
}
