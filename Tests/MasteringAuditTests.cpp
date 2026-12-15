#include "../Source/PluginProcessor.h"
#include "../Source/DSP/ProgramLoudness.h"
#include "../Source/DSP/ReconstructedPeak.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
constexpr int rate = 48000;
constexpr int blockSize = 257;

void require(bool ok, const char* why)
{
    if (!ok)
        throw std::runtime_error(why);
}

juce::AudioBuffer<float> makeMix()
{
    juce::AudioBuffer<float> mix(2, rate * 2);
    for (int n = 0; n < mix.getNumSamples(); ++n)
    {
        const double t = (double) n / rate;
        const double p = juce::MathConstants<double>::twoPi * t;
        const double env = 0.4 + 0.6 * std::exp(-12.0 * std::fmod(t, 0.3));
        const double body = env * (0.085 * std::sin(109 * p) + 0.06 * std::sin(997 * p) + 0.045 * std::sin(4501 * p));
        mix.setSample(0, n, (float) (body + 0.035 * std::sin(7289 * p)));
        mix.setSample(1, n, (float) (body - 0.035 * std::sin(7289 * p)));
    }
    return mix;
}

void prepare(OxygenAudioProcessor& processor)
{
    processor.setPlayConfigDetails(2, 2, rate, blockSize);
    processor.prepareToPlay(rate, blockSize);
}

void process(OxygenAudioProcessor& processor, juce::AudioBuffer<float>& audio)
{
    juce::MidiBuffer midi;
    for (int n = 0; n < audio.getNumSamples(); n += blockSize)
    {
        juce::AudioBuffer<float> part(audio.getArrayOfWritePointers(), 2, n, std::min(blockSize, audio.getNumSamples() - n));
        processor.processBlock(part, midi);
    }
}

void set(OxygenAudioProcessor& processor, const juce::String& id, float value)
{
    for (auto* p : processor.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p); ranged && ranged->paramID == id)
        {
            ranged->setValueNotifyingHost(ranged->convertTo0to1(value));
            return;
        }
    throw std::runtime_error("Missing test parameter " + id.toStdString());
}

void compareActual(OxygenAudioProcessor& processor, const oxygen::MasteringParameters& suggestion,
                   const juce::AudioBuffer<float>& input, const char* name)
{
    require(suggestion.previewLufs.has_value(), "Proposal has no loudness preview");
    require(processor.applyMasterAssistantSuggestion(suggestion), "Applying fresh proposal failed");
    prepare(processor);
    const int latency = processor.getLatencySamples();
    const int length = input.getNumSamples();
    juce::AudioBuffer<float> output(2, length + latency);
    output.clear();
    for (int ch = 0; ch < 2; ++ch)
        output.copyFrom(ch, 0, input, ch, 0, length);
    process(processor, output);
    juce::AudioBuffer<float> aligned(output.getArrayOfWritePointers(), 2, latency, length);
    const float actual = oxygen::dsp::measureProgramLoudness(aligned, rate, [] {}).first;
    const float error = std::abs(actual - *suggestion.previewLufs);
    std::cout << name << ": target " << suggestion.targetLufs << ", preview " << *suggestion.previewLufs
              << ", actual " << actual << " LUFS, error " << error << " LU\n";
    require(error < 0.1f, "Assistant preview disagrees with active rack after Apply");

    float peak = aligned.getMagnitude(0, length);
    for (int ch = 0; ch < 2; ++ch)
    {
        // Independent 8x reconstruction including the sinc tail.
        const int tail = 2 * (int) juce::WindowedSincInterpolator::getBaseLatency();
        std::vector<float> padded((size_t) (length + tail), 0.0f);
        std::copy_n(aligned.getReadPointer(ch), length, padded.begin());
        std::vector<float> oversampled(padded.size() * 8);
        juce::WindowedSincInterpolator sinc;
        sinc.process(0.125, padded.data(), oversampled.data(), (int) oversampled.size());
        for (const auto value : oversampled)
            peak = std::max(peak, std::abs(value));
    }
    const float actualPeak = juce::Decibels::gainToDecibels(peak);
    require(suggestion.previewTruePeakDb && std::abs(*suggestion.previewTruePeakDb - actualPeak) < 0.15f,
            "Assistant peak preview disagrees with reconstructed output");
}

