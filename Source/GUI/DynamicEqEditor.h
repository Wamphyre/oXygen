#pragma once

#include <JuceHeader.h>
#include "../Modules/DynamicEqModule.h"
#include <array>

namespace oxygen
{
    class DynamicEqEditor : public juce::AudioProcessorEditor
    {
    public:
        DynamicEqEditor(DynamicEqModule&, juce::AudioProcessorValueTreeState&);
        void paint(juce::Graphics&) override;
        void resized() override;

    private:
        struct Control
        {
            juce::Slider slider;
            std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
        };

        struct BandControls
        {
            std::array<Control, 4> sliders;
            juce::ComboBox direction;
            std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> directionAttachment;
        };

        std::array<BandControls, DynamicEqModule::NumBands> bands;
        juce::ComboBox response;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> responseAttachment;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DynamicEqEditor)
    };
}
