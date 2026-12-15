#include "AI/MasteringParameterApplier.h"
#include "AI/ReferenceAudio.h"
#include "Modules/ModuleCatalogue.h"
#include "Modules/ExciterModule.h"
#include "Modules/MasterRebalanceModule.h"
#include "Modules/OptionalModule.h"
#include "Modules/SpectralModules.h"
#include "Modules/VintageModules.h"
#include "Modules/StemEqModule.h"
#include "Modules/UnlimiterModule.h"
#include "RackParameter.h"
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Modules/GainModule.h"
#include "Modules/EqualizerModule.h"
#include "Modules/DynamicEqModule.h"
#include "Modules/MultibandCompressorModule.h"
#include "Modules/MaximizerModule.h"
#include "Modules/StereoImagerModule.h"
#include <algorithm>
#include <type_traits>
#include <cmath>
#include <limits>

namespace
{
    constexpr auto pluginStateType = "OXYGEN_STATE";
    constexpr auto moduleOrderStateType = "MODULE_ORDER";
    constexpr auto moduleStatesType = "MODULE_STATES";
    constexpr auto moduleStateType = "MODULE";

    void storeParameters(juce::ValueTree& moduleState, juce::AudioProcessor& processor)
    {
        for (auto* parameter : processor.getParameters())
        {
            if (auto* parameterWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
                moduleState.setProperty(parameterWithId->paramID, parameterWithId->getValue(), nullptr);
        }
    }

    void restoreParameters(const juce::ValueTree& moduleState, juce::AudioProcessor& processor)
    {
        for (auto* parameter : processor.getParameters())
        {
            if (auto* parameterWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
            {
                // Pre-control Maximizer sessions always used the full soft clip stage.
                const bool legacyClip = parameterWithId->paramID == "SoftClip"
                                     && dynamic_cast<oxygen::MaximizerModule*>(&processor) != nullptr;
                const bool classicDynamicEq = parameterWithId->paramID == "Response"
                                           && dynamic_cast<oxygen::DynamicEqModule*>(&processor) != nullptr;
                const float fallback = (legacyClip || classicDynamicEq) ? 1.0f : parameterWithId->getDefaultValue();
                parameterWithId->setValueNotifyingHost((float) moduleState.getProperty(parameterWithId->paramID, fallback));
            }
        }
    }

    float getChannelMagnitude(const juce::AudioBuffer<float>& buffer, int channel)
    {
        if (channel < 0 || channel >= buffer.getNumChannels() || buffer.getNumSamples() == 0)
            return 0.0f;

        return buffer.getMagnitude(channel, 0, buffer.getNumSamples());
    }

    float getChannelMagnitude(const juce::AudioBuffer<double>& buffer, int channel)
    {
        if (channel < 0 || channel >= buffer.getNumChannels() || buffer.getNumSamples() == 0)
            return 0.0f;

        return (float) buffer.getMagnitude(channel, 0, buffer.getNumSamples());
    }

    template <typename SampleType>
    void writeAssistantHistory(juce::AudioBuffer<float>& history, juce::SpinLock& lock,
                               int& writePosition, int& validFrames, int& signalFramesLeft,
                               const juce::AudioBuffer<SampleType>& input, float peak, float gate)
    {
        const juce::SpinLock::ScopedTryLockType guard(lock);
        const int frames = input.getNumSamples();
        if (!guard.isLocked() || frames == 0 || input.getNumChannels() == 0)
            return;
        const int capacity = history.getNumSamples();
        if (capacity == 0)
            return;

        const auto* left = input.getReadPointer(0);
        const auto* right = input.getReadPointer(juce::jmin(1, input.getNumChannels() - 1));
        const auto audible = [&](int n) { return std::abs(left[n]) >= gate || std::abs(right[n]) >= gate; };
        // Retain the complete first audible callback, including its quiet
        // attack, so a captured excerpt keeps its original loudness-window alignment.
        const int first = juce::jmax(0, frames - capacity);
        signalFramesLeft = juce::jmax(0, signalFramesLeft - (frames - first));
        if (peak >= gate)
        {
            int last = frames - 1;
            while (last >= first && !audible(last)) --last;
            if (last >= first)
                signalFramesLeft = capacity - (frames - 1 - last);
        }
        if (signalFramesLeft == 0)
        {
            // No above-gate sample remains anywhere in the rolling window.
            validFrames = writePosition = 0;
            return;
        }

        const int count = frames - first;
        const int head = juce::jmin(count, capacity - writePosition);
        for (int ch = 0; ch < history.getNumChannels(); ++ch)
        {
            const auto* src = (ch == 0 ? left : right) + first;
            auto* dest = history.getWritePointer(ch);
            std::copy_n(src, head, dest + writePosition);
            std::copy_n(src + head, count - head, dest);
        }
        writePosition = (writePosition + count) % capacity;
        validFrames = juce::jmin(capacity, validFrames + count);
    }


}

using namespace oxygen;

OxygenAudioProcessor::OxygenAudioProcessor()
#ifndef JucePlugin_PreferredChannelConfigurations
     : AudioProcessor (BusesProperties()
                     .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                     .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                       ),
       mainProcessorGraph(std::make_unique<juce::AudioProcessorGraph>()),
       inferenceEngine(std::make_unique<oxygen::InferenceEngine>())
#endif
{
    initialiseGraph();
}

OxygenAudioProcessor::~OxygenAudioProcessor()
{
    cancelPendingUpdate();
    cancelAssistantAnalysis();
    assistantJobs.removeAllJobs(true, -1);
}

const juce::String OxygenAudioProcessor::getName() const
{
    return JucePlugin_Name;
}

bool OxygenAudioProcessor::acceptsMidi() const
{
   #if JucePlugin_WantsMidiInput
    return true;
   #else
    return false;
   #endif
}

bool OxygenAudioProcessor::producesMidi() const
{
   #if JucePlugin_ProducesMidiOutput
    return true;
   #else
    return false;
   #endif
}

bool OxygenAudioProcessor::isMidiEffect() const
{
   #if JucePlugin_IsMidiEffect
    return true;
   #else
    return false;
   #endif
}

double OxygenAudioProcessor::getTailLengthSeconds() const
{
    return rackTailSeconds.load(std::memory_order_relaxed);
}

int OxygenAudioProcessor::getNumPrograms()
{
    return 1;   // NB: some hosts don't cope very well if you tell them there are 0 programs,
                // so this should be at least 1, even if you're not really implementing programs.
}

int OxygenAudioProcessor::getCurrentProgram()
{
    return 0;
}

void OxygenAudioProcessor::setCurrentProgram (int index)
{
}

const juce::String OxygenAudioProcessor::getProgramName (int index)
{
    return {};
}

void OxygenAudioProcessor::changeProgramName (int index, const juce::String& newName)
{
}

void OxygenAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    // Render the serial rack directly. Graph topology publication in JUCE is
    // asynchronous on a host worker, even when prepareToPlay is called synchronously.
    const juce::ScopedLock topologyGuard(topologyLock);
    const auto layout = getBusesLayout();
    const int channels = getMainBusNumInputChannels();
    const int blockSize = juce::jmax(1, samplesPerBlock);
    mainProcessorGraph->setPlayConfigDetails(channels, channels, sampleRate, blockSize);
    rackScratch.setSize(channels, blockSize);
    int maximumLatency = 0;
    for (const auto& node : registeredNodes)
    {
        auto* module = node->getProcessor();
        module->setBusesLayout(layout);
        module->setRateAndBufferSizeDetails(sampleRate, blockSize);
        module->setNonRealtime(isNonRealtime());
        module->prepareToPlay(sampleRate, blockSize);
        maximumLatency += module->getLatencySamples();
    }
    dryHistory.setSize(channels, juce::nextPowerOfTwo(maximumLatency + 1));
    dryHistory.clear();
    bypassScratch.setSize(channels, blockSize);
    dryPosition = restartSamples = 0;
    hostWasBypassed = false;
    monitor.prepare(sampleRate);
    hostWet.reset(sampleRate, 0.005);
    hostWet.setCurrentAndTargetValue(1.0);
    rackPrepared = true;

    {
        const juce::SpinLock::ScopedLockType historyLock(assistantHistoryLock);
        assistantHistorySampleRate = sampleRate;
        assistantHistoryChannels = juce::jlimit(1, 2, getMainBusNumInputChannels());
        assistantHistoryCapacity = juce::jmax(4096, juce::roundToInt(assistantHistorySampleRate * assistantAnalysisWindowSeconds));
        assistantHistoryBuffer.setSize(assistantHistoryChannels, assistantHistoryCapacity);
        assistantHistoryBuffer.clear();
        assistantHistoryWritePosition = 0;
        assistantHistoryNumValidSamples = 0;
        assistantSignalFramesLeft = 0;
    }

    inputAudioBufferQueue.clear();
    outputAudioBufferQueue.clear();
    
    updateGraphConnections();
    renderOrder = requestedOrder;
}

void OxygenAudioProcessor::releaseResources()
{
    const juce::ScopedLock lock(topologyLock);
    rackPrepared = false;
    for (const auto& node : registeredNodes)
        node->getProcessor()->releaseResources();
}

void OxygenAudioProcessor::reset()
{
    resetRackHistory();
    monitor.reset();
    dryHistory.clear();
    dryPosition = restartSamples = 0;
    hostWasBypassed = false;
    hostWet.setCurrentAndTargetValue(1.0);
}

void OxygenAudioProcessor::resetRackHistory()
{
    for (auto* module : renderOrder)
        if (module != nullptr)
            module->reset();
}

void OxygenAudioProcessor::setNonRealtime(bool offline) noexcept
{
    AudioProcessor::setNonRealtime(offline);
    if (mainProcessorGraph)
        mainProcessorGraph->setNonRealtime(offline);
}

void OxygenAudioProcessor::refreshRenderOrder()
{
    {
        const juce::SpinLock::ScopedTryLockType lock(orderLock);
        if (!lock.isLocked() || requestedOrder.revision == renderOrder.revision)
            return;
        std::swap(previousRenderOrder, renderOrder);
        renderOrder.count = requestedOrder.count;
        renderOrder.revision = requestedOrder.revision;
        renderOrder.latency = requestedOrder.latency;
        std::copy_n(requestedOrder.nodes.begin(), renderOrder.count, renderOrder.nodes.begin());
    }
    // A pure reorder keeps the DSP histories. Reset newly inserted processors
    // here so the UI never mutates the state of an in-flight audio callback.
    for (auto* module : renderOrder)
        if (std::find(previousRenderOrder.begin(), previousRenderOrder.end(), module) == previousRenderOrder.end())
            module->reset();
}

void OxygenAudioProcessor::processRack(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    for (auto* module : renderOrder)
        module->processBlock(buffer, midi);
}

bool OxygenAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
  #if JucePlugin_IsMidiEffect
    juce::ignoreUnused (layouts);
    return true;
  #else
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
     && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

