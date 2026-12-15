#include <JuceHeader.h>
#include "../Source/PluginProcessor.h"
#include "../Source/AI/ReferenceAudio.h"
#include "../Source/GUI/MainComponent.h"
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace
{
void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}
void pump(int milliseconds = 20)
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil(milliseconds);
}
juce::AudioBuffer<float> makeAudio(int seconds = 3)
{
    juce::AudioBuffer<float> audio(2, seconds * 48000);
    for (int n = 0; n < audio.getNumSamples(); ++n)
    {
        const double phase = juce::MathConstants<double>::twoPi * n / 48000.0;
        audio.setSample(0, n, (float) (0.09 * std::sin(phase * 100.0) + 0.03 * std::sin(phase * 1300.0)));
        audio.setSample(1, n, (float) (0.08 * std::sin(phase * 100.0) + 0.04 * std::sin(phase * 2700.0)));
    }
    return audio;
}
void capture(OxygenAudioProcessor& processor, juce::AudioBuffer<float> audio)
{
    juce::MidiBuffer midi;
    for (int start = 0; start < audio.getNumSamples(); start += 512)
    {
        juce::AudioBuffer<float> block(audio.getArrayOfWritePointers(), 2, start,
            juce::jmin(512, audio.getNumSamples() - start));
        processor.processBlock(block, midi);
    }
}
juce::MemoryBlock state(OxygenAudioProcessor& processor)
{
    juce::MemoryBlock result;
    processor.getStateInformation(result);
    return result;
}
juce::AlertWindow* currentWindow()
{
    return dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
}
void waitForApply()
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 15000.0;
    while (juce::Time::getMillisecondCounterHiRes() < deadline)
    {
        if (auto* dialog = currentWindow(); dialog != nullptr && dialog->getButton("Apply") != nullptr)
            return;
        pump();
    }
    throw std::runtime_error("Apply confirmation did not appear after analysis");
}
void testWorkflow(bool reference)
{
    OxygenAudioProcessor processor;
    processor.setPlayConfigDetails(2, 2, 48000.0, 512);
    processor.prepareToPlay(48000.0, 512);
    MainComponent editor(processor);
    juce::TemporaryFile referenceFile(".wav");
    const auto audio = makeAudio();
    if (reference)
    {
        juce::WavAudioFormat format;
        std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(
            referenceFile.getFile().createOutputStream().release(), 48000.0, 2, 24, {}, 0));
        require(writer != nullptr && writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()), "Reference fixture write failed");
        writer.reset();
        editor.startReferenceListening(referenceFile.getFile());
        editor.cancelAssistantListening();
        pump(60);
        require(!processor.hasLoadedReferenceAudio() && currentWindow() == nullptr,
                "Cancelled file import published a recording or reopened listening");
        editor.startReferenceListening(referenceFile.getFile());
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
        while (currentWindow() && !currentWindow()->getButton("Analyze now")
               && juce::Time::getMillisecondCounterHiRes() < deadline) pump();
        require(currentWindow() && currentWindow()->getButton("Analyze now"), "Reference import did not reach listening");
    }
    else
        editor.startAssistantListening();
    require(currentWindow() && !currentWindow()->getButton("Analyze now")->isEnabled(), "Empty capture can be submitted");
    capture(processor, audio);
    editor.timerCallback();
    const auto before = state(processor);
    auto* listening = currentWindow();
    require(listening != nullptr, "Listening dialog missing");
    auto* option = listening->getComboBoxComponent(reference ? "referenceEqAmount" : "targetLufs");
    require(option != nullptr, "Assistant listening option missing");
    auto* intensity = listening->getComboBoxComponent("intensity");
    require(intensity && intensity->getNumItems() == 7 && intensity->getText() == "100%", "Intensity missing");
    intensity->setSelectedId(6, juce::dontSendNotification);
    if (reference)
        option->setSelectedId(3, juce::dontSendNotification);
    else
    {
        require(option->getSelectedId() == 1, "Master Assistant should open with Automatic selected");
        auto* style = listening->getComboBoxComponent("masterStyle");
        require(style && style->getSelectedId() == 1 && style->getNumItems() == 6, "Style selector missing");
        style->setSelectedId(4, juce::dontSendNotification);
    }
    auto* analyse = listening->getButton("Analyze now");
    require(analyse && analyse->isEnabled(), "Early analysis did not enable after capturing audio");
    analyse->triggerClick(); // Exercise the real button and its modal callbacks.
    require(currentWindow() == listening, "Listening dialog vanished before analysis completed");
    waitForApply();
    pump(80); // Deliver the old modal dismissal callback before clicking Apply.
    auto* confirmation = currentWindow();
    require(confirmation != nullptr && confirmation->getButton("Apply") != nullptr, "Stale dismissal cancelled the proposal");
    require(state(processor) == before, "Settings changed before Apply");
    confirmation->getButton("Apply")->triggerClick();
    pump(150);
    require(state(processor) != before, "Apply did not write the proposed module parameters");
    require(currentWindow() == nullptr, "Confirmation remains modal after Apply");
    std::cout << "PASS " << (reference ? "Reference Match" : "Master Assistant")
              << ": capture completion -> confirmation -> Apply changes parameters\n";
}
void testCancellationAndStaleCallbacks()
{
    OxygenAudioProcessor processor;
    processor.setPlayConfigDetails(2, 2, 48000.0, 512);
    processor.prepareToPlay(48000.0, 512);
    MainComponent editor(processor);
    editor.startAssistantListening();
    currentWindow()->exitModalState(0); // Queue the first session's user cancellation.
    editor.cancelAssistantListening();
    editor.startAssistantListening();
    auto* newWindow = currentWindow();
    pump(80);
    require(newWindow != nullptr && currentWindow() == newWindow, "Old cancellation dismissed a new session");
    capture(processor, makeAudio());
    const auto before = state(processor);
    editor.completeAssistantListening();
    currentWindow()->getButton("Cancel")->triggerClick();
    pump(250);
    require(currentWindow() == nullptr, "Analysis Cancel left a modal open");
    require(state(processor) == before, "Cancelled analysis applied settings");

    // Complete a second pass and dismiss its confirmation without applying.
    editor.startAssistantListening();
    capture(processor, makeAudio());
    editor.completeAssistantListening();
    waitForApply();
    currentWindow()->getButton("Cancel")->triggerClick();
    pump(150);
    require(state(processor) == before, "Confirmation Cancel changed settings");
    std::cout << "PASS cancellation during analysis/confirmation and stale modal callbacks\n";
}
void testEditorClose()
{
    OxygenAudioProcessor processor;
    processor.setPlayConfigDetails(2, 2, 48000.0, 512);
    processor.prepareToPlay(48000.0, 512);
    auto editor = std::make_unique<MainComponent>(processor);
    editor->startAssistantListening();
    capture(processor, makeAudio());
    editor->completeAssistantListening();
    editor.reset();
    pump(250);
    require(currentWindow() == nullptr, "Closing the editor left an analysis dialog open");
    editor = std::make_unique<MainComponent>(processor);
    editor->startAssistantListening();
    capture(processor, makeAudio());
    editor->completeAssistantListening();
    waitForApply();
    editor.reset();
    pump(150);
    require(currentWindow() == nullptr, "Closing the editor left an Apply dialog open");
    std::cout << "PASS editor close during analysis and confirmation\n";
}
}

