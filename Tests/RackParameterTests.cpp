#include "../Source/PluginProcessor.h"
#include "../Source/Modules/MaximizerModule.h"
#include <set>
#include <stdexcept>

namespace
{
    void require(bool value, const char* message)
    {
        if (!value)
            throw std::runtime_error(message);
    }

    juce::RangedAudioParameter& parameter(juce::AudioProcessor& rack, const juce::String& id)
    {
        for (auto* item : rack.getParameters())
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(item); ranged && ranged->paramID == id)
                return *ranged;
        throw std::runtime_error("Missing rack parameter " + id.toStdString());
    }

    struct Listener final : juce::AudioProcessorParameter::Listener
    {
        explicit Listener(juce::AudioProcessorParameter& p) : param(p) { param.addListener(this); }
        ~Listener() override { param.removeListener(this); }
        void parameterValueChanged(int, float value) override { ++changes; last = value; }
        void parameterGestureChanged(int, bool started) override { if (started) ++begins; else ++ends; }
        juce::AudioProcessorParameter& param;
        int changes = 0, begins = 0, ends = 0;
        float last = 0.0f;
    };
}

void runRackParameterTests()
{
    OxygenAudioProcessor rack;
    int childCount = 0;
    for (const auto& node : rack.getProcessorGraph().getNodes())
        childCount += node->getProcessor()->getParameters().size();
    require(rack.getParameters().size() == childCount, "Rack is missing module parameters");

    std::set<juce::String> ids;
    std::set<int> vstIds;
    for (auto* p : rack.getParameters())
    {
        const auto* withID = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        require(withID && ids.insert(withID->paramID).second, "Duplicate rack parameter ID");
        require(vstIds.insert(withID->paramID.hashCode() & 0x7fffffff).second, "Colliding VST3 parameter IDs");
    }

    auto& maximizer = dynamic_cast<oxygen::MaximizerModule&>(*rack.getModuleNodes().back()->getProcessor());
    auto& ceiling = parameter(rack, "maximizer.Ceiling");
    auto& child = *maximizer.apvts.getParameter("Ceiling");
    Listener host(ceiling);
    const auto initialWrite = ceiling.convertTo0to1(-2.5f);
    ceiling.setValue(initialWrite);
    require(host.changes == 0, "Host write echoed to the host");
    require(std::abs(maximizer.apvts.getRawParameterValue("Ceiling")->load() + 2.5f) < 0.001f,
            "Host automation did not reach the DSP value");
    ceiling.setValueNotifyingHost(ceiling.convertTo0to1(-1.5f));
    require(host.changes == 1, "Host wrapper received a duplicate value notification");

    child.beginChangeGesture();
    child.setValueNotifyingHost(child.convertTo0to1(-3.0f));
    child.endChangeGesture();
    require(host.changes == 2 && host.begins == 1 && host.ends == 1 && juce::approximatelyEqual(host.last, ceiling.getValue()),
            "Module editor gesture/value did not reach the host exactly once");

    auto& mode = parameter(rack, "maximizer.Mode");
    auto& innerMode = *maximizer.apvts.getParameter("Mode");
    require(mode.isDiscrete() && mode.getNumSteps() == innerMode.getNumSteps(), "Rack lost choice metadata");
    require(mode.getText(1.0f, 64) == innerMode.getText(1.0f, 64)
            && juce::approximatelyEqual(mode.getValueForText(innerMode.getText(1.0f, 64)),
                                        innerMode.getValueForText(innerMode.getText(1.0f, 64))),
            "Rack lost choice text conversion");
    require(parameter(rack, "maximizer.Bypass").isBoolean(), "Rack lost boolean metadata");

    const int automationIndex = ceiling.getParameterIndex();
    rack.moveModuleUp((int) rack.getModuleNodes().size() - 1);
    require(rack.getParameters()[automationIndex] == &ceiling
            && rack.getModuleNodes().back()->getProcessor()->getName() == "Gain", "Rack order changed the automation identity");
    juce::MemoryBlock saved;
    rack.getStateInformation(saved);
    OxygenAudioProcessor restored;
    restored.setStateInformation(saved.getData(), (int) saved.getSize());
    require(juce::approximatelyEqual(parameter(restored, "maximizer.Ceiling").getValue(), ceiling.getValue())
            && restored.getModuleNodes().back()->getProcessor()->getName() == "Gain",
            "Restoring module state lost a host parameter or rack order");
}
