#include "DynamicEqEditor.h"
#include "Theme.h"

namespace oxygen
{
    namespace
    {
        constexpr const char* ids[] { "Frequency", "Q", "Thresh", "Range" };
        constexpr const char* titles[] { "Frequency", "Q", "Threshold", "Range", "Direction" };
        constexpr const char* units[] { " Hz", "", " dB", " dB" };
        constexpr int bandWidth = 58, headerHeight = 24, rowHeight = 32;
    }

    DynamicEqEditor::DynamicEqEditor(DynamicEqModule& processor, juce::AudioProcessorValueTreeState& state)
        : AudioProcessorEditor(&processor)
    {
        for (size_t i = 0; i < bands.size(); ++i)
        {
            auto& band = bands[i];
            const juce::String prefix = DynamicEqModule::BandPrefixes[i];
            const juce::String label = "Band " + juce::String((int) i + 1) + " ";
            for (size_t j = 0; j < band.sliders.size(); ++j)
            {
                auto& control = band.sliders[j];
                auto& slider = control.slider;
                slider.setName(label + titles[j]);
                slider.setTooltip(slider.getName());
                slider.setSliderStyle(juce::Slider::LinearBar);
                slider.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 80, 22);
                slider.setColour(juce::Slider::trackColourId, Theme::Colors::Primary.withAlpha(0.27f));
                addAndMakeVisible(slider);
                control.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
                    state, prefix + ids[j], slider);
                slider.setTextValueSuffix(units[j]);
            }
            band.direction.setName(label + "direction");
            band.direction.setTooltip("Cut or boost when the band level crosses the threshold.");
            band.direction.addItemList({ "Cut", "Boost" }, 1);
            addAndMakeVisible(band.direction);
            band.directionAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
                state, prefix + "Direction", band.direction);
        }
        response.setName("Dynamic response");
        response.setTooltip("Proportional reaches the full range at 0 dBFS. Classic applies the original oXygen response.");
        response.addItemList({ "Proportional", "Classic" }, 1);
        addAndMakeVisible(response);
        responseAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            state, "Response", response);
        setSize(700, 188);
    }

    void DynamicEqEditor::paint(juce::Graphics& g)
    {
        g.setColour(Theme::Colors::OnSurfaceVariant);
        g.setFont(Theme::Fonts::getBody().withHeight(12.0f));
        auto bounds = getLocalBounds().reduced(4);
        g.drawText("Response", bounds.removeFromTop(28).removeFromLeft(64), juce::Justification::centredLeft);
        auto header = bounds.removeFromTop(headerHeight);
        header.removeFromLeft(bandWidth);
        const int width = header.getWidth() / 5;
        for (auto* title : titles)
            g.drawText(title, header.removeFromLeft(width), juce::Justification::centred);
        g.setColour(Theme::Colors::Secondary);
        for (size_t i = 0; i < bands.size(); ++i)
            g.drawText("Band " + juce::String((int) i + 1), bounds.removeFromTop(rowHeight).removeFromLeft(bandWidth),
                       juce::Justification::centredLeft);
    }

    void DynamicEqEditor::resized()
    {
        auto bounds = getLocalBounds().reduced(4);
        auto top = bounds.removeFromTop(28);
        top.removeFromLeft(64);
        response.setBounds(top.removeFromLeft(136).reduced(2, 2));
        bounds.removeFromTop(headerHeight);
        for (auto& band : bands)
        {
            auto row = bounds.removeFromTop(rowHeight);
            row.removeFromLeft(bandWidth);
            const int width = row.getWidth() / 5;
            for (auto& control : band.sliders)
                control.slider.setBounds(row.removeFromLeft(width).reduced(3, 3));
            band.direction.setBounds(row.removeFromLeft(width).reduced(3, 3));
        }
    }
}
