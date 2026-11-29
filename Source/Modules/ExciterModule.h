#pragma once

#include "OptionalModule.h"

namespace oxygen
{
    class ExciterModule final : public OptionalModule
    {
    public:
        ExciterModule();
        ~ExciterModule() override;

        static juce::StringArray modeNames();
        using OptionalModule::processBlock;
        void prepareToPlay(double sampleRate, int maximumBlockSize) override;
        void reset() override;
        void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
        juce::AudioProcessorEditor* createEditor() override;

    private:
        struct Engine;
        std::unique_ptr<Engine> engine;
    };
}