namespace
{
    juce::Component* findControl(juce::Component& parent, const juce::String& id)
    {
        if (parent.getComponentID() == id)
            return &parent;
        for (auto* child : parent.getChildren())
            if (auto* result = findControl(*child, id))
                return result;
        return nullptr;
    }

    void testEditorScale()
    {
        OxygenAudioProcessor processor;
        std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
        auto* menu = dynamic_cast<juce::ComboBox*>(findControl(*editor, "uiScale"));
        require(menu && menu->getSelectedId() == 100 && menu->getNumItems() == 5, "Scale picker missing");
        auto* main = menu->findParentComponentOfClass<MainComponent>();
        require(main != nullptr, "Scale selector outside main panel");
        auto* ab = dynamic_cast<juce::ComboBox*>(findControl(*editor, "matchedMonitor"));
        require(ab && ab->getSelectedId() == 1, "Missing A/B menu");
        ab->setSelectedId(2, juce::sendNotificationSync);
        require(processor.monitor.mode.load() == oxygen::dsp::MatchedMonitor::original, "A/B selection");
        const auto initial = state(processor);
        for (int percent : { 100, 125, 150, 175, 200 })
        {
            menu->setSelectedId(percent, juce::sendNotificationSync);
            editor->setSize(915, 650);
            const auto bounds = editor->getLocalArea(menu, menu->getLocalBounds());
            require(bounds.getHeight() == 32 * percent / 100, "Scale did not resize controls");
            require(main->getBoundsInParent().getWidth() >= 900 * percent / 100, "Panel too narrow");
        }
        const auto saved = state(processor);
        processor.setStateInformation(initial.getData(), (int) initial.getSize());
        pump(300);
        require(menu->getSelectedId() == 100, "Open editor ignored session scale");
        editor.reset();
        require(processor.monitor.mode.load() == oxygen::dsp::MatchedMonitor::off, "A/B left on after close");
        processor.setStateInformation(saved.getData(), (int) saved.getSize());
        editor.reset(processor.createEditor());
        menu = dynamic_cast<juce::ComboBox*>(findControl(*editor, "uiScale"));
        require(menu && menu->getSelectedId() == 200, "Scale lost on reopen");
    }

