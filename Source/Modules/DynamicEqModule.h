#pragma once

#include <JuceHeader.h>
#include "../MasteringModule.h"
#include "../DSP/SmoothedBiquad.h"
#include <array>

namespace oxygen
{
    class DynamicEqModule : public MasteringModule
    {
    public:
        static constexpr int NumBands = 4;
        static constexpr std::array<const char*, NumBands> BandPrefixes { "Low", "LowMid", "HighMid", "High" };
        static constexpr std::array<float, NumBands> CenterFrequencies { 140.0f, 380.0f, 3200.0f, 9600.0f };
        static constexpr std::array<float, NumBands> BandQValues { 0.92f, 1.04f, 1.12f, 0.96f };

        DynamicEqModule();
        ~DynamicEqModule() override;

        void prepareToPlay(double sampleRate, int samplesPerBlock) override;
        void reset() override;
        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;

        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override;

        static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
        juce::AudioProcessorValueTreeState apvts;
        juce::RangedAudioParameter* getBypassParameter() const override { return apvts.getParameter("Bypass"); }

    private:
        struct BandRuntimeState
        {
            std::atomic<float>* thresholdParam = nullptr;
            std::atomic<float>* rangeParam = nullptr;
            std::atomic<float>* frequencyParam = nullptr;
            std::atomic<float>* qParam = nullptr;
            std::atomic<float>* directionParam = nullptr;
            juce::SmoothedValue<double, juce::ValueSmoothingTypes::Multiplicative> frequency, q;
            juce::LinearSmoothedValue<float> direction;
            float thresholdDb = -24.0f;
            float rangeDb = 0.0f;
            float attackCoeff = 0.0f;
            float releaseCoeff = 0.0f;
            float envelope = 0.0f;
            float localPower = 0.0f, trackedPower = 0.0f;
            float appliedGainDb = 0.0f;
        };

        std::array<dsp::SmoothedBiquad<double>, NumBands> isolationFilters;
        std::array<dsp::SmoothedBiquad<double>, NumBands> dynamicFilters;
        int controlPosition = 0;
        static constexpr int controlInterval = 32;
        std::array<BandRuntimeState, NumBands> runtimeStates;
        double processingRate = 44100.0;
        float powerCoeff = 0.0f;
        juce::LinearSmoothedValue<float> classicMix;
        std::atomic<float>* responseParam = nullptr;

        void updateParameters();

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DynamicEqModule)
    };
}
