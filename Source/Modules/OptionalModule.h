#pragma once

#include "../MasteringModule.h"

namespace oxygen
{
    class OptionalModule : public MasteringModule
    {
    public:
        using Layout = juce::AudioProcessorValueTreeState::ParameterLayout;

        OptionalModule(const juce::String& name, Layout layout)
            : MasteringModule(name), apvts(*this, nullptr, "Parameters", withBypass(std::move(layout))),
              bypass(*apvts.getRawParameterValue("Bypass"))
        {
        }

        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override { return new juce::GenericAudioProcessorEditor(*this); }
        juce::RangedAudioParameter* getBypassParameter() const override { return apvts.getParameter("Bypass"); }
        bool isBypassed() const noexcept { return bypass.load(std::memory_order_relaxed) >= 0.5f; }

        juce::AudioProcessorValueTreeState apvts;

    private:
        static Layout withBypass(Layout layout)
        {
            layout.add(std::make_unique<juce::AudioParameterBool>("Bypass", "Bypass", true));
            return layout;
        }

        const std::atomic<float>& bypass;
    };
}
