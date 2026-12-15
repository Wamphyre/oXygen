#include "../Source/PluginProcessor.h"
#include "../Source/Modules/ModuleCatalogue.h"
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
void require(bool ok, const juce::String& message)
{
    if (!ok)
        throw std::runtime_error(message.toStdString());
}

bool near(float a, float b)
{
    return std::abs(a - b) < 1.0e-5f;
}

std::vector<float> testValues(const juce::RangedAudioParameter& parameter)
{
    if (parameter.isDiscrete())
    {
        const auto choices = parameter.getNumSteps();
        require(choices >= 2 && choices <= 128, "Invalid choice range: " + parameter.paramID);
        std::vector<float> steps((size_t) choices);
        for (int i = 0; i < choices; ++i)
            steps[(size_t) i] = (float) i / (float) (choices - 1);
        return steps;
    }
    return { 0.0f, 0.17f, 0.5f, 0.83f, 1.0f };
}

struct Listener final : juce::AudioProcessorParameter::Listener
{
    void parameterValueChanged(int, float v) override { value = v; ++writes; }
    void parameterGestureChanged(int, bool begin) override
    {
        if (begin) ++begins;
        else ++ends;
    }
    float value = 0.0f;
    int writes = 0, begins = 0, ends = 0;
};

void testParameterCatalogue()
{
    OxygenAudioProcessor rack;
    for (const auto& name : rack.getAvailableModules())
        require(rack.insertModule(name), "Missing rack insert: " + name);

    const auto allNodes = rack.getProcessorGraph().getNodes();
    const auto& root = rack.getParameters();
    int proxyIndex = 0, valuesChecked = 0;
    for (const auto& module : oxygen::moduleCatalogue)
    {
        // Module name and child IDs are compared as well as parameter types.
        auto shape = module.create();
        const auto actualNode = std::find_if(allNodes.begin(), allNodes.end(), [&](const auto& n)
        {
            return n->getProcessor()->getName() == shape->getName();
        });
        require(actualNode != allNodes.end(), "Unregistered module " + shape->getName());
        for (auto* p : (*actualNode)->getProcessor()->getParameters())
        {
            auto* child = dynamic_cast<juce::RangedAudioParameter*>(p);
            auto* proxy = dynamic_cast<juce::RangedAudioParameter*>(root[proxyIndex++]);
            require(child != nullptr && proxy != nullptr, "Missing ranged parameter");
            const auto fullName = juce::String(module.automationID) + "." + child->paramID;
            require(proxy->paramID == fullName && proxy->isBoolean() == child->isBoolean()
                    && proxy->isDiscrete() == child->isDiscrete() && proxy->getNumSteps() == child->getNumSteps()
                    && proxy->getLabel() == child->getLabel() && near(proxy->getDefaultValue(), child->getDefaultValue()),
                    "Metadata mismatch for " + fullName);

            Listener listener;
            proxy->addListener(&listener);
            for (float value : testValues(*child))
            {
                const auto snapped = child->convertTo0to1(child->convertFrom0to1(value));
                proxy->setValue(value); // The VST3 write must not echo the listener.
                require(near(proxy->getValue(), snapped) && near(child->getValue(), snapped)
                        && listener.writes == 0, "Host write failed for " + fullName);
                require(proxy->getText(snapped, 64) == child->getText(snapped, 64), "Value label mismatch for " + fullName);
                ++valuesChecked;
            }

            child->beginChangeGesture();
            child->setValueNotifyingHost(0.0f);
            child->endChangeGesture();
            proxy->removeListener(&listener);
            require(listener.begins == 1 && listener.ends == 1 && listener.writes == 1
                    && near(listener.value, 0.0f) && near(proxy->getValue(), 0.0f),
                    "Editor gesture failed for " + fullName);

            proxy->setValue(0.17f + 0.13f * (float) (proxyIndex % 6));
        }
    }
    require(proxyIndex == root.size(), "Host catalogue count changed");

    // Store controls of inserted as well as currently uninserted processors.
    require(rack.removeModule("Exciter"), "Could not remove Exciter");
    rack.moveModuleDown(1);
    juce::MemoryBlock state;
    rack.getStateInformation(state);
    OxygenAudioProcessor restored;
    restored.setStateInformation(state.getData(), (int) state.getSize());
    const auto& recalled = restored.getParameters();
    for (int i = 0; i < root.size(); ++i)
        require(near(root[i]->getValue(), recalled[i]->getValue()), "Project recall failed for " + root[i]->getName(100));
    const auto savedOrder = rack.getModuleNodes(), recalledOrder = restored.getModuleNodes();
    require(savedOrder.size() == recalledOrder.size(), "Project recall module count");
    for (size_t i = 0; i < savedOrder.size(); ++i)
        require(savedOrder[i]->getProcessor()->getName() == recalledOrder[i]->getProcessor()->getName(),
                "Project recall rack order");
    std::cout << proxyIndex << " rack parameters / " << valuesChecked << " values passed bidirectional control and recall\n";
}

