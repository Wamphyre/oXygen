#pragma once

#include <JuceHeader.h>
#include "../MasteringModule.h"
#include "../DSP/SlidingMinimum.h"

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
        void reset() override;
        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;

        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override;

        // Parameter layout
        static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
        juce::AudioProcessorValueTreeState apvts;
        juce::RangedAudioParameter* getBypassParameter() const override { return apvts.getParameter("Bypass"); }

    private:
        static constexpr double parameterSmoothingMs = 20.0;
        static constexpr size_t maxSupportedChannels = 2;

        float lastThreshold = -100.0f, lastRelease = -1.0f, lastCeiling = -100.0f;
        int lastModeIndex = -1;
        float currentGain = 1.0f;
        int totalLatencySamples = 0;
        int delayWritePosition = 0;
        size_t gainWritePosition = 0;
        int bypassDelayWritePosition = 0;
        double processingRate = 44100.0;
        int preparedBlockSize = 0;
        bool wetSuspended = false;
        int warmupRemaining = 0;
        int clipDelayPosition = 0, clipWarmupRemaining = 0;
        bool clipSuspended = false;
        juce::dsp::Oversampling<float> oversampling
        {
            maxSupportedChannels,
            oversamplingFactorExponent,
            juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple,
            true,
            true
        };
        juce::dsp::Oversampling<float> detectorOversampling
        {
            maxSupportedChannels,
            oversamplingFactorExponent,
            juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple,
            true
        };
        juce::LinearSmoothedValue<float> inputDriveSmoothed;
        juce::LinearSmoothedValue<float> ceilingGainSmoothed;
        juce::LinearSmoothedValue<float> clipMixSmoothed;
        juce::LinearSmoothedValue<float> clipOnsetSmoothed, clipCeilingSmoothed;
        juce::LinearSmoothedValue<float> wetMix;
        juce::AudioBuffer<float> delayBuffer;
        juce::AudioBuffer<float> bypassDelayBuffer;
        juce::AudioBuffer<float> dryScratch;
        juce::AudioBuffer<float> clipDryDelay, clipScratch;
        dsp::SlidingMinimum gainReductionMinimum;
        std::vector<float> gainHistory;
        std::vector<float> blockCeilings;
        double gainSum = 0.0;
        double inverseWindowSize = 1.0;

        void updateParameters();
        void resetLimiterState();
        void processChunk(juce::AudioBuffer<float>& buffer, bool bypassed);
        void processWet(juce::AudioBuffer<float>& buffer);
        void processBypassDelay(const juce::AudioBuffer<float>& input, juce::AudioBuffer<float>* delayed);

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MaximizerModule)
    };

}