void testMatchedMonitor()
{
    using Monitor = oxygen::dsp::MatchedMonitor;
    OxygenAudioProcessor rack;
    for (const auto& node : rack.getModuleNodes())
        if (node->getProcessor()->getName() != "Gain")
            node->getProcessor()->getBypassParameter()->setValueNotifyingHost(1.0f);
    set(rack, "gain.gain", 1.8f);
    prepare(rack);
    const auto source = makeMix();
    const int latency = rack.getLatencySamples();
    for (auto selection : { Monitor::original, Monitor::processed, Monitor::off, Monitor::original })
    {
        rack.monitor.mode.store(selection);
        auto audio = source;
        process(rack, audio);
        const float expected = selection == Monitor::off ? 1.8f : 1.0f;
        for (int n = rate; n < audio.getNumSamples(); ++n)
            require(std::abs(audio.getSample(0, n) - expected * source.getSample(0, n - latency)) < 0.0001f,
                    "Monitor level, timing or release error");
    }
    rack.setNonRealtime(true);
    auto offline = source;
    process(rack, offline);
    require(std::abs(offline.getSample(0, 5000) - 1.8f * source.getSample(0, 5000 - latency)) < 0.0001f,
            "Audition changed offline output");
}

void testAssistantIntensity()
{
    OxygenAudioProcessor rack;
    prepare(rack);
    auto input = makeMix(), capture = input;
    process(rack, capture);
    oxygen::AssistantContext context;
    context.direction = oxygen::ArtisticDirection::Punchy;
    oxygen::MasteringParameters neutral, full, strong;
    context.intensity = 0;
    require(rack.createMasterAssistantSuggestion(neutral, {}, context), "Neutral analysis");
    for (const auto db : neutral.eqBandGains) require(std::abs(db) < 0.001f, "Non-flat neutral EQ");
    require(!neutral.proposedInsert && neutral.lowRatio == 1 && neutral.highWidth == 1, "Neutral colour");
    context.intensity = 1;
    require(rack.createMasterAssistantSuggestion(full, {}, context), "Full analysis");
    context.intensity = 1.5f;
    require(rack.createMasterAssistantSuggestion(strong, {}, context), "Strong analysis");
    for (size_t i = 0; i < full.eqBandGains.size(); ++i)
        require(std::abs(strong.eqBandGains[i] - full.eqBandGains[i] * 1.5f) < 0.001f, "Intensity scaling");
    context.suggestInsert = false;
    oxygen::MasteringParameters custom;
    require(rack.createMasterAssistantSuggestion(custom, {}, context) && !custom.proposedInsert,
            "Keep current chain ignored");
    require(strong.insertName == "Impact" && rack.getModuleNodes().size() == 6, "Insert before Apply");
    compareActual(rack, strong, input, "Punchy with Impact");
    require(rack.getModuleNodes().size() == 7 && !rack.applyMasterAssistantSuggestion(full),
            "Stale insert preview accepted");
}

void testSuggestedInserts()
{
    for (const juce::String name : { "Exciter", "Clarity", "Vintage Tape" })
    {
        OxygenAudioProcessor rack;
        prepare(rack);
        auto input = makeMix();
        for (int n = 0; n < input.getNumSamples(); ++n)
        {
            const double phase = juce::MathConstants<double>::twoPi * n / rate;
            float sample = (float) (0.12 * std::sin(440 * phase) + 0.06 * std::sin(200 * phase));
            if (name == "Clarity") sample += (float) (0.05 * std::sin(10000 * phase));
            for (int ch = 0; ch < 2; ++ch) input.setSample(ch, n, sample);
        }
        auto capture = input;
        process(rack, capture);
        oxygen::AssistantContext context;
        context.direction = name == "Vintage Tape" ? oxygen::ArtisticDirection::Warm : oxygen::ArtisticDirection::Wide;
        oxygen::MasteringParameters proposal;
        require(rack.createMasterAssistantSuggestion(proposal, {}, context) && proposal.insertName == name,
                "Unexpected colour choice");
        compareActual(rack, proposal, input, name.toRawUTF8());
    }
}

