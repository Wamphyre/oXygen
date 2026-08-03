#pragma once

#include <JuceHeader.h>
#include "../DSP/FourBandCrossover.h"
#include "../DSP/SmoothedBypass.h"
#include "../MasteringModule.h"
#include <array>

namespace oxygen
{
    class MultibandCompressorModule : public MasteringModule
    {
    public:
        MultibandCompressorModule();
        ~MultibandCompressorModule() override;

        void prepareToPlay(double sampleRate, int samplesPerBlock) override;
        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
        void processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages) override;

        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override;

        static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
        juce::AudioProcessorValueTreeState apvts;
        juce::RangedAudioParameter* getBypassParameter() const override { return apvts.getParameter("Bypass"); }

    private:
        template <typename SampleType>
        struct BandRuntimeState
        {
            SampleType envelope = 0;
            SampleType rmsPower = 0;
            juce::LinearSmoothedValue<SampleType> thresholdDb;
            juce::LinearSmoothedValue<SampleType> ratioSlope;
            juce::LinearSmoothedValue<SampleType> attackCoeff;
            juce::LinearSmoothedValue<SampleType> releaseFastCoeff;
            juce::LinearSmoothedValue<SampleType> releaseSlowCoeff;
            juce::LinearSmoothedValue<SampleType> makeupGain;
        };

        template <typename SampleType>
        struct DspState
        {
            dsp::FourBandCrossover<SampleType> crossover;
            std::array<juce::AudioBuffer<SampleType>, 4> bandBuffers;
            juce::AudioBuffer<SampleType> dryBuffer;
            std::array<BandRuntimeState<SampleType>, 4> bands;
            juce::SmoothedValue<SampleType, juce::ValueSmoothingTypes::Multiplicative> lowMidX;
            juce::SmoothedValue<SampleType, juce::ValueSmoothingTypes::Multiplicative> midHighX;
            juce::SmoothedValue<SampleType, juce::ValueSmoothingTypes::Multiplicative> highX;
            dsp::SmoothedBypass<SampleType> bypass;
            double sampleRate = 44100.0;
            int maxBlockSize = 0;
            int numChannels = 0;
        };

        DspState<float> floatState;
        DspState<double> doubleState;

        template <typename SampleType>
        void prepareState(DspState<SampleType>& state, double sampleRate, int samplesPerBlock);

        template <typename SampleType>
        void updateTargets(DspState<SampleType>& state, bool snap);

        template <typename SampleType>
        void processBlockInternal(juce::AudioBuffer<SampleType>& buffer, DspState<SampleType>& state);

        template <typename SampleType>
        void processBandToDelta(juce::AudioBuffer<SampleType>& bandBuffer,
                                BandRuntimeState<SampleType>& state,
                                double sampleRate,
                                int numSamples);

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MultibandCompressorModule)
    };
}