juce::AudioBuffer<float> fixture(int channels, double rate, int frames)
{
    juce::AudioBuffer<float> input(channels, frames);
    for (int ch = 0; ch < channels; ++ch)
        for (int n = 0; n < frames; ++n)
        {
            const double t = (double) n / rate;
            const double phase = t * juce::MathConstants<double>::twoPi;
            const double sound = 0.35 * std::sin(phase * 63) + 0.18 * std::sin(phase * (997 + 49 * ch))
                               + 0.12 * std::sin(phase * 3079 + ch) + 0.08 * std::sin(phase * rate * 0.19);
            input.setSample(ch, n, (float) (n % 977 < 180 ? std::clamp(1.8 * sound, -0.65, 0.65) : sound));
        }
    return input;
}

void checkFinite(const juce::AudioBuffer<float>& buffer, const juce::String& context)
{
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const auto value = buffer.getSample(ch, i);
            if (!std::isfinite(value) || std::abs(value) > 1.0e5f)
                throw std::runtime_error(("Unstable audio: " + context).toStdString());
        }
}

void processBlocks(juce::AudioProcessor& processor, juce::AudioBuffer<float>& buffer, bool variable)
{
    constexpr std::array sizes { 1, 31, 73, 257, 127, 512 };
    size_t blockIndex = 0;
    juce::MidiBuffer midi;
    for (int start = 0; start < buffer.getNumSamples();)
    {
        const int count = std::min(variable ? sizes[blockIndex++ % sizes.size()] : 512, buffer.getNumSamples() - start);
        juce::AudioBuffer<float> block(buffer.getArrayOfWritePointers(), buffer.getNumChannels(), start, count);
        processor.processBlock(block, midi);
        start += count;
    }
}

void testModuleSignalRanges()
{
    int renders = 0, individualWrites = 0;
    for (const auto& definition : oxygen::moduleCatalogue)
    {
        auto module = definition.create();
        const auto description = module->getName();
        auto* bypass = module->getBypassParameter();
        require(bypass != nullptr, "Missing module bypass: " + description);
        bypass->setValueNotifyingHost(0.0f);
        for (const double rate : { 16000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 })
            for (const int channels : { 1, 2 })
            {
                module->setPlayConfigDetails(channels, channels, rate, 512);
                module->prepareToPlay(rate, 512);
                auto dry = fixture(channels, rate, juce::roundToInt(0.09 * rate));
                const auto context = description + " at " + juce::String((int) rate) + " Hz, "
                                     + juce::String(channels) + "ch";
                for (const float setting : { 0.0f, 0.57f, 1.0f })
                {
                    for (auto* parameter : module->getParameters())
                        if (parameter != bypass) parameter->setValueNotifyingHost(setting);

                    // Keep histories from the preceding setting to exercise automation.
                    auto output = dry;
                    processBlocks(*module, output, true);
                    checkFinite(output, context + " value " + juce::String(setting));
                    ++renders;
                }
                module->reset();
                juce::AudioBuffer<float> silence(channels, dry.getNumSamples());
                silence.clear();
                processBlocks(*module, silence, true);
                checkFinite(silence, context + " reset");
                for (int ch = 0; ch < channels; ++ch)
                    require(silence.getMagnitude(ch, 0, silence.getNumSamples()) < 1e-6f,
                            "Prior audio after reset: " + context);
                ++renders;

                bypass->setValueNotifyingHost(1.0f);
                module->prepareToPlay(rate, 512);
                const int latency = module->getLatencySamples();
                require(latency >= 0, "Invalid latency: " + context);
                const int frames = std::max(dry.getNumSamples(), latency + 1000);
                juce::AudioBuffer<float> impulse(channels, frames);
                impulse.clear();
                for (int ch = 0; ch < channels; ++ch) impulse.setSample(ch, 7, 0.25f);
                processBlocks(*module, impulse, true);
                for (int ch = 0; ch < channels; ++ch)
                    for (int i = 0; i < frames; ++i)
                        if (!near(impulse.getSample(ch, i), i == latency + 7 ? 0.25f : 0.0f))
                            throw std::runtime_error(("Bypass changed the signal or its latency: " + context).toStdString());
                bypass->setValueNotifyingHost(0.0f);
                ++renders;
            }
        // The wide sweep above combines settings at six sample rates. This
        // pass changes each individual control and includes every mode.
        constexpr double rate = 48000.0;
        module->setPlayConfigDetails(2, 2, rate, 512);
        module->prepareToPlay(rate, 512);
        for (auto* parameter : module->getParameters())
            if (parameter != bypass) parameter->setValueNotifyingHost(0.57f);
        const auto input = fixture(2, rate, 4096);
        auto output = input;
        // Compare two steady renders of the same signal, with identical
        // latency and reset histories, to detect an inert processing stage.
        auto renderSetting = [&](float value)
        {
            for (auto* parameter : module->getParameters())
                if (parameter != bypass) parameter->setValueNotifyingHost(value);
            module->prepareToPlay(rate, 512);
            auto audio = fixture(2, rate, 24000);
            processBlocks(*module, audio, true);
            return audio;
        };
        auto delta = renderSetting(0.35f);
        const auto other = renderSetting(0.57f);
        for (int ch = 0; ch < 2; ++ch)
            delta.addFrom(ch, 0, other, ch, 0, delta.getNumSamples(), -1.0f);
        require(delta.getMagnitude(12000, 12000) > 1.0e-4f, "No response to controls: " + description);
        for (auto* parameter : module->getParameters())
        {
            auto& range = dynamic_cast<juce::RangedAudioParameter&>(*parameter);
            for (float position : testValues(range))
            {
                range.setValueNotifyingHost(position);
                output.makeCopyOf(input, true);
                processBlocks(*module, output, true);
                checkFinite(output, description + "." + range.paramID + " value " + juce::String(position));
                ++individualWrites;
            }
            range.setValueNotifyingHost(parameter == bypass ? 0.0f : 0.57f);
        }
    }
    std::cout << individualWrites << " individual parameter changes rendered\n";
    std::cout << oxygen::moduleCatalogue.size() << " modules / " << renders
              << " render cases passed (rates, channels, automation and bypass)\n";
}