void testReconstruction()
{
    juce::Random random(1874);
    for (int length : { 1, 23, 512, 2049, 10757 })
    {
        juce::AudioBuffer<float> audio(2, length);
        for (int ch = 0; ch < 2; ++ch)
            for (int n = 0; n < length; ++n)
                audio.setSample(ch, n, 2.0f * random.nextFloat() - 1.0f);
        const int tail = 2 * (int) juce::WindowedSincInterpolator::getBaseLatency();
        float reference = audio.getMagnitude(0, length);
        for (int ch = 0; ch < 2; ++ch)
        {
            std::vector<float> in((size_t) (length + tail));
            std::copy_n(audio.getReadPointer(ch), length, in.begin());
            std::vector<float> out(in.size() * 4);
            juce::WindowedSincInterpolator sinc;
            sinc.process(0.25, in.data(), out.data(), (int) out.size());
            for (const float sample : out)
                reference = std::max(reference, std::abs(sample));
        }
        const float fast = oxygen::dsp::reconstructedPeak4x(audio, 2, length, [] {});
        require(std::abs(reference - fast) < 3.0e-6f, "Four-phase peak differs from zero-extended sinc reconstruction");
    }
}

void testMaster()
{
    OxygenAudioProcessor processor;
    prepare(processor);
    const auto input = makeMix();
    require(processor.insertModule("Vintage EQ"), "Vintage EQ insertion failed");
    set(processor, "vintageEq.LowBoost", 7.0f);
    set(processor, "maximizer.Bypass", 1.0f);
    set(processor, "dynamicEq.Bypass", 1.0f);
    auto captured = input;
    process(processor, captured);
    oxygen::AssistantContext context;
    context.targetLufs = -9.0f;
    oxygen::MasteringParameters proposal;
    require(processor.createMasterAssistantSuggestion(proposal, {}, context), "Master proposal failed");
    compareActual(processor, proposal, input, "Custom master / bypassed Maximizer");
    require(proposal.outputGain <= 2.0f && std::abs(proposal.maximizerThreshold) < 0.001f,
            "Assistant depended on a bypassed drive control");
}

void testMasterWithPeaks()
{
    const auto analyze = [](int peakSpacing, std::optional<float> target, const char* name)
    {
        OxygenAudioProcessor processor;
        prepare(processor);
        set(processor, "eq.Bypass", 1.0f);
        set(processor, "dynamicEq.Bypass", 1.0f);
        set(processor, "dynamics.Bypass", 1.0f);
        set(processor, "imager.Bypass", 1.0f);
        juce::AudioBuffer<float> input(2, 4 * rate);
        for (int n = 0; n < input.getNumSamples(); ++n)
        {
            const auto tone = 0.095f * std::sin(juce::MathConstants<float>::twoPi * 1000.0f * (float) n / rate);
            const auto value = n % peakSpacing == 0 ? 0.86f : tone;
            input.setSample(0, n, value);
            input.setSample(1, n, value);
        }
        auto captured = input;
        process(processor, captured);
        oxygen::AssistantContext context;
        context.genre = oxygen::AssistantGenre::Universal;
        context.direction = oxygen::ArtisticDirection::Transparent;
        context.targetLufs = target;
        oxygen::MasteringParameters proposal;
        require(processor.createMasterAssistantSuggestion(proposal, {}, context), "Peak calibration failed");
        compareActual(processor, proposal, input, name);
        require(proposal.previewTruePeakDb && *proposal.previewTruePeakDb <= -1.0f,
                "Measured calibration exceeded the fixed ceiling");
        const auto dryLoudness = oxygen::dsp::measureProgramLoudness(input, rate, [] {}).first;
        const float netDrive = juce::Decibels::gainToDecibels(proposal.outputGain) - proposal.maximizerThreshold;
        const float maximumLoss = target ? 1.05f : 1.75f;
        require(dryLoudness + netDrive - *proposal.previewLufs < maximumLoss,
                "Measured calibration reduced the programme by more than the transparent budget");
        return proposal;
    };
    const auto sparse = analyze(rate * 2, -17.0f, "Sparse peaks");
    const auto dense = analyze(rate / 50, -17.0f, "Repeated peaks");
    require(std::abs(*sparse.previewLufs + 17.0f) <= 0.2f, "Isolated peaks prevented a reachable loudness target");
    require(*dense.previewLufs < *sparse.previewLufs - 1.0f, "Repeated peaks should stop the assistant from adding more drive");
    require(sparse.targetLufs == -17.0f && dense.targetLufs == -17.0f, "A user-selected target was overridden");

    const auto automaticSparse = analyze(rate * 2, {}, "Automatic / sparse peaks");
    const auto automaticDense = analyze(rate / 50, {}, "Automatic / repeated peaks");
    require(automaticSparse.targetLufs > automaticDense.targetLufs + 2.0f,
            "Automatic target did not distinguish isolated peaks from sustained peak density");
}