   #if ! JucePlugin_IsSynth
    if (layouts.getMainOutputChannelSet() != layouts.getMainInputChannelSet())
        return false;
   #endif

    return true;
  #endif
}

template <typename Sample>
void OxygenAudioProcessor::advanceDryHistory(const juce::AudioBuffer<Sample>& input, bool renderDry)
{
    const int historySize = dryHistory.getNumSamples();
    const int mask = historySize - 1;
    const int frames = input.getNumSamples();
    for (int ch = 0; ch < input.getNumChannels(); ++ch)
    {
        auto* history = dryHistory.getWritePointer(ch);
        const auto* source = input.getReadPointer(ch);
        if (renderDry && renderOrder.latency > 0)
        {
            auto* delayed = bypassScratch.getWritePointer(ch);
            int write = dryPosition;
            int read = (dryPosition - renderOrder.latency) & mask;
            for (int n = 0; n < frames; ++n)
            {
                delayed[n] = history[read];
                history[write] = source[n];
                read = (read + 1) & mask;
                write = (write + 1) & mask;
            }
        }
        else
        {
            if (renderDry)
                std::copy_n(source, frames, bypassScratch.getWritePointer(ch));
            for (int offset = 0, write = dryPosition; offset < frames; write = 0)
            {
                const int count = std::min(frames - offset, historySize - write);
                std::copy_n(source + offset, count, history + write);
                offset += count;
            }
        }
    }
    dryPosition = (dryPosition + frames) & mask;
}

