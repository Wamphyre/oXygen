#include "StereoImagerEditor.h"
#include "Theme.h"

namespace oxygen
{
    StereoImagerEditor::StereoImagerEditor(StereoImagerModule& processor, juce::AudioProcessorValueTreeState& state)
        : AudioProcessorEditor(&processor)
    {
        auto attachSlider = [&](Control& control, const juce::String& id, bool horizontal)
        {
            auto& slider = control.slider;
            slider.setName(state.getParameter(id)->getName(64));
            slider.setSliderStyle(horizontal ? juce::Slider::LinearBar : juce::Slider::LinearVertical);
            slider.setTextBoxStyle(horizontal ? juce::Slider::TextBoxLeft : juce::Slider::TextBoxBelow,
                                   false, 70, 18);
            slider.setColour(juce::Slider::trackColourId, Theme::Colors::Primary.withAlpha(0.3f));
            slider.setColour(juce::Slider::thumbColourId, Theme::Colors::Primary);
            slider.setTooltip(slider.getName());
            addAndMakeVisible(slider);
            control.attachment = std::make_unique<SliderAttachment>(state, id, slider);
        };
        constexpr const char* widthIDs[] { "LowWidth", "LowMidWidth", "HighMidWidth", "HighWidth", "Stereoize", "StereoizeDelay" };
        for (size_t i = 0; i < controls.size(); ++i)
            attachSlider(controls[i], widthIDs[i], false);
        controls[4].slider.setTextValueSuffix("%");
        controls[4].slider.setTooltip("Add delayed mid to the sides of widened bands");
        controls[5].slider.setTextValueSuffix(" ms");
        widthMode.setName("Width mode");
        widthMode.setTooltip("Protected limits widening by correlation. Broadband M/S uses one width for the entire signal.");
        widthMode.addItemList({ "Protected", "Direct M/S", "Broadband M/S" }, 1);
        widthMode.onChange = [this]
        {
            const bool multiband = widthMode.getSelectedId() != 3;
            for (auto& crossover : crossovers)
                crossover.slider.setEnabled(multiband);
            for (size_t i = 1; i < 4; ++i)
                controls[i].slider.setEnabled(multiband);
            repaint();
        };
        addAndMakeVisible(widthMode);
        modeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            state, "WidthMode", widthMode);
        constexpr const char* crossoverIDs[] { "LowMidX", "MidHighX", "HighX" };
        for (size_t i = 0; i < crossovers.size(); ++i)
        {
            attachSlider(crossovers[i], crossoverIDs[i], true);
            crossovers[i].slider.setTextValueSuffix(" Hz");
        }
        setSize(520, 156);
    }

    void StereoImagerEditor::paint(juce::Graphics& g)
    {
        auto area = getLocalBounds().reduced(4);
        g.setColour(Theme::Colors::OnSurfaceVariant);
        g.setFont(Theme::Fonts::getBody().withHeight(12.0f));
        g.drawText("Xovers", area.removeFromTop(26).removeFromLeft(58), juce::Justification::centredLeft);
        auto labels = area.removeFromBottom(18);
        const int width = labels.getWidth() / static_cast<int>(controls.size());
        for (const auto* label : { widthMode.getSelectedId() == 3 ? "Width" : "Low width", "Low-mid width", "High-mid width", "High width", "Stereoize", "Delay" })
            g.drawText(label, labels.removeFromLeft(width), juce::Justification::centred);
    }

    void StereoImagerEditor::resized()
    {
        auto area = getLocalBounds().reduced(4);
        auto crossoverArea = area.removeFromTop(26);
        crossoverArea.removeFromLeft(58);
        widthMode.setBounds(crossoverArea.removeFromRight(124).reduced(2));
        const int crossoverWidth = crossoverArea.getWidth() / static_cast<int>(crossovers.size());
        for (auto& control : crossovers)
            control.slider.setBounds(crossoverArea.removeFromLeft(crossoverWidth).reduced(2));
        area.removeFromBottom(18);
        const int width = area.getWidth() / static_cast<int>(controls.size());
        for (auto& control : controls)
            control.slider.setBounds(area.removeFromLeft(width).reduced(5, 2));
    }
}