void writeReference(const juce::File& file, const juce::AudioBuffer<float>& reference)
{
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(
        file.createOutputStream().release(), rate, 2, 24, {}, 0));
    require(writer && writer->writeFromAudioSampleBuffer(reference, 0, reference.getNumSamples()),
            "Reference fixture write failed");
}

void testReference()
{
    OxygenAudioProcessor processor;
    prepare(processor);
    const auto input = makeMix();
    require(processor.insertModule("Stem EQ"), "Stem EQ insertion failed");
    set(processor, "stemEq.BassGain", 6.0f);
    // Move the latency-bearing insert after the Maximizer. Its boost now
    // affects the final peak even if the limiter respects its own ceiling.
    processor.moveModuleDown(4);
    processor.moveModuleDown(5);
    auto captured = input;
    process(processor, captured);
    juce::TemporaryFile file(".wav");
    auto reference = input;
    reference.applyGain(3.0f);
    writeReference(file.getFile(), reference);
    juce::String error;
    require(processor.loadReferenceAudioFile(file.getFile(), error), "Reference fixture read failed");
    oxygen::MasteringParameters proposal;
    require(processor.createReferenceMatchSuggestion(proposal, error), "Reference proposal failed");
    compareActual(processor, proposal, input, "Custom reference / post-limiter insert");
    require(proposal.previewTruePeakDb && *proposal.previewTruePeakDb <= -0.95f,
            "Post-limiter insert defeated peak budget in reference calibration");

    // Capture a fresh proposal and change a private insert under the dialog.
    captured = input;
    processor.resetAssistantAnalysisCapture();
    process(processor, captured);
    require(processor.createReferenceMatchSuggestion(proposal, error), "Second reference proposal failed");
    set(processor, "stemEq.BassGain", -5.0f);
    require(!processor.applyMasterAssistantSuggestion(proposal), "Applied a preview for stale insert settings");
}
// Measure two occupied centres of the graphic EQ, independent of the analysis
// FFT. A user shelf is active even when the input and reference files match.
double bassToMidDb(const juce::AudioBuffer<float>& audio, int start)
{
    const auto component = [&](int hz)
    {
        double real = 0.0, imag = 0.0;
        for (int i = 0; i < rate; ++i)
        {
            const double phase = juce::MathConstants<double>::twoPi * hz * i / rate;
            const double sample = audio.getSample(0, start + i);
            real += sample * std::cos(phase);
            imag += sample * std::sin(phase);
        }
        return std::hypot(real, imag);
    };
    return 20.0 * std::log10(component(109) / component(997));
}

