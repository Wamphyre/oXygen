#pragma once

#include <JuceHeader.h>
#include "../DSP/SmoothedBypass.h"
#include "../MasteringModule.h"

namespace oxygen
{

    class GainModule : public MasteringModule
    {
    public:
        GainModule() : MasteringModule("Gain")
        {
            addParameter(gainParam = new juce::AudioParameterFloat(
                "gain", "Gain", 0.0f, 2.0f, 1.0f));
            addParameter(bypassParam = new juce::AudioParameterBool(
                "bypass", "Bypass", false));
        }

        ~GainModule() override = default;

        juce::RangedAudioParameter* getBypassParameter() const override { return bypassParam; }

        void prepareToPlay(double sampleRate, int samplesPerBlock) override
        {
            juce::ignoreUnused(samplesPerBlock);
            prepareState(floatState, sampleRate);
            prepareState(doubleState, sampleRate);
        }
        void releaseResources() override {}

        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            processBlockInternal(buffer, floatState);
        }

        void processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer&) override
        {
            processBlockInternal(buffer, doubleState);
        }

    private:
        template <typename SampleType>
        struct DspState
        {
            juce::LinearSmoothedValue<SampleType> gain;
            dsp::SmoothedBypass<SampleType> bypass;
        };

        template <typename SampleType>
        void prepareState(DspState<SampleType>& state, double sampleRate)
        {
            state.gain.reset(sampleRate, 0.02);
            state.gain.setCurrentAndTargetValue(static_cast<SampleType>(gainParam->get()));
            state.bypass.prepare(sampleRate);
            state.bypass.setBypassed(bypassParam->get());
        }

        template <typename SampleType>
        void processBlockInternal(juce::AudioBuffer<SampleType>& buffer, DspState<SampleType>& state)
        {
            state.gain.setTargetValue(static_cast<SampleType>(gainParam->get()));
            state.bypass.setBypassed(bypassParam->get());

            const int numChannels = buffer.getNumChannels();
            const int numSamples = buffer.getNumSamples();
            for (int sample = 0; sample < numSamples; ++sample)
            {
                const auto gain = state.gain.getNextValue();
                const auto wetMix = state.bypass.getNextWetMix();
                const auto effectiveGain = static_cast<SampleType>(1)
                                         + wetMix * (gain - static_cast<SampleType>(1));
                for (int channel = 0; channel < numChannels; ++channel)
                    buffer.getWritePointer(channel)[sample] *= effectiveGain;
            }
        }

        juce::AudioParameterFloat* gainParam;
        juce::AudioParameterBool* bypassParam;
        DspState<float> floatState;
        DspState<double> doubleState;
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(GainModule)
    };

} // namespace oxygen
