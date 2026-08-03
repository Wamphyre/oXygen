#pragma once

#include <JuceHeader.h>
#include "../DSP/FourBandCrossover.h"
#include "../DSP/SmoothedBypass.h"
#include "../MasteringModule.h"
#include <array>

namespace oxygen
{
    class StereoImagerModule : public MasteringModule
    {
    public:
        StereoImagerModule();
        ~StereoImagerModule() override;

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
        struct SpatialState
        {
            SampleType sumL2 = 0;
            SampleType sumR2 = 0;
            SampleType sumLR = 0;
            SampleType sumMid2 = 0;
            SampleType sumSide2 = 0;
            SampleType safeSideScale = 1;
            SampleType energyCompensation = 1;
            juce::LinearSmoothedValue<SampleType> requestedWidth;
        };

        template <typename SampleType>
        struct DspState
        {
            dsp::FourBandCrossover<SampleType> crossover;
            std::array<juce::AudioBuffer<SampleType>, 4> bandBuffers;
            juce::AudioBuffer<SampleType> dryBuffer;
            std::array<SpatialState<SampleType>, 4> spatial;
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
                                SpatialState<SampleType>& state,
                                int bandIndex,
                                double sampleRate,
                                int numSamples);

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(StereoImagerModule)
    };
}
