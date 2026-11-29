#pragma once

#include <JuceHeader.h>
#include "../MasteringModule.h"
#include "../DSP/FourBandCrossover.h"

namespace oxygen
{

    class MultibandCompressorModule : public MasteringModule
    {
    public:
        MultibandCompressorModule();
        ~MultibandCompressorModule() override;

        void prepareToPlay(double sampleRate, int samplesPerBlock) override;
        void reset() override;
        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;

        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override;

        // Parameter layout
        static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
        juce::AudioProcessorValueTreeState apvts;
        juce::RangedAudioParameter* getBypassParameter() const override { return apvts.getParameter("Bypass"); }

    private:

        enum class Detector { hybrid, peak, rms };

        struct BandControls
        {
            std::atomic<float>* threshold;
            std::atomic<float>* ratio;
            std::atomic<float>* attack;
            std::atomic<float>* release;
            std::atomic<float>* gain;
            std::atomic<float>* mix;
            std::atomic<float>* knee;
        };

        struct BandRuntimeState
        {
            float thresholdDb = 0.0f, kneeWidthDb = -1.0f, kneeStartLevel = 0.0f, slope = 0.0f;
            float attackMs = -1.0f, releaseMs = -1.0f, attackCoeff = 0.0f, releaseCoeff = 0.0f;
            float envelope = 0.0f, meanSquare = 0.0f, heldLevel = 0.0f;
            float rmsStep = 1.0f, peakDecay = 0.0f;
            juce::SmoothedValue<float> makeup, wet;
        };

        dsp::FourBandCrossover<float> crossover;
        std::array<BandControls, 4> controls;
        std::array<BandRuntimeState, 4> bands;
        double processingRate = 44100.0;

        void updateParameters();
        float computeBandGain(BandRuntimeState&, Detector, float peak, float channelPower);

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MultibandCompressorModule)
    };

}
