#pragma once

#include "../Modules/ExciterModule.h"

namespace oxygen
{
    class ExciterEditor final : public juce::AudioProcessorEditor
    {
    public:
        explicit ExciterEditor(ExciterModule&);
        void resized() override;
        void paint(juce::Graphics&) override;

    private:
        using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
        using ComboAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
        struct Slider
        {
            juce::Slider slider;
            std::unique_ptr<SliderAttachment> attachment;
        };
        struct Menu
        {
            juce::ComboBox box;
            std::unique_ptr<ComboAttachment> attachment;
        };
        struct BandControls { Menu mode; Slider amount, mix; };

        void attach(Slider&, const juce::String& id, const juce::String& units);
        void attach(Menu&, const juce::String& id, const juce::StringArray&);
        void updateLayoutChoice();

        juce::AudioProcessorValueTreeState& state;
        std::array<BandControls, 4> bands;
        Menu layoutMenu;
        std::array<Slider, 3> crossovers;
        Slider shelfFreq, shelfGain;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ExciterEditor)
    };
}
