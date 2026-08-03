#pragma once

#include <JuceHeader.h>
#include "../DSP/SmoothedBiquad.h"
#include "../DSP/SmoothedBypass.h"
#include "../MasteringModule.h"
#include <array>

namespace oxygen
{
    class DynamicEqModule : public MasteringModule
    {
    public:
        static constexpr int NumBands = 4;
        static constexpr std::array<float, NumBands> CenterFrequencies { 140.0f, 380.0f, 3200.0f, 9600.0f };
        static constexpr std::array<float, NumBands> BandQValues { 0.92f, 1.04f, 1.12f, 0.96f };

        DynamicEqModule();
        ~DynamicEqModule() override;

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
            SampleType currentReductionDb = 0;
            SampleType detectorAttackCoeff = 0;
            SampleType detectorReleaseCoeff = 0;
            SampleType reductionAttackCoeff = 0;
            SampleType reductionReleaseCoeff = 0;
            juce::LinearSmoothedValue<SampleType> thresholdDb;
            juce::LinearSmoothedValue<SampleType> maxCutDb;
        };

        template <typename SampleType>
        struct DspState
        {
            std::array<dsp::SmoothedBiquad<SampleType>, NumBands> detectorFilters;
            std::array<dsp::SmoothedBiquad<SampleType>, NumBands> dynamicFilters;
            std::array<BandRuntimeState<SampleType>, NumBands> bands;
            dsp::SmoothedBypass<SampleType> bypass;
            double sampleRate = 44100.0;
            int coefficientCountdown = 0;
        };

        static constexpr int coefficientUpdateInterval = 8;
        DspState<float> floatState;
        DspState<double> doubleState;

        template <typename SampleType>
        void prepareState(DspState<SampleType>& state, double sampleRate);

        template <typename SampleType>
        void processBlockInternal(juce::AudioBuffer<SampleType>& buffer, DspState<SampleType>& state);

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DynamicEqModule)
    };
}