template <typename Sample>
void OxygenAudioProcessor::processAudio(juce::AudioBuffer<Sample>& buffer, juce::MidiBuffer& midi, bool bypassed)
{
    juce::ScopedNoDenormals noDenormals;
    const int channels = buffer.getNumChannels();
    const int frames = buffer.getNumSamples();
    const int blockSize = rackScratch.getNumSamples();
    if (channels == 0 || frames == 0 || blockSize == 0)
        return;

    for (int ch = getTotalNumInputChannels(); ch < channels; ++ch)
        buffer.clear(ch, 0, frames);

    const float inL = getChannelMagnitude(buffer, 0);
    const float inR = channels > 1 ? getChannelMagnitude(buffer, 1) : inL;
    inputLevelL.store(inL);
    inputLevelR.store(inR);
    writeAssistantHistory(assistantHistoryBuffer, assistantHistoryLock, assistantHistoryWritePosition,
                          assistantHistoryNumValidSamples, assistantSignalFramesLeft, buffer,
                          juce::jmax(inL, inR), assistantCaptureGate);
    inputAudioBufferQueue.push(buffer);

    refreshRenderOrder();
    const bool audition = !bypassed && !isNonRealtime() && monitor.active();
    if (bypassed)
    {
        hostWasBypassed = true;
        hostWet.setCurrentAndTargetValue(0.0);
    }
    else if (hostWasBypassed)
    {
        // Keep the aligned dry signal during lookahead warm-up. Starting the
        // rack with clean histories also prevents replay after transport seeks.
        resetRackHistory();
        restartSamples = renderOrder.latency;
        hostWet.setTargetValue(1.0);
        hostWasBypassed = false;
    }

    for (int offset = 0; offset < frames;)
    {
        const int count = std::min(blockSize, frames - offset);
        juce::AudioBuffer<Sample> chunk(buffer.getArrayOfWritePointers(), channels, offset, count);
        const bool useDry = bypassed || restartSamples > 0 || hostWet.isSmoothing();
        advanceDryHistory(chunk, useDry || audition);
        if (renderOrder.count == 0)
        {
            // Preserve the host's full precision even for double samples.
            offset += count;
            continue;
        }
        if (!bypassed)
        {
            if constexpr (std::is_same_v<Sample, float>)
                processRack(chunk, midi);
            else
            {
                // The modules use float DSP. Convert once in each direction.
                juce::AudioBuffer<float> working(rackScratch.getArrayOfWritePointers(), channels, count);
                for (int ch = 0; ch < channels; ++ch)
                    std::copy_n(chunk.getReadPointer(ch), count, working.getWritePointer(ch));
                processRack(working, midi);
                for (int ch = 0; ch < channels; ++ch)
                    std::copy_n(working.getReadPointer(ch), count, chunk.getWritePointer(ch));
            }
        }

        if (bypassed)
        {
            for (int ch = 0; ch < channels; ++ch)
                std::copy_n(bypassScratch.getReadPointer(ch), count, chunk.getWritePointer(ch));
        }
        else if (useDry)
        {
            auto* const* wet = chunk.getArrayOfWritePointers();
            const auto* const* dry = bypassScratch.getArrayOfReadPointers();
            for (int n = 0; n < count; ++n)
            {
                if (restartSamples > 0)
                {
                    --restartSamples;
                    for (int ch = 0; ch < channels; ++ch) wet[ch][n] = (Sample) dry[ch][n];
                }
                else
                {
                    const double mix = hostWet.getNextValue();
                    for (int ch = 0; ch < channels; ++ch)
                        wet[ch][n] = (Sample) (dry[ch][n] + mix * (wet[ch][n] - dry[ch][n]));
                }
            }
        }
        if (audition)
            monitor.process(chunk, bypassScratch);
        offset += count;
    }

    const float outL = getChannelMagnitude(buffer, 0);
    outputLevelL.store(outL);
    outputLevelR.store(channels > 1 ? getChannelMagnitude(buffer, 1) : outL);
    outputAudioBufferQueue.push(buffer);
}

void OxygenAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    processAudio(buffer, midi, false);
}

void OxygenAudioProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midi)
{
    processAudio(buffer, midi, false);
}

void OxygenAudioProcessor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    processAudio(buffer, midi, true);
}

void OxygenAudioProcessor::processBlockBypassed(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midi)
{
    processAudio(buffer, midi, true);
}

void OxygenAudioProcessor::initialiseGraph()
{
    mainProcessorGraph->clear();
    moduleNodes.clear();
    
    // Create AudioGraphIOProcessors for input and output
    audioInputNode  = mainProcessorGraph->addNode(std::make_unique<juce::AudioProcessorGraph::AudioGraphIOProcessor>(juce::AudioProcessorGraph::AudioGraphIOProcessor::audioInputNode));
    audioOutputNode = mainProcessorGraph->addNode(std::make_unique<juce::AudioProcessorGraph::AudioGraphIOProcessor>(juce::AudioProcessorGraph::AudioGraphIOProcessor::audioOutputNode));
    
    registeredNodes.clear();
    for (const auto& definition : oxygen::moduleCatalogue)
    {
        auto node = mainProcessorGraph->addNode(definition.create());
        if (registeredNodes.size() < oxygen::coreModuleCount)
            moduleNodes.push_back(node);
        registeredNodes.push_back(node);
        oxygen::addRackParameters(*this, definition.automationID, node);
    }

    // Size every order snapshot once. UI edits publish only the active prefix
    // and copying it on the audio thread never grows a container.
    for (auto* order : { &requestedOrder, &renderOrder, &previousRenderOrder })
        order->nodes.resize(registeredNodes.size());
    updateGraphConnections();
    notifyGraphChanged();
}

void OxygenAudioProcessor::updateGraphConnections()
{
    int latency = 0;
    double tail = 0.0;
    for (const auto& node : moduleNodes)
    {
        latency += node->getProcessor()->getLatencySamples();
        tail += node->getProcessor()->getTailLengthSeconds();
    }
    {
        const juce::SpinLock::ScopedLockType lock(orderLock);
        requestedOrder.count = moduleNodes.size();
        std::transform(moduleNodes.begin(), moduleNodes.end(), requestedOrder.nodes.begin(),
                       [](const auto& node) { return node->getProcessor(); });
        requestedOrder.latency = latency;
        ++requestedOrder.revision;
    }
    rackTailSeconds.store(tail, std::memory_order_relaxed);
    if (rackPrepared)
        setLatencySamples(latency);

    // Keep the public graph's connections in sync for inspection. Audio uses
    // the last complete order whenever a UI reorder overlaps a callback.
    using Update = juce::AudioProcessorGraph::UpdateKind;
    for (const auto& connection : mainProcessorGraph->getConnections())
        mainProcessorGraph->removeConnection(connection, Update::none);
    const int channels = juce::jmin(getMainBusNumInputChannels(), getMainBusNumOutputChannels());
    for (int ch = 0; ch < channels; ++ch)
    {
        auto previous = audioInputNode->nodeID;
        for (const auto& node : moduleNodes)
        {
            mainProcessorGraph->addConnection({ { previous, ch }, { node->nodeID, ch } }, Update::none);
            previous = node->nodeID;
        }
        mainProcessorGraph->addConnection({ { previous, ch }, { audioOutputNode->nodeID, ch } }, Update::none);
    }
}

