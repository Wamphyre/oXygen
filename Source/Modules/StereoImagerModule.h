#pragma once

#include <JuceHeader.h>
#include "../MasteringModule.h"
#include "../DSP/FourBandCrossover.h"

namespace oxygen
{

    class StereoImagerModule : public MasteringModule
    {
    public:
        StereoImagerModule();
        ~StereoImagerModule() override;

        void prepareToPlay(double sampleRate, int samplesPerBlock) override;
        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
        void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override { resetOnResume = true; }
        void processBlockBypassed(juce::AudioBuffer<double>&, juce::MidiBuffer&) override { resetOnResume = true; }
        void reset() override;

        static constexpr double maxStereoizeDelaySeconds = 0.020;
        double getTailLengthSeconds() const override { return maxStereoizeDelaySeconds; }

        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override;

        // Parameter layout
        static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
        juce::AudioProcessorValueTreeState apvts;
        juce::RangedAudioParameter* getBypassParameter() const override { return apvts.getParameter("Bypass"); }

    private:

        dsp::FourBandCrossover<float> crossover;
        std::array<std::atomic<float>*, 4> widthControls;
        struct WidthState
        {
            double l2 = 0.0, r2 = 0.0, lr = 0.0;
            float sideGain = 1.0f, midGain = 1.0f, addedSideGain = 0.0f;
        };
        std::array<WidthState, 4> widthStates;
        std::vector<std::array<float, 5>> midDelay;
        juce::SmoothedValue<float> broadbandMix, broadbandWidth, broadbandSend;
        int delayPosition = 0;
        bool resetOnResume = false;
        double processingRate = 44100.0;
        juce::SmoothedValue<float> delaySamples;
        double detectorStep = 0.0;
        float gainStep = 0.0f;
        void updateCrossovers();
        void processBand(WidthState&, bool direct, float requestedScale, float stereoize,
                         float& left, float& right, float delayedMid);

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(StereoImagerModule)
    };

}