    void testModuleMenu()
    {
        OxygenAudioProcessor processor;
        MainComponent editor(processor);
        auto* menu = dynamic_cast<juce::ComboBox*>(findControl(editor, "optionalModuleMenu"));
        require(menu && menu->getNumItems() == 14, "Module picker missing");
        require(findControl(editor, "bypass-Gain") != nullptr, "Gain stage has no rack controls");
        for (const auto& name : processor.getAvailableModules())
        {
            const auto names = processor.getAvailableModules();
            const int index = names.indexOf(name);
            require(index >= 0 && menu->getItemText(index) == name, "Named processor missing in picker");
            menu->setSelectedItemIndex(index, juce::sendNotificationSync);
            pump(70);
            require(processor.getModuleNodes().size() == 7, "Module picker did not insert processor");
            auto* bypass = dynamic_cast<juce::TextButton*>(findControl(editor, "bypass-" + name));
            require(bypass != nullptr && !bypass->getToggleState(), "Inserted module bypass control missing");
            bypass->triggerClick();
            pump(50);
            const auto nodes = processor.getModuleNodes();
            const auto inserted = std::find_if(nodes.begin(), nodes.end(), [&](const auto& node)
            {
                return node->getProcessor()->getName() == name;
            });
            require(inserted != nodes.end() && (*inserted)->getProcessor()->getBypassParameter()->getValue() > 0.5f,
                    "Rack bypass button did not reach processor");
            (*inserted)->getProcessor()->getBypassParameter()->setValueNotifyingHost(0.0f);
            pump(40);
            require(!bypass->getToggleState(), "Automation did not refresh rack bypass button");
            auto* remove = dynamic_cast<juce::TextButton*>(findControl(editor, "remove-" + name));
            require(remove != nullptr, "Inserted processor editor missing");
            remove->triggerClick();
            pump(150);
            require(processor.getModuleNodes().size() == 6 && menu->getNumItems() == 14,
                    "Remove did not return processor to picker");
        }
        for (const auto& node : processor.getModuleNodes())
        {
            auto* remove = dynamic_cast<juce::TextButton*>(findControl(editor, "remove-" + node->getProcessor()->getName()));
            require(remove != nullptr, "Factory remove button missing");
            remove->triggerClick();
            pump(150);
        }
        require(processor.getModuleNodes().empty() && menu->getNumItems() == 20, "Cannot clear rack via UI");
    }
}

void runAssistantWorkflowTests()
{
    testEditorScale();
    testModuleMenu();
    testWorkflow(false);
    testWorkflow(true);
    testCancellationAndStaleCallbacks();
    testEditorClose();
}