OxygenAudioProcessor::RackNodes OxygenAudioProcessor::getModuleNodes() const
{
    const juce::ScopedLock lock(topologyLock);
    return moduleNodes;
}

juce::StringArray OxygenAudioProcessor::getAvailableModules() const
{
    const juce::ScopedLock lock(topologyLock);
    juce::StringArray names;
    for (const auto& node : registeredNodes)
        if (std::find(moduleNodes.begin(), moduleNodes.end(), node) == moduleNodes.end())
            names.add(node->getProcessor()->getName());
    return names;
}

bool OxygenAudioProcessor::insertModule(const juce::String& name)
{
    const juce::ScopedLock lock(topologyLock);
    const auto slot = std::find_if(registeredNodes.begin(), registeredNodes.end(), [&](const auto& node)
    {
        return node->getProcessor()->getName() == name;
    });
    if (slot == registeredNodes.end() || std::find(moduleNodes.begin(), moduleNodes.end(), *slot) != moduleNodes.end())
        return false;
    // Keep the existing output trim and final limiter after the new processor.
    const auto position = dynamic_cast<oxygen::MaximizerModule*>((*slot)->getProcessor()) != nullptr
        ? moduleNodes.end() : std::find_if(moduleNodes.begin(), moduleNodes.end(), [](const auto& node)
    {
        return dynamic_cast<oxygen::GainModule*>(node->getProcessor()) != nullptr
            || dynamic_cast<oxygen::MaximizerModule*>(node->getProcessor()) != nullptr;
    });
    (*slot)->getProcessor()->getBypassParameter()->setValueNotifyingHost(0.0f);
    moduleNodes.insert(position, *slot);
    updateGraphConnections();
    notifyGraphChanged();
    return true;
}

bool OxygenAudioProcessor::removeModule(const juce::String& name)
{
    const juce::ScopedLock lock(topologyLock);
    const auto slot = std::find_if(moduleNodes.begin(), moduleNodes.end(), [&](const auto& node)
    {
        return node->getProcessor()->getName() == name;
    });
    if (slot == moduleNodes.end())
        return false;
    moduleNodes.erase(slot);
    updateGraphConnections();
    notifyGraphChanged();
    return true;
}

void OxygenAudioProcessor::moveModuleUp(int index)
{
    const juce::ScopedLock lock(topologyLock);
    if (index > 0 && index < (int)moduleNodes.size())
    {
        std::swap(moduleNodes[index], moduleNodes[index - 1]);
        updateGraphConnections();
        notifyGraphChanged();
    }
}

void OxygenAudioProcessor::moveModuleDown(int index)
{
    const juce::ScopedLock lock(topologyLock);
    if (index >= 0 && index < (int)moduleNodes.size() - 1)
    {
        std::swap(moduleNodes[index], moduleNodes[index + 1]);
        updateGraphConnections();
        notifyGraphChanged();
    }
}

void OxygenAudioProcessor::cancelAssistantAnalysis()
{
    if (assistantCancellation != nullptr)
        assistantCancellation->store(true, std::memory_order_relaxed);
    // Remove queued work without blocking the message thread. Running analysis
    // observes the same token at bounded checkpoints and unwinds normally.
    assistantJobs.removeAllJobs(true, 0);
}

void OxygenAudioProcessor::createAssistantSuggestionAsync(bool reference, AssistantCallback callback,
                                                         oxygen::AssistantContext context)
{
    cancelAssistantAnalysis();
    auto cancelled = std::make_shared<std::atomic<bool>>(false);
    assistantCancellation = cancelled;
    assistantJobs.addJob([this, reference, context, callback = std::move(callback), cancelled]
    {
        const oxygen::InferenceEngine::CancellationCheck shouldCancel = [cancelled]
        {
            return cancelled->load(std::memory_order_relaxed);
        };
        if (shouldCancel()) return;
        oxygen::MasteringParameters params;
        juce::String error;
        bool success = false;
        try
        {
            const auto nodes = getModuleNodes();
            const bool canAdjust = std::any_of(nodes.begin(), nodes.end(), [](const auto& node)
            {
                auto* module = node->getProcessor();
                return dynamic_cast<oxygen::OptionalModule*>(module) == nullptr
                    && module->getBypassParameter()->getValue() < 0.5f;
            });
            if (!canAdjust)
                error = "Add or enable a factory processor before using the assistant.";
            else if (reference)
                success = createReferenceMatchSuggestion(params, error, shouldCancel, context.referenceEqAmount,
                                                         context.referenceSmoothingOctaves, context.intensity);
            else
                success = createMasterAssistantSuggestion(params, shouldCancel, context);
        }
        catch (const oxygen::AnalysisCancelled&)
        {
            return;
        }
        catch (const std::exception&)
        {
            error = "Unable to finish analysis. Try a shorter capture.";
        }
        if (shouldCancel()) return;
        juce::MessageManager::callAsync([callback, success, params, error, cancelled]
        {
            // Cancellation can happen after completion was queued, including
            // when the editor/processor closes or a new request replaces this one.
            if (!cancelled->load(std::memory_order_relaxed))
                callback(success, params, error);
        });
    });
}