template <class Sample>
void testGlobalBypass(int channels, bool addLatency)
{
    OxygenAudioProcessor rack;
    if (addLatency)
    {
        require(rack.insertModule("Stem EQ") && rack.insertModule("Exciter"), "Latent inserts unavailable");
    }
    constexpr int blockSize = 127;
    rack.setPlayConfigDetails(channels, channels, 48000.0, blockSize);
    rack.prepareToPlay(48000.0, blockSize);
    const int latency = rack.getLatencySamples();
    require(latency > 0, "Expected rack latency");
    for (const auto& node : rack.getModuleNodes())
    {
        auto* processor = node->getProcessor();
        processor->getBypassParameter()->setValueNotifyingHost(1.0f);
        if (processor->getName() == "Gain")
        {
            processor->getParameters()[0]->setValueNotifyingHost(0.25f); // gain 0.5
            processor->getBypassParameter()->setValueNotifyingHost(0.0f);
        }
    }
    rack.reset();
    juce::MidiBuffer midi;
    juce::AudioBuffer<Sample> block(channels, latency + 777);
    for (int ch = 0; ch < channels; ++ch)
        std::fill_n(block.getWritePointer(ch), block.getNumSamples(), (Sample) 0.5);

    rack.processBlockBypassed(block, midi);
    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < block.getNumSamples(); ++i)
            require(juce::exactlyEqual(block.getSample(ch, i), i < latency ? (Sample) 0 : (Sample) 0.5),
                    "Global bypass is misaligned");

    for (int ch = 0; ch < channels; ++ch)
        std::fill_n(block.getWritePointer(ch), block.getNumSamples(), (Sample) 0.5);
    rack.processBlock(block, midi);
    for (int i = 0; i < latency; ++i)
        require(juce::exactlyEqual(block.getSample(0, i), (Sample) 0.5), "Gap returning from global bypass");
    require(std::abs(block.getSample(0, block.getNumSamples() - 1) - (Sample) 0.25) < 1e-6,
            "Global bypass did not resume the wet rack");

    for (int ch = 0; ch < channels; ++ch)
        std::fill_n(block.getWritePointer(ch), block.getNumSamples(), (Sample) 0.5);
    rack.processBlockBypassed(block, midi);
    for (int i = 0; i < block.getNumSamples(); ++i)
        require(juce::exactlyEqual(block.getSample(0, i), (Sample) 0.5), "Dry history lost when the host enabled bypass");

    rack.reset();
    block.clear();
    rack.processBlock(block, midi);
    require(block.getMagnitude(0, block.getNumSamples()) < (Sample) 1e-8, "Old audio after reset");
}
}

void runModuleQATests()
{
    testParameterCatalogue();
    testModuleSignalRanges();
    for (int channels : { 1, 2 })
        for (bool insert : { false, true })
        {
            testGlobalBypass<float>(channels, insert);
            testGlobalBypass<double>(channels, insert);
        }
    std::cout << "Global bypass, warm resume and reset passed for both precisions\n";
}