void testRackWorkerRestart()
{
    OxygenAudioProcessor processor;
    float lowestRms = 1.0f;
    std::thread worker([&]
    {
        for (int pass = 0; pass < 4; ++pass)
        {
            constexpr int frames = 2048;
            processor.setPlayConfigDetails(2, 2, 48000.0, 256);
            processor.prepareToPlay(48000.0, 256);
            juce::MidiBuffer midi;
            auto exercise = [&](auto sample)
            {
                juce::AudioBuffer<decltype(sample)> block(2, frames);
                for (int ch = 0; ch < 2; ++ch)
                    for (int n = 0; n < frames; ++n)
                        block.setSample(ch, n, (decltype(sample)) (0.1 * std::sin(n * 0.13)));
                processor.processBlock(block, midi);
                const int start = processor.getLatencySamples();
                if (start <= 0 || start >= frames - 512)
                    lowestRms = 0.0f;
                else
                    lowestRms = std::min(lowestRms, (float) block.getRMSLevel(0, start, 512));
            };
            if (pass % 2 == 0) exercise(0.0f);
            else exercise(0.0);
            processor.releaseResources();
        }
    });
    worker.join(); // No GUI dispatch between prepare and the first callback.
    require(lowestRms > 0.02f, "Rack dropped the first audio after a host-worker restart");
}

void testLegacyRackState()
{
    OxygenAudioProcessor processor;
    processor.setPlayConfigDetails(1, 1, 48000.0, 256);
    processor.prepareToPlay(48000.0, 256);
    for (auto& node : processor.getModuleNodes())
        require(node->getProcessor()->getMainBusNumInputChannels() == 1, "Mono host connected to a stereo module");
    const auto original = state(processor);
    auto xml = processor.getXmlFromBinary(original.getData(), (int) original.getSize());
    auto root = juce::ValueTree::fromXml(*xml);
    const auto modules = root.getChildWithName("MODULE_STATES");
    for (auto module : modules)
    {
        const auto name = module["name"].toString();
        if (name == "Maximizer") module.removeProperty("SoftClip", nullptr);
        if (name == "Dynamic EQ") module.removeProperty("Response", nullptr);
        if (name == "Stereo Imager") module.removeProperty("WidthMode", nullptr);
    }
    juce::MemoryBlock oldState;
    processor.copyXmlToBinary(*root.createXml(), oldState);
    processor.setStateInformation(oldState.getData(), (int) oldState.getSize());
    const auto restored = state(processor);
    xml = processor.getXmlFromBinary(restored.getData(), (int) restored.getSize());
    const auto restoredModules = juce::ValueTree::fromXml(*xml).getChildWithName("MODULE_STATES");
    const auto read = [&](const char* module, const char* parameter)
    {
        return (float) restoredModules.getChildWithProperty("name", module).getProperty(parameter, -1.0f);
    };
    require(read("Maximizer", "SoftClip") > 0.999f, "Legacy Maximizer lost its soft clip setting");
    require(read("Dynamic EQ", "Response") > 0.999f, "Legacy Dynamic EQ lost its response mode");
    require(std::abs(read("Stereo Imager", "WidthMode")) < 0.001f, "Legacy Imager lost its protected width curve");
    processor.setStateInformation(original.getData(), (int) original.getSize());
    require(state(processor) == original, "New rack parameters did not round-trip");
}