bool OxygenAudioProcessor::triggerMasterAssistant()
{
    oxygen::MasteringParameters params;
    if (!createMasterAssistantSuggestion(params))
        return false;

    return applyMasterAssistantSuggestion(params);
}

bool OxygenAudioProcessor::createMasterAssistantSuggestion(oxygen::MasteringParameters& params,
    const oxygen::InferenceEngine::CancellationCheck& shouldCancel, const oxygen::AssistantContext& context)
{
    if (!hasAssistantCapturedSignal())
        return false;

    double capturedSampleRate = 44100.0;
    auto analysisBuffer = buildAssistantAnalysisBuffer(&capturedSampleRate);
    if (analysisBuffer.getNumSamples() < 1024)
        return false;

    params = (inferenceEngine != nullptr)
           ? inferenceEngine->predict(analysisBuffer, capturedSampleRate, context, shouldCancel, captureAssistantRack())
           : oxygen::MasteringParameters {};

    return params.usedAnalysis;
}

bool OxygenAudioProcessor::applyMasterAssistantSuggestion(const oxygen::MasteringParameters& suggestion)
{
    if (!suggestion.usedAnalysis)
        return false;

    const juce::ScopedLock lock(topologyLock);
    if (suggestion.previewRack && *suggestion.previewRack != *captureAssistantRack())
        return false;
    if (suggestion.proposedInsert)
    {
        const auto& insert = *suggestion.proposedInsert;
        if (!suggestion.previewRack || insert.catalogueIndex < oxygen::coreModuleCount
            || insert.catalogueIndex >= registeredNodes.size())
            return false;
        auto* module = registeredNodes[insert.catalogueIndex]->getProcessor();
        const auto& controls = module->getParameters();
        if ((size_t) controls.size() != insert.normalisedValues.size()
            || !getAvailableModules().contains(module->getName()))
            return false;
        for (int i = 0; i < controls.size(); ++i)
            controls[i]->setValueNotifyingHost(insert.normalisedValues[(size_t) i]);
        if (!insertModule(module->getName())) return false;
    }
    applyMasteringParameters(suggestion);

    return true;
}

OxygenAudioProcessor::ReferenceRequest OxygenAudioProcessor::beginReferenceLoad()
{
    const juce::ScopedLock lock(referenceLock);
    if (pendingReference) pendingReference->store(true);
    pendingReference = std::make_shared<std::atomic<bool>>(false);
    return pendingReference;
}

bool OxygenAudioProcessor::readAndStoreReference(const juce::File& file, const ReferenceRequest& cancelled,
                                                juce::String& error)
{
    auto recording = std::make_shared<ReferenceRecording>();
    if (!oxygen::readReferenceExcerpt(file, recording->audio, recording->sampleRate, error,
                                      [&] { return cancelled->load(); }))
        return false;
    recording->name = file.getFileName();

    const juce::ScopedLock lock(referenceLock);
    if (cancelled->load()) return false;
    loadedReference = std::move(recording);
    return true;
}

bool OxygenAudioProcessor::loadReferenceAudioFile(const juce::File& file, juce::String& error)
{
    return readAndStoreReference(file, beginReferenceLoad(), error);
}

void OxygenAudioProcessor::loadReferenceAudioFileAsync(const juce::File& file, ReferenceLoadCallback callback)
{
    cancelAssistantAnalysis();
    auto cancelled = beginReferenceLoad();
    assistantCancellation = cancelled;
    assistantJobs.addJob([this, file, callback = std::move(callback), cancelled]
    {
        juce::String error;
        bool ok = false;
        try { ok = readAndStoreReference(file, cancelled, error); }
        catch (const std::exception&) { error = "Unable to load the reference recording."; }
        if (cancelled->load()) return;
        juce::MessageManager::callAsync([callback, cancelled, error, ok]
        {
            if (!cancelled->load()) callback(ok, error);
        });
    });
}

void OxygenAudioProcessor::clearLoadedReferenceAudio()
{
    const juce::ScopedLock lock(referenceLock);
    if (pendingReference) pendingReference->store(true);
    pendingReference.reset();
    loadedReference.reset();
}

bool OxygenAudioProcessor::hasLoadedReferenceAudio() const
{
    const juce::ScopedLock lock(referenceLock);
    return loadedReference != nullptr;
}

