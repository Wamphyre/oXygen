#include "ExciterEditor.h"
#include "Theme.h"

namespace oxygen
{
    namespace
    {
        constexpr int topHeight = 30, headingHeight = 22, rowHeight = 29, labelWidth = 76;
        constexpr std::array<const char*, 3> xoverIds { "LowCrossover", "MidCrossover", "HighCrossover" };
        constexpr std::array<const char*, 4> labels { "Low", "Low-mid", "High-mid", "High" };
    }

    ExciterEditor::ExciterEditor(ExciterModule& module)
        : AudioProcessorEditor(&module), state(module.apvts)
    {
        attach(layoutMenu, "Bands", { "Full band", "Four bands" });
        for (size_t i = 0; i < crossovers.size(); ++i)
            attach(crossovers[i], xoverIds[i], " Hz");
        for (size_t i = 0; i < bands.size(); ++i)
        {
            auto& band = bands[i];
            const auto id = "Band" + juce::String(static_cast<int>(i + 1));
            attach(band.mode, id + "Mode", ExciterModule::modeNames());
            attach(band.amount, id + "Amount", "");
            attach(band.mix, id + "Mix", "%");
        }
        attach(shelfFreq, "ShelfFreq", " Hz");
        attach(shelfGain, "ShelfGain", " dB");
        layoutMenu.box.onChange = [this] { updateLayoutChoice(); };
        updateLayoutChoice();
        setSize(700, 208);
    }

    void ExciterEditor::attach(Slider& control, const juce::String& id, const juce::String& units)
    {
        auto& slider = control.slider;
        slider.setName(state.getParameter(id)->getName(64));
        slider.setTooltip(slider.getName());
        slider.setSliderStyle(juce::Slider::LinearBar);
        slider.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 72, 22);
        slider.setColour(juce::Slider::trackColourId, Theme::Colors::Primary.withAlpha(0.28f));
        addAndMakeVisible(slider);
        control.attachment = std::make_unique<SliderAttachment>(state, id, slider);
        slider.setTextValueSuffix(units);
    }

    void ExciterEditor::attach(Menu& control, const juce::String& id, const juce::StringArray& names)
    {
        control.box.setName(state.getParameter(id)->getName(64));
        control.box.setTooltip(control.box.getName());
        control.box.addItemList(names, 1);
        addAndMakeVisible(control.box);
        control.attachment = std::make_unique<ComboAttachment>(state, id, control.box);
    }

    void ExciterEditor::updateLayoutChoice()
    {
        const bool split = layoutMenu.box.getSelectedId() == 2;
        for (auto& crossover : crossovers) crossover.slider.setEnabled(split);
        for (size_t i = 1; i < bands.size(); ++i)
        {
            bands[i].mode.box.setEnabled(split);
            bands[i].amount.slider.setEnabled(split);
            bands[i].mix.slider.setEnabled(split);
        }
        repaint();
    }

    void ExciterEditor::resized()
    {
        auto area = getLocalBounds().reduced(6);
        auto top = area.removeFromTop(topHeight);
        layoutMenu.box.setBounds(top.removeFromLeft(112).reduced(1, 3));
        top.removeFromLeft(68);
        const int third = top.getWidth() / 3;
        for (auto& control : crossovers) control.slider.setBounds(top.removeFromLeft(third).reduced(3, 4));
        area.removeFromTop(headingHeight);
        for (auto& band : bands)
        {
            auto row = area.removeFromTop(rowHeight);
            row.removeFromLeft(labelWidth);
            const int col = row.getWidth() / 3;
            band.mode.box.setBounds(row.removeFromLeft(col).reduced(3, 3));
            band.amount.slider.setBounds(row.removeFromLeft(col).reduced(3, 3));
            band.mix.slider.setBounds(row.reduced(3, 3));
        }
        auto shelf = area.removeFromTop(rowHeight);
        shelf.removeFromLeft(labelWidth);
        shelfFreq.slider.setBounds(shelf.removeFromLeft(shelf.getWidth() / 2).reduced(3, 3));
        shelfGain.slider.setBounds(shelf.reduced(3, 3));
    }

    void ExciterEditor::paint(juce::Graphics& g)
    {
        const bool split = layoutMenu.box.getSelectedId() == 2;
        auto area = getLocalBounds().reduced(6);
        auto top = area.removeFromTop(topHeight);
        top.removeFromLeft(112);
        g.setFont(Theme::Fonts::getBody().withHeight(12.0f));
        g.setColour(Theme::Colors::OnSurfaceVariant);
        g.drawText("Crossovers", top.removeFromLeft(68), juce::Justification::centred);
        auto heads = area.removeFromTop(headingHeight);
        heads.removeFromLeft(labelWidth);
        const int col = heads.getWidth() / 3;
        for (const auto* title : { "Character", "Amount", "Wet mix" })
            g.drawText(title, heads.removeFromLeft(col), juce::Justification::centred);
        for (size_t i = 0; i < bands.size(); ++i)
        {
            g.setColour(Theme::Colors::OnSurfaceVariant.withAlpha(i == 0 || split ? 1.0f : 0.5f));
            g.drawText(i == 0 && !split ? "Full band" : labels[i], area.removeFromTop(rowHeight).removeFromLeft(labelWidth),
                       juce::Justification::centredLeft);
        }
        g.setColour(Theme::Colors::OnSurfaceVariant);
        g.drawText("Post shelf", area.removeFromTop(rowHeight).removeFromLeft(labelWidth), juce::Justification::centredLeft);
    }
}
