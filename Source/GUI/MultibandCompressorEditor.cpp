#include "MultibandCompressorEditor.h"
#include "Theme.h"

namespace oxygen
{
    namespace
    {
        constexpr const char* bandIDs[] { "Low", "LowMid", "HighMid", "High" };
        constexpr const char* bandLabels[] { "Low", "Low-mid", "High-mid", "High" };
        constexpr const char* controlIDs[] { "Thresh", "Ratio", "Attack", "Release", "Knee", "Gain", "Mix" };
        constexpr const char* columnLabels[] { "Threshold", "Ratio", "Attack", "Release", "Knee", "Makeup", "Wet mix" };
        constexpr const char* units[] { " dB", ":1", " ms", " ms", " dB", " dB", "%" };
        constexpr int labelWidth = 58, crossoverHeight = 28, headingHeight = 20, rowHeight = 29;
    }

    MultibandCompressorEditor::MultibandCompressorEditor(MultibandCompressorModule& processor,
                                                          juce::AudioProcessorValueTreeState& state)
        : AudioProcessorEditor(&processor)
    {
        auto attachSlider = [&](Control& control, const juce::String& id, const juce::String& suffix)
        {
            auto& slider = control.slider;
            slider.setName(state.getParameter(id)->getName(64));
            slider.setTooltip(slider.getName());
            slider.setSliderStyle(juce::Slider::LinearBar);
            slider.setColour(juce::Slider::trackColourId, Theme::Colors::Primary.withAlpha(0.27f));
            slider.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 64, 22);
            addAndMakeVisible(slider);
            control.attachment = std::make_unique<SliderAttachment>(state, id, slider);
            slider.setTextValueSuffix(suffix);
        };
        for (size_t i = 0; i < bands.size(); ++i)
            for (size_t j = 0; j < bands[i].size(); ++j)
                attachSlider(bands[i][j], juce::String(bandIDs[i]) + controlIDs[j], units[j]);
        constexpr const char* crossoverIDs[] { "LowMidX", "MidHighX", "HighX" };
        for (size_t i = 0; i < crossovers.size(); ++i)
            attachSlider(crossovers[i], crossoverIDs[i], " Hz");

        detector.setName("Level detector");
        detector.setTooltip("Level detector for all bands");
        detector.addItemList({ "Hybrid", "Peak", "RMS" }, 1);
        addAndMakeVisible(detector);
        detectorAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            state, "Detector", detector);
        setSize(700, 178);
    }

    void MultibandCompressorEditor::paint(juce::Graphics& g)
    {
        auto area = getLocalBounds().reduced(4);
        auto top = area.removeFromTop(crossoverHeight);
        g.setFont(Theme::Fonts::getBody().withHeight(11.0f));
        g.setColour(Theme::Colors::OnSurfaceVariant);
        g.drawText("Xovers", top.removeFromLeft(labelWidth), juce::Justification::centredLeft);
        top.removeFromRight(94);
        g.drawText("Detector", top.removeFromRight(58), juce::Justification::centredRight);

        auto columns = area.removeFromTop(headingHeight);
        columns.removeFromLeft(labelWidth);
        const int width = columns.getWidth() / static_cast<int>(bands.front().size());
        for (const auto* label : columnLabels)
            g.drawText(label, columns.removeFromLeft(width), juce::Justification::centred);
        for (const auto* label : bandLabels)
            g.drawText(label, area.removeFromTop(rowHeight).removeFromLeft(labelWidth),
                       juce::Justification::centredLeft);
    }

    void MultibandCompressorEditor::resized()
    {
        auto area = getLocalBounds().reduced(4);
        auto top = area.removeFromTop(crossoverHeight);
        top.removeFromLeft(labelWidth);
        detector.setBounds(top.removeFromRight(94).reduced(3, 2));
        top.removeFromRight(58);
        const int crossoverWidth = top.getWidth() / static_cast<int>(crossovers.size());
        for (auto& control : crossovers)
            control.slider.setBounds(top.removeFromLeft(crossoverWidth).reduced(2));
        area.removeFromTop(headingHeight);
        for (auto& band : bands)
        {
            auto row = area.removeFromTop(rowHeight);
            row.removeFromLeft(labelWidth);
            const int width = row.getWidth() / static_cast<int>(band.size());
            for (auto& control : band)
                control.slider.setBounds(row.removeFromLeft(width).reduced(2, 3));
        }
    }
}
