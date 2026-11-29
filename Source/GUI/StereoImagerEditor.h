#pragma once

#include <JuceHeader.h>
#include "../Modules/StereoImagerModule.h"

namespace oxygen
{
    class StereoImagerEditor : public juce::AudioProcessorEditor
    {
    public:
        StereoImagerEditor(StereoImagerModule&, juce::AudioProcessorValueTreeState&);
        void paint(juce::Graphics&) override;
        void resized() override;

    private:
        using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
        struct Control
        {
            juce::Slider slider;
            std::unique_ptr<SliderAttachment> attachment;
        };
        std::array<Control, 3> crossovers;
        std::array<Control, 6> controls;
        juce::ComboBox widthMode;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeAttachment;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(StereoImagerEditor)
    };
}