juce::String OxygenAudioProcessor::getLoadedReferenceName() const
{
    const juce::ScopedLock lock(referenceLock);
    return loadedReference ? loadedReference->name : juce::String {};
}

bool OxygenAudioProcessor::createReferenceMatchSuggestion(oxygen::MasteringParameters& params, juce::String& errorMessage,
    const oxygen::InferenceEngine::CancellationCheck& shouldCancel, float eqAmount, float smoothingOctaves, float intensity)
{
    if (!hasAssistantCapturedSignal())
    {
        errorMessage = "No mix signal was captured for matching.";
        return false;
    }

    std::shared_ptr<const ReferenceRecording> reference;
    {
        const juce::ScopedLock lock(referenceLock);
        reference = loadedReference;
    }
    if (reference == nullptr)
    {
        errorMessage = "No valid reference file is loaded.";
        return false;
    }

    double capturedSampleRate = 44100.0;
    auto sourceBuffer = buildAssistantAnalysisBuffer(&capturedSampleRate);
    if (sourceBuffer.getNumSamples() < 1024)
    {
        errorMessage = "Unable to capture enough mix audio for matching.";
        return false;
    }

    params = (inferenceEngine != nullptr)
           ? inferenceEngine->matchReference(sourceBuffer, capturedSampleRate,
                                             reference->audio, reference->sampleRate, shouldCancel, eqAmount, smoothingOctaves, captureAssistantRack(), intensity)
           : oxygen::MasteringParameters {};

    if (!params.usedAnalysis)
    {
        errorMessage = "The mix or reference does not contain enough valid audio.";
        return false;
    }
    return true;
}

std::shared_ptr<const oxygen::AssistantRackState> OxygenAudioProcessor::captureAssistantRack() const
{
    auto state = std::make_shared<oxygen::AssistantRackState>();
    const juce::ScopedLock lock(topologyLock);
    for (const auto& node : moduleNodes)
    {
        const auto slot = std::find(registeredNodes.begin(), registeredNodes.end(), node);
        jassert(slot != registeredNodes.end());
        auto& item = state->emplace_back();
        item.catalogueIndex = static_cast<size_t>(slot - registeredNodes.begin());
        for (auto* parameter : node->getProcessor()->getParameters())
            item.normalisedValues.push_back(parameter->getValue());
    }
    return state;
}

void OxygenAudioProcessor::applyMasteringParameters(const oxygen::MasteringParameters& params)
{
    for (const auto& node : moduleNodes)
        if (node->getProcessor()->getBypassParameter()->getValue() < 0.5f)
            oxygen::applyParametersToModule(node->getProcessor(), params);
}

bool OxygenAudioProcessor::hasEditor() const
{
    return true; // (change this to false if you choose to not supply an editor)
}

juce::AudioProcessorEditor* OxygenAudioProcessor::createEditor()
{
    return new OxygenAudioProcessorEditor (*this);
}

void OxygenAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    const juce::ScopedLock lock(topologyLock);
    juce::ValueTree root(pluginStateType);
    root.setProperty("version", 4, nullptr);
    root.setProperty("uiScale", uiScalePercent.load(), nullptr);

    juce::ValueTree moduleOrder(moduleOrderStateType);
    for (const auto& name : getCurrentModuleOrder())
    {
        juce::ValueTree child(moduleStateType);
        child.setProperty("name", name, nullptr);
        moduleOrder.addChild(child, -1, nullptr);
    }

    juce::ValueTree moduleStates(moduleStatesType);
    for (const auto& node : registeredNodes)
    {
        if (auto* processor = node->getProcessor())
        {
            juce::ValueTree moduleState(moduleStateType);
            moduleState.setProperty("name", processor->getName(), nullptr);
            storeParameters(moduleState, *processor);
            moduleStates.addChild(moduleState, -1, nullptr);
        }
    }

    root.addChild(moduleOrder, -1, nullptr);
    root.addChild(moduleStates, -1, nullptr);

    if (auto xml = root.createXml())
        copyXmlToBinary(*xml, destData);
}

void OxygenAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    const juce::ScopedLock lock(topologyLock);
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr)
        return;

    const auto root = juce::ValueTree::fromXml(*xmlState);
    if (!root.isValid() || !root.hasType(pluginStateType))
        return;

    const auto states = root.getChildWithName(moduleStatesType);
    if (states.isValid())
        for (const auto& node : registeredNodes)
        {
            auto* module = node->getProcessor();
            const auto state = states.getChildWithProperty("name", module->getName());
            if (state.isValid() || dynamic_cast<oxygen::OptionalModule*>(module) != nullptr)
                restoreParameters(state, *module);
        }

    juce::StringArray savedOrder;
    for (const auto& child : root.getChildWithName(moduleOrderStateType))
        if (child.hasProperty("name"))
            savedOrder.add(child["name"].toString());
    const int scale = root.getProperty("uiScale", 100);
    uiScalePercent.store(scale >= 100 && scale <= 200 && scale % 25 == 0 ? scale : 100);
    applyModuleOrder(savedOrder, (int) root["version"] < 4 || !root.getChildWithName(moduleOrderStateType).isValid());
}

