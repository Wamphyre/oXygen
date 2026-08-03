#pragma once

#include <JuceHeader.h>
#include "../DSP/SmoothedBiquad.h"
#include "../DSP/SmoothedBypass.h"
#include "../MasteringModule.h"
#include <array>

namespace oxygen
{
    class EqualizerModule : public MasteringModule
    {
    public:
        EqualizerModule();
        ~EqualizerModule() override;

        void prepareToPlay(double sampleRate, int samplesPerBlock) override;
        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
        void processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages) override;

        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override;

        static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
        juce::AudioProcessorValueTreeState apvts;
        juce::RangedAudioParameter* getBypassParameter() const override { return apvts.getParameter("Bypass"); }

        static constexpr int NumBands = 15;
        static constexpr float Frequencies[NumBands] = {
            30.0f, 40.0f, 60.0f, 100.0f,
            180.0f, 300.0f, 500.0f, 900.0f,
            1500.0f, 2500.0f, 4000.0f, 6000.0f,
            10000.0f, 15000.0f, 20000.0f
        };
        static constexpr std::array<float, NumBands> BandQValues = {
            0.78f, 0.84f, 0.92f, 1.02f,
            1.10f, 1.16f, 1.22f, 1.28f,
            1.28f, 1.22f, 1.14f, 1.05f,
            0.95f, 0.84f, 0.76f
        };

    private:
        template <typename SampleType>
        struct DspState
        {
            std::array<dsp::SmoothedBiquad<SampleType>, NumBands> filters;
            std::array<juce::LinearSmoothedValue<SampleType>, NumBands> gainsDb;
            dsp::SmoothedBypass<SampleType> bypass;
            double sampleRate = 44100.0;
            int coefficientCountdown = 0;
        };

        static constexpr int coefficientUpdateInterval = 16;
        static constexpr double parameterSmoothingSeconds = 0.035;
        DspState<float> floatState;
        DspState<double> doubleState;

        template <typename SampleType>
        void prepareState(DspState<SampleType>& state, double sampleRate);

        template <typename SampleType>
        void processBlockInternal(juce::AudioBuffer<SampleType>& buffer, DspState<SampleType>& state);

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(EqualizerModule)
    };
}
