#pragma once

#include <JuceHeader.h>

namespace oxygen
{
    // The graph node owns the actual parameter and its APVTS. The rack and its
    // host therefore always read the same value, including during state restore.
    class RackParameter final : public juce::RangedAudioParameter,
                                private juce::AudioProcessorParameter::Listener
    {
    public:
        RackParameter(const juce::String& moduleID, juce::AudioProcessorGraph::Node::Ptr node,
                      juce::RangedAudioParameter& parameter)
            : RangedAudioParameter(juce::ParameterID(moduleID + "." + parameter.paramID, 1),
                                   node->getProcessor()->getName() + " " + parameter.name,
                                   juce::AudioProcessorParameterWithIDAttributes()
                                       .withLabel(parameter.getLabel())
                                       .withCategory(parameter.getCategory())
                                       .withMeta(parameter.isMetaParameter())
                                       .withAutomatable(parameter.isAutomatable())
                                       .withInverted(parameter.isOrientationInverted())),
              owner(std::move(node)), target(parameter)
        {
            target.addListener(this);
        }

        ~RackParameter() override { target.removeListener(this); }

        const juce::NormalisableRange<float>& getNormalisableRange() const override { return target.getNormalisableRange(); }
        float getValue() const override { return target.getValue(); }
        float getDefaultValue() const override { return target.getDefaultValue(); }
        bool isDiscrete() const override { return target.isDiscrete(); }
        bool isBoolean() const override { return target.isBoolean(); }
        int getNumSteps() const override { return target.getNumSteps(); }
        juce::String getText(float value, int length) const override { return target.getText(value, length); }
        float getValueForText(const juce::String& text) const override { return target.getValueForText(text); }
        juce::StringArray getAllValueStrings() const override { return target.getAllValueStrings(); }

        void setValue(float newValue) override
        {
            // Notify the module's APVTS and editor. The host wrapper sends its
            // own rack notification after setValue returns. Suppress only this
            // synchronous callback, so concurrent UI edits still reach the host.
            const juce::ScopedValueSetter<const RackParameter*> scopedWrite(hostWrite, this);
            target.setValueNotifyingHost(newValue);
        }

    private:
        void parameterValueChanged(int, float newValue) override
        {
            if (hostWrite != this)
                sendValueChangedMessageToListeners(newValue);
        }

        void parameterGestureChanged(int, bool starting) override
        {
            if (starting)
                beginChangeGesture();
            else
                endChangeGesture();
        }

        // Base AudioProcessor parameters outlive the graph member on teardown.
        juce::AudioProcessorGraph::Node::Ptr owner;
        juce::RangedAudioParameter& target;
        inline static thread_local const RackParameter* hostWrite = nullptr;
    };

    inline void addRackParameters(juce::AudioProcessor& rack, const juce::String& moduleID,
                                  const juce::AudioProcessorGraph::Node::Ptr& node)
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(moduleID, node->getProcessor()->getName(), " / ");
        for (auto* child : node->getProcessor()->getParameters())
        {
            if (auto* parameter = dynamic_cast<juce::RangedAudioParameter*>(child))
                group->addChild(std::make_unique<RackParameter>(moduleID, node, *parameter));
        }
        rack.addParameterGroup(std::move(group));
    }
}
