#pragma once

#include <JuceHeader.h>
#include "AI/InferenceEngine.h"
#include "DSP/MatchedMonitor.h"
#include "GUI/AudioBufferQueue.h"
#include <array>
#include <functional>
#include <vector>

//==============================================================================
/**
*/
class OxygenAudioProcessor  : public juce::AudioProcessor, private juce::AsyncUpdater
{
public:
    OxygenAudioProcessor();
    ~OxygenAudioProcessor() override;
    
    oxygen::AudioBufferQueue& getInputAudioBufferQueue() { return inputAudioBufferQueue; }
    oxygen::AudioBufferQueue& getOutputAudioBufferQueue() { return outputAudioBufferQueue; }

    float getInputLevel() const { return juce::jmax(inputLevelL.load(), inputLevelR.load()); }
    float getOutputLevel() const { return juce::jmax(outputLevelL.load(), outputLevelR.load()); }
    float getInputLevel(int channel) const;
    float getOutputLevel(int channel) const;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;
    void setNonRealtime(bool offline) noexcept override;

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    bool supportsDoublePrecisionProcessing() const override { return true; }

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock (juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int index, const juce::String& newName) override;

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

private:
    std::unique_ptr<juce::AudioProcessorGraph> mainProcessorGraph;
    
    // Visualizer Data Source
    oxygen::AudioBufferQueue inputAudioBufferQueue;
    oxygen::AudioBufferQueue outputAudioBufferQueue;

    // AI Engine
    std::unique_ptr<oxygen::InferenceEngine> inferenceEngine;

    struct RenderOrder
    {
        std::vector<juce::AudioProcessor*> nodes;
        size_t count = 0;
        unsigned revision = 0;
        int latency = 0;
        auto begin() const { return nodes.begin(); }
        auto end() const { return begin() + (std::ptrdiff_t) count; }
    };
    RenderOrder requestedOrder, renderOrder, previousRenderOrder;
    juce::SpinLock orderLock;
    juce::AudioBuffer<float> rackScratch;
    juce::AudioBuffer<double> dryHistory, bypassScratch;
    int dryPosition = 0;
    int restartSamples = 0;
    bool hostWasBypassed = false;
    juce::LinearSmoothedValue<double> hostWet;
    template <typename Sample> void processAudio(juce::AudioBuffer<Sample>&, juce::MidiBuffer&, bool bypassed);
    template <typename Sample> void advanceDryHistory(const juce::AudioBuffer<Sample>&, bool renderDry);
    void resetRackHistory();
    void refreshRenderOrder();
    void processRack(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi);
    void initialiseGraph();
    void updateGraphConnections();
    
public:
    juce::AudioProcessorGraph& getProcessorGraph() { return *mainProcessorGraph; }
    
    // Module Management
    void moveModuleUp(int index);
    void moveModuleDown(int index);
    using RackNodes = std::vector<juce::AudioProcessorGraph::Node::Ptr>;
    RackNodes getModuleNodes() const;
    oxygen::dsp::MatchedMonitor monitor;
    std::atomic<int> uiScalePercent { 100 };
    juce::StringArray getAvailableModules() const;
    bool insertModule(const juce::String& name);
    bool removeModule(const juce::String& name);

    using AssistantCallback = std::function<void(bool, oxygen::MasteringParameters, juce::String)>;
    void createAssistantSuggestionAsync(bool reference, AssistantCallback callback,
                                        oxygen::AssistantContext context = {});
    void cancelAssistantAnalysis();
    bool triggerMasterAssistant();
    bool createMasterAssistantSuggestion(oxygen::MasteringParameters& params,
        const oxygen::InferenceEngine::CancellationCheck& shouldCancel = {},
        const oxygen::AssistantContext& context = {});
    bool applyMasterAssistantSuggestion(const oxygen::MasteringParameters& params);
    using ReferenceLoadCallback = std::function<void(bool, juce::String)>;
    void loadReferenceAudioFileAsync(const juce::File&, ReferenceLoadCallback);
    bool loadReferenceAudioFile(const juce::File& referenceFile, juce::String& errorMessage);
    void clearLoadedReferenceAudio();
    bool hasLoadedReferenceAudio() const;
    juce::String getLoadedReferenceName() const;
    bool createReferenceMatchSuggestion(oxygen::MasteringParameters& params, juce::String& errorMessage,
        const oxygen::InferenceEngine::CancellationCheck& shouldCancel = {}, float eqAmount = 1.0f, float smoothingOctaves = 0.0f,
        float intensity = 1.0f);
    void resetAssistantAnalysisCapture();
    bool hasAssistantCapturedSignal() const;
    double getAssistantCaptureSeconds() const;
    static constexpr double assistantAnalysisWindowSeconds = 60.0;
    void setGraphChangedCallback(std::function<void()> callback);

private:
    RackNodes moduleNodes, registeredNodes;
    mutable juce::CriticalSection topologyLock;
    bool rackPrepared = false;
    std::atomic<double> rackTailSeconds { 0.020 };
    void handleAsyncUpdate() override;
    
    juce::AudioProcessorGraph::Node::Ptr audioInputNode;
    juce::AudioProcessorGraph::Node::Ptr audioOutputNode;
    std::atomic<float> inputLevelL { 0.0f };
    std::atomic<float> inputLevelR { 0.0f };
    std::atomic<float> outputLevelL { 0.0f };
    std::atomic<float> outputLevelR { 0.0f };
    juce::AudioBuffer<float> assistantHistoryBuffer;
    mutable juce::SpinLock assistantHistoryLock;
    int assistantHistoryWritePosition = 0;
    int assistantHistoryNumValidSamples = 0;
    int assistantHistoryCapacity = 32768;
    int assistantHistoryChannels = 2;
    int assistantSignalFramesLeft = 0;
    double assistantHistorySampleRate = 44100.0;
    struct ReferenceRecording
    {
        juce::AudioBuffer<float> audio;
        double sampleRate = 0.0;
        juce::String name;
    };
    mutable juce::CriticalSection referenceLock;
    std::shared_ptr<const ReferenceRecording> loadedReference;
    using ReferenceRequest = std::shared_ptr<std::atomic<bool>>;
    ReferenceRequest pendingReference;
    ReferenceRequest beginReferenceLoad();
    bool readAndStoreReference(const juce::File&, const ReferenceRequest&, juce::String& error);
    std::function<void()> graphChangedCallback;
    juce::ThreadPool assistantJobs { 1 };
    std::shared_ptr<std::atomic<bool>> assistantCancellation;

    juce::StringArray getCurrentModuleOrder() const;
    void applyModuleOrder(const juce::StringArray& savedOrder, bool restoreDefaults);
    void notifyGraphChanged();
    std::shared_ptr<const oxygen::AssistantRackState> captureAssistantRack() const;
    void applyMasteringParameters(const oxygen::MasteringParameters& params);
    juce::AudioBuffer<float> buildAssistantAnalysisBuffer(double* capturedSampleRate = nullptr);

    const float assistantCaptureGate = juce::Decibels::decibelsToGain(-55.0f);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (OxygenAudioProcessor)
};
