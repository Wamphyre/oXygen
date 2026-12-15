#pragma once

#include <JuceHeader.h>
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
            smoothedGain.reset(sampleRate, 0.02);
            reset();
        }

        void reset() override
        {
            smoothedGain.setCurrentAndTargetValue(bypassParam->get() ? 1.0f : gainParam->get());
        }
        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override { return new juce::GenericAudioProcessorEditor(*this); }
        void releaseResources() override {}

        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            // Ramp through unity when bypass changes, just like trim automation.
            smoothedGain.setTargetValue(bypassParam->get() ? 1.0f : gainParam->get());

            smoothedGain.applyGain(buffer, buffer.getNumSamples());
        }

    private:
        juce::AudioParameterFloat* gainParam;
        juce::AudioParameterBool* bypassParam;
        juce::LinearSmoothedValue<float> smoothedGain;
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(GainModule)
    };

} // namespace oxygen