float OxygenAudioProcessor::getInputLevel(int channel) const
{
    return (channel <= 0) ? inputLevelL.load() : inputLevelR.load();
}

float OxygenAudioProcessor::getOutputLevel(int channel) const
{
    return (channel <= 0) ? outputLevelL.load() : outputLevelR.load();
}

void OxygenAudioProcessor::resetAssistantAnalysisCapture()
{
    const juce::SpinLock::ScopedLockType historyLock(assistantHistoryLock);
    assistantHistoryWritePosition = 0;
    assistantHistoryNumValidSamples = 0;
    assistantSignalFramesLeft = 0;
}

bool OxygenAudioProcessor::hasAssistantCapturedSignal() const
{
    const juce::SpinLock::ScopedLockType historyLock(assistantHistoryLock);
    return assistantSignalFramesLeft > 0;
}

double OxygenAudioProcessor::getAssistantCaptureSeconds() const
{
    const juce::SpinLock::ScopedLockType historyLock(assistantHistoryLock);
    return assistantHistorySampleRate > 0.0 ? assistantHistoryNumValidSamples / assistantHistorySampleRate : 0.0;
}

void OxygenAudioProcessor::setGraphChangedCallback(std::function<void()> callback)
{
    graphChangedCallback = std::move(callback);
}

juce::StringArray OxygenAudioProcessor::getCurrentModuleOrder() const
{
    juce::StringArray order;
    for (const auto& node : moduleNodes)
    {
        if (node != nullptr)
            if (auto* processor = node->getProcessor())
                order.add(processor->getName());
    }

    return order;
}

void OxygenAudioProcessor::applyModuleOrder(const juce::StringArray& savedOrder, bool restoreDefaults)
{
    auto remaining = registeredNodes;
    std::vector<juce::AudioProcessorGraph::Node::Ptr> reordered;
    reordered.reserve(moduleNodes.size());

    for (const auto& name : savedOrder)
    {
        auto it = std::find_if(remaining.begin(), remaining.end(),
                               [&name](const juce::AudioProcessorGraph::Node::Ptr& node)
                               {
                                   return node != nullptr
                                       && node->getProcessor() != nullptr
                                       && node->getProcessor()->getName() == name;
                               });

        if (it != remaining.end())
        {
            reordered.push_back(*it);
            remaining.erase(it);
        }
    }

    // Older sessions list only the original rack. Keep unlisted optional
    // modules outside the signal path, including their latency.
    for (const auto& node : remaining)
        if (restoreDefaults && dynamic_cast<oxygen::OptionalModule*>(node->getProcessor()) == nullptr)
            reordered.push_back(node);
    moduleNodes = std::move(reordered);
    updateGraphConnections();
    notifyGraphChanged();
}

void OxygenAudioProcessor::notifyGraphChanged()
{
    triggerAsyncUpdate();
}

void OxygenAudioProcessor::handleAsyncUpdate()
{
    if (graphChangedCallback)
        graphChangedCallback();
}

juce::AudioBuffer<float> OxygenAudioProcessor::buildAssistantAnalysisBuffer(double* capturedSampleRate)
{
    juce::AudioBuffer<float> analysisBuffer;
    const juce::SpinLock::ScopedLockType historyLock(assistantHistoryLock);

    if (capturedSampleRate != nullptr)
        *capturedSampleRate = assistantHistorySampleRate;

    if (assistantHistoryNumValidSamples <= 0)
        return analysisBuffer;

    analysisBuffer.setSize(assistantHistoryChannels, assistantHistoryNumValidSamples);
    const int startPosition = (assistantHistoryWritePosition - assistantHistoryNumValidSamples + assistantHistoryCapacity)
                            % assistantHistoryCapacity;

    for (int channel = 0; channel < assistantHistoryChannels; ++channel)
    {
        if (startPosition + assistantHistoryNumValidSamples <= assistantHistoryCapacity)
        {
            analysisBuffer.copyFrom(channel, 0,
                                    assistantHistoryBuffer, channel, startPosition,
                                    assistantHistoryNumValidSamples);
        }
        else
        {
            const int firstBlockSize = assistantHistoryCapacity - startPosition;
            const int secondBlockSize = assistantHistoryNumValidSamples - firstBlockSize;

            analysisBuffer.copyFrom(channel, 0,
                                    assistantHistoryBuffer, channel, startPosition,
                                    firstBlockSize);
            analysisBuffer.copyFrom(channel, firstBlockSize,
                                    assistantHistoryBuffer, channel, 0,
                                    secondBlockSize);
        }
    }

    return analysisBuffer;
}

// This creates new instances of the plugin..
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new OxygenAudioProcessor();
}
