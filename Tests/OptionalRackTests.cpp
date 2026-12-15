#include "../Source/PluginProcessor.h"
#include "../Source/Modules/OptionalModule.h"
#include <cmath>
#include <stdexcept>

namespace
{
    void require(bool pass, const char* message)
    {
        if (!pass) throw std::runtime_error(message);
    }

    double renderDelayedImpulse(OxygenAudioProcessor& rack, int expected)
    {
        constexpr int frames = 6000;
        rack.reset();
        juce::AudioBuffer<float> audio(2, frames);
        audio.clear();
        audio.setSample(0, 0, 0.5f);
        juce::MidiBuffer midi;
        for (int offset = 0; offset < frames; offset += 97)
        {
            juce::AudioBuffer<float> chunk(audio.getArrayOfWritePointers(), 2, offset, std::min(97, frames - offset));
            rack.processBlock(chunk, midi);
        }
        double peakError = 0.0;
        for (int n = 0; n < frames; ++n)
            peakError = std::max(peakError, std::abs((double) audio.getSample(0, n) - (n == expected ? 0.5 : 0.0)));
        return peakError;
    }

    void bypassCore(OxygenAudioProcessor& rack)
    {
        for (const auto& node : rack.getModuleNodes())
            node->getProcessor()->getBypassParameter()->setValueNotifyingHost(1.0f);
    }
}

// Pedalboard accepts a JUCE VST3PluginState envelope. The component payload
// below is the same state the production rack saves for a DAW session.
void exportOptionalModuleStates(const juce::File& directory)
{
    require(directory.createDirectory().wasOk(), "Cannot create output directory");
    OxygenAudioProcessor rack;
    bypassCore(rack);
    for (const auto& name : rack.getAvailableModules())
    {
        require(rack.insertModule(name), "Could not insert processor for measurement");
        juce::MemoryBlock payload, envelope;
        rack.getStateInformation(payload);
        juce::XmlElement xml("VST3PluginState");
        xml.createNewChildElement("IComponent")->addTextElement(payload.toBase64Encoding());
        juce::AudioProcessor::copyXmlToBinary(xml, envelope);
        require(directory.getChildFile(name + ".state").replaceWithData(envelope.getData(), envelope.getSize()),
                "Cannot write rack state");
        require(rack.removeModule(name), "Could not remove processor after exporting state");
    }
}

void runOptionalRackTests()
{
    OxygenAudioProcessor rack;
    bypassCore(rack);
    rack.setPlayConfigDetails(2, 2, 48000.0, 256);
    rack.prepareToPlay(48000.0, 256);
    const int oldLatency = rack.getLatencySamples();
    juce::MemoryBlock original;
    rack.getStateInformation(original);
    auto oldXml = juce::AudioProcessor::getXmlFromBinary(original.getData(), (int) original.getSize());
    oldXml->setAttribute("version", 2);
    auto* modules = oldXml->getChildByName("MODULE_STATES");
    while (modules->getNumChildElements() > 6)
        modules->removeChildElement(modules->getChildElement(6), true);
    juce::MemoryBlock legacy;
    juce::AudioProcessor::copyXmlToBinary(*oldXml, legacy);

    const auto names = rack.getAvailableModules();
    require(names.size() == 14 && rack.getModuleNodes().size() == 6, "Incorrect initial module catalogue");
    require(renderDelayedImpulse(rack, oldLatency) < 1.0e-6, "Factory bypass alignment");
    for (const auto& name : names)
    {
        require(rack.insertModule(name) && !rack.insertModule(name), "Duplicate or missing insertion");
        const auto active = rack.getModuleNodes();
        auto* module = active[4]->getProcessor();
        require(module->getName() == name && module->getBypassParameter()->getValue() < 0.5f,
                "Insert location or initial activation");
        const int latency = oldLatency + module->getLatencySamples();
        require(rack.getLatencySamples() == latency, "Inserted latency missing from host");
        module->getBypassParameter()->setValueNotifyingHost(1.0f);
        require(renderDelayedImpulse(rack, latency) < 1.0e-6, "Inserted bypass/PDC mismatch");
        rack.moveModuleUp(4);
        juce::MemoryBlock snapshot;
        rack.getStateInformation(snapshot);
        require(rack.removeModule(name) && !rack.removeModule(name), "Remove failed");
        require(rack.getLatencySamples() == oldLatency, "Removed module retained latency");
        rack.setStateInformation(snapshot.getData(), (int) snapshot.getSize());
        require(rack.getModuleNodes()[3]->getProcessor()->getName() == name && rack.getLatencySamples() == latency,
                "Restored rack order or latency differs");
        rack.setStateInformation(legacy.getData(), (int) legacy.getSize());
        require(rack.getModuleNodes().size() == 6 && rack.getLatencySamples() == oldLatency,
                "Loading six-module session retained optional processing");
    }
    require(rack.insertModule("Stem EQ") && rack.insertModule("Unlimiter")
            && rack.insertModule("Master Rebalance") && rack.insertModule("Exciter"), "Combined latent inserts");
    int combined = 0;
    for (const auto& node : rack.getModuleNodes())
    {
        auto* module = node->getProcessor();
        module->getBypassParameter()->setValueNotifyingHost(1.0f);
        combined += module->getLatencySamples();
    }
    require(combined > oldLatency && combined == rack.getLatencySamples(), "Combined rack PDC");
    require(renderDelayedImpulse(rack, combined) < 1.0e-6, "Combined bypass alignment");
    for (const auto& node : rack.getModuleNodes())
        require(rack.removeModule(node->getProcessor()->getName()), "Factory removal failed");
    require(rack.getLatencySamples() == 0 && renderDelayedImpulse(rack, 0) < 1.0e-6, "Empty rack changed audio");
    juce::MemoryBlock empty;
    rack.getStateInformation(empty);
    require(rack.insertModule("Gain") && rack.insertModule("Maximizer")
            && rack.getModuleNodes().back()->getProcessor()->getName() == "Maximizer", "Output order");
    rack.setStateInformation(empty.getData(), (int) empty.getSize());
    require(rack.getModuleNodes().empty() && rack.getAvailableModules().size() == 20, "Empty rack recall");
    require(!rack.removeModule("Maximizer") && !rack.insertModule("Unknown"), "Invalid topology edit accepted");
}