void testInsertedTone()
{
    OxygenAudioProcessor processor;
    prepare(processor);
    require(processor.insertModule("Vintage EQ"), "Vintage EQ insertion failed");
    for (const auto& node : processor.getModuleNodes())
    {
        auto* module = node->getProcessor();
        if (module->getName() != "Graphic EQ" && module->getName() != "Vintage EQ")
            module->getBypassParameter()->setValueNotifyingHost(1.0f);
    }
    set(processor, "vintageEq.LowBoost", 6.0f);
    const auto input = makeMix();
    juce::TemporaryFile file(".wav");
    writeReference(file.getFile(), input);
    juce::String error;
    require(processor.loadReferenceAudioFile(file.getFile(), error), "Could not open tone reference");
    prepare(processor);
    auto before = input;
    process(processor, before);
    oxygen::MasteringParameters proposal;
    require(processor.createReferenceMatchSuggestion(proposal, error), "Tonal match failed");
    oxygen::MasteringParameters half, flat;
    require(processor.createReferenceMatchSuggestion(half, error, {}, 0.5f)
            && processor.createReferenceMatchSuggestion(flat, error, {}, 0.0f), "Reference amount checks failed");
    for (size_t i = 0; i < proposal.eqBandGains.size(); ++i)
        require(std::abs(half.eqBandGains[i] - 0.5f * proposal.eqBandGains[i]) < 0.001f
                && std::abs(flat.eqBandGains[i]) < 0.001f,
                "Adjusting Reference EQ amount changed the full-strength curve");
    require(processor.applyMasterAssistantSuggestion(proposal), "Could not apply tonal correction");
    prepare(processor);
    auto after = input;
    process(processor, after);
    const int start = rate / 3;
    const auto target = bassToMidDb(input, start);
    const auto initialError = std::abs(bassToMidDb(before, start + processor.getLatencySamples()) - target);
    const auto matchedError = std::abs(bassToMidDb(after, start + processor.getLatencySamples()) - target);
    std::cout << "Reference with user shelf: 109 Hz / 997 Hz balance error " << initialError << " -> " << matchedError << " dB\n";
    require(initialError > 2.0 && matchedError < initialError - 1.0, "Reference EQ ignored the active shelf");
}

void testUncontrollableAndCancelled()
{
    OxygenAudioProcessor processor;
    prepare(processor);
    require(processor.insertModule("Exciter"), "Exciter insertion failed");
    for (const auto& node : processor.getModuleNodes())
        node->getProcessor()->getBypassParameter()->setValueNotifyingHost(1.0f);
    auto input = makeMix();
    input.applyGain(12.0f);
    auto captured = input;
    process(processor, captured);
    oxygen::AssistantContext context;
    context.targetLufs = -23.0f;
    oxygen::MasteringParameters suggestion;
    require(processor.createMasterAssistantSuggestion(suggestion, {}, context), "All-bypassed preview failed");
    compareActual(processor, suggestion, input, "All stages bypassed");
    require(*suggestion.previewTruePeakDb > 0.0f && *suggestion.previewLufs > context.targetLufs.value() + 3.0f,
            "Unreachable output disguised as a compliant master");

    juce::TemporaryFile file(".wav");
    auto reference = makeMix();
    writeReference(file.getFile(), reference);
    juce::String error;
    require(processor.loadReferenceAudioFile(file.getFile(), error), "Could not load cancellation reference");
    set(processor, "exciter.Bypass", 0.0f);
    juce::MemoryBlock before;
    processor.getStateInformation(before);
    int checks = 0;
    bool cancelled = false;
    try
    {
        processor.createReferenceMatchSuggestion(suggestion, error, [&] { return ++checks >= 14; });
    }
    catch (const oxygen::AnalysisCancelled&)
    {
        cancelled = true;
    }
    juce::MemoryBlock after;
    processor.getStateInformation(after);
    require(cancelled && before == after, "Cancelled insert analysis mutated the live rack");
}

}

void runMasteringAuditTests()
{
    testMatchedMonitor();
    testAssistantIntensity();
    testSuggestedInserts();
    testReconstruction();
    testMaster();
    testMasterWithPeaks();
    testReference();
    testInsertedTone();
    testUncontrollableAndCancelled();
}
