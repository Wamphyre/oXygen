#pragma once

#include <JuceHeader.h>
#include "../Modules/MultibandCompressorModule.h"

namespace oxygen
{
    class MultibandCompressorEditor : public juce::AudioProcessorEditor
    {
    public:
        MultibandCompressorEditor(MultibandCompressorModule&, juce::AudioProcessorValueTreeState&);
        void paint(juce::Graphics&) override;
        void resized() override;

    private:
        using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
        struct Control
        {
            juce::Slider slider;
            std::unique_ptr<SliderAttachment> attachment;
        };
        std::array<std::array<Control, 7>, 4> bands;
        std::array<Control, 3> crossovers;
        juce::ComboBox detector;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> detectorAttachment;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MultibandCompressorEditor)
    };
}