void runCaptureAndReferenceTests()
{
    constexpr int rate = 16000;
    OxygenAudioProcessor processor;
    processor.setPlayConfigDetails(2, 2, rate, 512);
    processor.prepareToPlay(rate, 512);
    for (const auto& module : processor.getModuleNodes())
        module->getProcessor()->getBypassParameter()->setValueNotifyingHost(1.0f);
    juce::MidiBuffer midi;
    juce::AudioBuffer<double> block(2, 512);
    block.clear();
    processor.processBlock(block, midi);
    require(processor.getAssistantCaptureSeconds() == 0, "Leading silence started capture");
    block.clear();
    block.setSample(1, 511, 0.5);
    processor.processBlock(block, midi);
    require(processor.hasAssistantCapturedSignal()
            && std::abs(processor.getAssistantCaptureSeconds() - 512.0 / rate) < 1e-9,
            "Right-channel onset or capture clock incorrect");
    // Advance exactly to the sample where the sole above-threshold value leaves the ring.
    juce::AudioBuffer<float> silence(2, 60 * rate - 1);
    silence.clear();
    processor.processBlock(silence, midi);
    require(processor.hasAssistantCapturedSignal(), "Signal expired too soon");
    juce::AudioBuffer<float> last(2, 1);
    last.clear();
    processor.processBlock(last, midi);
    require(!processor.hasAssistantCapturedSignal() && processor.getAssistantCaptureSeconds() == 0.0,
            "Expired signal still enabled analysis");

    juce::AudioBuffer<float> recording(1, 61 * rate + rate / 10);
    float* samples = recording.getWritePointer(0);
    std::fill_n(samples, recording.getNumSamples(), 0.02f);
    std::fill_n(samples, rate, 0.4f);
    std::fill_n(samples + 60 * rate, rate, 0.32f);
    std::fill_n(samples + 61 * rate, rate / 10, 0.55f);
    juce::TemporaryFile file(".wav");
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(
        file.getFile().createOutputStream().release(), rate, 1, 24, {}, 0));
    require(writer && writer->writeFromAudioSampleBuffer(recording, 0, recording.getNumSamples()),
            "Could not write reference selection fixture");
    writer.reset();
    juce::AudioBuffer<float> excerpt;
    juce::String error;
    double sampleRate = 0.0;
    require(oxygen::readReferenceExcerpt(file.getFile(), excerpt, sampleRate, error)
            && excerpt.getNumSamples() == rate * 60 && std::abs(excerpt.getSample(0, 0) - 0.4f) < 1e-5f,
            "A loud partial second displaced the highest-energy 60 s excerpt");
    int checks = 0;
    require(!oxygen::readReferenceExcerpt(file.getFile(), excerpt, sampleRate, error, [&] { return ++checks == 3; }),
            "Reference decoding ignored cancellation");
    std::cout << "PASS sample-clock capture, expired signal, partial reference tail and scan cancellation\n";
}

void runAssistantCancellationTests()
{
    const auto audio = makeAudio();
    oxygen::InferenceEngine engine;
    int checkpoints = 0;
    engine.predict(audio, 48000.0, {}, [&] { ++checkpoints; return false; });
    require(checkpoints > 20, "Missing analysis cancellation checkpoints");
    for (int stopAt : { 1, checkpoints / 4, checkpoints / 2, checkpoints * 3 / 4, checkpoints - 2 })
    {
        int count = 0;
        bool cancelled = false;
        try { engine.predict(audio, 48000.0, {}, [&] { return ++count >= stopAt; }); }
        catch (const oxygen::AnalysisCancelled&) { cancelled = true; }
        require(cancelled, "Analysis ignored cancellation");
    }
    bool referenceCancelled = false;
    int count = 0;
    try { engine.matchReference(audio, 48000.0, audio, 48000.0, [&] { return ++count > 100; }); }
    catch (const oxygen::AnalysisCancelled&) { referenceCancelled = true; }
    require(referenceCancelled, "Reference matching ignored cancellation");

    auto processor = std::make_unique<OxygenAudioProcessor>();
    processor->setPlayConfigDetails(2, 2, 48000.0, 512);
    processor->prepareToPlay(48000.0, 512);
    capture(*processor, makeAudio(8));
    auto callbackCalled = std::make_shared<std::atomic<bool>>(false);
    processor->createAssistantSuggestionAsync(false, [callbackCalled](bool, oxygen::MasteringParameters, juce::String)
    {
        callbackCalled->store(true);
    });
    juce::Thread::sleep(30); // Let the worker enter analysis before teardown.
    const auto start = std::chrono::steady_clock::now();
    processor.reset();
    const double milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    require(milliseconds < 1000.0, "Processor shutdown waited for the full analysis");
    require(!callbackCalled->load(), "Cancelled processor delivered a result");
    std::cout << "PASS cancellation throughout analysis; active processor shutdown: " << milliseconds << " ms\n";
}
