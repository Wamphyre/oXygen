#pragma once

#include "OptionalModule.h"
#include <array>
#include <cstdint>
#include <vector>

namespace oxygen
{
    class UnlimiterModule final : public OptionalModule
    {
    public:
        UnlimiterModule();
        using OptionalModule::processBlock;
        void prepareToPlay(double sampleRate, int maximumBlockSize) override;
        void reset() override;
        void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    private:
        struct Channel
        {
            std::vector<float> dry, driven, recovered;
            uint64_t flatStart = 0, flatEnd = 0;
            bool flat = false, hasEnd = false;
        };
        static juce::AudioProcessorValueTreeState::ParameterLayout makeLayout();
        void reconstruct(Channel&, float threshold, float amount);
        size_t index(uint64_t n) const noexcept { return (size_t) n & mask; }

        std::array<Channel, 2> channels;
        std::atomic<float> *thresholdParam, *amountParam, *inputParam, *outputParam;
        juce::LinearSmoothedValue<float> threshold, strength, inputGain, outputGain, wet;
        float fastEnv = 0.0f, slowEnv = 0.0f, aboveThresholdDensity = 0.0f, densityStep = 0.0f;
        float fastRelease = 0.0f, slowAttack = 0.0f, slowRelease = 0.0f;
        uint64_t counter = 0;
        size_t mask = 0;
        int lookahead = 0;
    };
}
