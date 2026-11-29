#include "../Source/PluginProcessor.h"
#include "../Source/DSP/ProgramLoudness.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
    constexpr int blockFrames = 256;

    struct Fixture
    {
        juce::AudioBuffer<float> audio;
        double sampleRate = 0.0;
    };

    void check(bool success, const juce::String& message)
    {
        if (!success)
            throw std::runtime_error(message.toStdString());
    }

    Fixture readWav(const juce::File& file)
    {
        juce::WavAudioFormat wav;
        auto input = file.createInputStream();
        check(input != nullptr, "Cannot open " + file.getFullPathName());
        std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(input.release(), true));
        check(reader != nullptr, "Cannot read WAV: " + file.getFullPathName());
        check(reader->numChannels == 1 || reader->numChannels == 2, "Use a mono or stereo WAV");
        // Compare the same time span in the listening workflow and the offline render.
        check(reader->lengthInSamples >= (int) (0.4 * reader->sampleRate)
              && reader->lengthInSamples <= juce::roundToInt(reader->sampleRate * 60.0),
              "The probe requires between 400 ms and 60 seconds of audio");
        Fixture fixture;
        fixture.sampleRate = reader->sampleRate;
        fixture.audio.setSize((int) reader->numChannels, (int) reader->lengthInSamples);
        check(reader->read(&fixture.audio, 0, fixture.audio.getNumSamples(), 0, true, true),
              "Cannot decode " + file.getFileName());
        return fixture;
    }

    void writeWav(const juce::File& file, const juce::AudioBuffer<float>& audio, double sampleRate)
    {
        auto stream = file.createOutputStream();
        check(stream != nullptr && stream->setPosition(0) && stream->truncate().wasOk(),
              "Cannot write " + file.getFullPathName());
        std::unique_ptr<juce::OutputStream> output(std::move(stream));
        juce::WavAudioFormat wav;
        const auto options = juce::AudioFormatWriterOptions().withSampleRate(sampleRate)
            .withNumChannels(audio.getNumChannels()).withBitsPerSample(32)
            .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
        auto writer = wav.createWriterFor(output, options);
        check(writer != nullptr && writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()),
              "Cannot encode " + file.getFileName());
    }

    void prepare(OxygenAudioProcessor& rack, const Fixture& input)
    {
        const int channels = input.audio.getNumChannels();
        rack.setPlayConfigDetails(channels, channels, input.sampleRate, blockFrames);
        rack.prepareToPlay(input.sampleRate, blockFrames);
    }

    void process(OxygenAudioProcessor& rack, juce::AudioBuffer<float>& buffer)
    {
        juce::MidiBuffer midi;
        for (int offset = 0; offset < buffer.getNumSamples(); offset += blockFrames)
        {
            const int count = std::min(blockFrames, buffer.getNumSamples() - offset);
            juce::AudioBuffer<float> block(buffer.getArrayOfWritePointers(), buffer.getNumChannels(), offset, count);
            rack.processBlock(block, midi);
        }
    }

    void setPhysical(OxygenAudioProcessor& rack, const juce::String& id, float value)
    {
        for (auto* p : rack.getParameters())
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p); ranged && ranged->paramID == id)
            {
                ranged->setValueNotifyingHost(ranged->convertTo0to1(value));
                return;
            }
        throw std::runtime_error(("Missing public rack parameter " + id).toStdString());
    }

    void configureCustomRack(OxygenAudioProcessor& rack)
    {
        check(rack.insertModule("Vintage EQ"), "Could not insert Vintage EQ");
        setPhysical(rack, "vintageEq.LowFrequency", 80.0f);
        setPhysical(rack, "vintageEq.LowBoost", 3.0f);
        setPhysical(rack, "dynamics.Bypass", 1.0f);
        const auto nodes = rack.getModuleNodes();
        const auto eq = std::find_if(nodes.begin(), nodes.end(), [](const auto& node)
        {
            return node->getProcessor()->getName() == "Vintage EQ";
        });
        check(eq != nodes.end(), "Inserted Vintage EQ missing from rack");
        for (int i = (int) (eq - nodes.begin()); i + 1 < (int) nodes.size(); ++i)
            rack.moveModuleDown(i);
    }

    float reconstructedPeak(const juce::AudioBuffer<float>& audio)
    {
        const int channels = audio.getNumChannels();
        juce::dsp::Oversampling<float> meter((size_t) channels, 2,
            juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true);
        meter.initProcessing(blockFrames);
        float peak = audio.getMagnitude(0, audio.getNumSamples());
        const juce::dsp::AudioBlock<const float> samples(audio);
        auto include = [&](const auto& block)
        {
            const auto up = meter.processSamplesUp(block);
            for (int ch = 0; ch < channels; ++ch)
            {
                const auto range = juce::FloatVectorOperations::findMinAndMax(up.getChannelPointer((size_t) ch),
                                                                               (int) up.getNumSamples());
                peak = std::max({ peak, std::abs(range.getStart()), std::abs(range.getEnd()) });
            }
        };
        for (size_t n = 0; n < samples.getNumSamples(); n += blockFrames)
            include(samples.getSubBlock(n, std::min((size_t) blockFrames, samples.getNumSamples() - n)));
        juce::AudioBuffer<float> tail(channels, blockFrames);
        tail.clear();
        include(juce::dsp::AudioBlock<const float>(tail));
        return juce::Decibels::gainToDecibels(peak, -160.0f);
    }

    template<typename Proposal>
    void recordPreview(juce::DynamicObject& row, const Proposal& proposal)
    {
        if (proposal.previewLufs)
            row.setProperty("preview_lufs", *proposal.previewLufs);
        if constexpr (requires { proposal.previewTruePeakDb; })
            if (proposal.previewTruePeakDb)
                row.setProperty("preview_true_peak_dbtp", *proposal.previewTruePeakDb);
    }

    juce::var runCase(const Fixture& input, const juce::File& referenceFile, const juce::File& directory,
                      bool referenceMatch, bool custom, bool automaticTarget)
    {
        OxygenAudioProcessor listener;
        if (custom)
            configureCustomRack(listener);
        prepare(listener, input);
        juce::String error;
        if (referenceMatch)
            check(listener.loadReferenceAudioFile(referenceFile, error), "Failed to load reference: " + error);

        listener.resetAssistantAnalysisCapture();
        auto capture = input.audio;
        process(listener, capture);
        check(listener.hasAssistantCapturedSignal(), "No signal in capture");
        oxygen::AssistantContext context;
        if (!automaticTarget)
            context.targetLufs = -14.0f;
        oxygen::MasteringParameters proposal;
        const juce::String id = juce::String(referenceMatch ? "reference" : "master")
                              + (custom ? "-custom" : "-factory");
        const auto start = juce::Time::getMillisecondCounterHiRes();
        const bool proposed = referenceMatch
            ? listener.createReferenceMatchSuggestion(proposal, error, {}, 1.0f, 0.0f)
            : listener.createMasterAssistantSuggestion(proposal, {}, context);
        const auto elapsed = juce::Time::getMillisecondCounterHiRes() - start;
        check(proposed && listener.applyMasterAssistantSuggestion(proposal), "Cannot apply " + id + ": " + error);

        juce::MemoryBlock payload, envelope;
        listener.getStateInformation(payload);
        juce::XmlElement xml("VST3PluginState");
        xml.createNewChildElement("IComponent")->addTextElement(payload.toBase64Encoding());
        juce::AudioProcessor::copyXmlToBinary(xml, envelope);
        check(directory.getChildFile(id + ".state").replaceWithData(envelope.getData(), envelope.getSize()),
              "Cannot save host state");

        // A fresh instance recalls the accepted state, as in a DAW export.
        OxygenAudioProcessor exportRack;
        exportRack.setStateInformation(payload.getData(), (int) payload.getSize());
        prepare(exportRack, input);
        const auto latency = exportRack.getLatencySamples();
        const auto frames = input.audio.getNumSamples();
        juce::AudioBuffer<float> output(input.audio.getNumChannels(), frames + latency);
        output.clear();
        for (int ch = 0; ch < output.getNumChannels(); ++ch)
            output.copyFrom(ch, 0, input.audio, ch, 0, frames);
        process(exportRack, output);
        juce::AudioBuffer<float> aligned(output.getArrayOfWritePointers(), output.getNumChannels(), latency, frames);
        writeWav(directory.getChildFile(id + ".wav"), aligned, input.sampleRate);
        const float loudness = oxygen::dsp::measureProgramLoudness(aligned, input.sampleRate, [] {}).first;
        const float truePeak = reconstructedPeak(aligned);
        check(std::isfinite(loudness) && std::isfinite(truePeak) && aligned.getMagnitude(0, frames) > 0.0f,
              "Invalid export for " + id);

        juce::DynamicObject::Ptr row = new juce::DynamicObject();
        row->setProperty("id", id);
        row->setProperty("target_lufs", proposal.targetLufs);
        recordPreview(*row, proposal);
        row->setProperty("rendered_lufs", loudness);
        row->setProperty("peak4x_dbtp", truePeak);
        row->setProperty("sample_peak_dbfs", juce::Decibels::gainToDecibels(aligned.getMagnitude(0, frames)));
        row->setProperty("latency_samples", latency);
        row->setProperty("analysis_wall_ms", elapsed);
        row->setProperty("maximizer_threshold_db", proposal.maximizerThreshold);
        row->setProperty("maximizer_ceiling_db", proposal.maximizerCeiling);
        juce::Array<juce::var> eqGains, order, bypassed;
        for (float gain : proposal.eqBandGains)
            eqGains.add(gain);
        for (const auto& node : exportRack.getModuleNodes())
        {
            auto* module = node->getProcessor();
            order.add(module->getName());
            if (auto* bypass = module->getBypassParameter(); bypass && bypass->getValue() >= 0.5f)
                bypassed.add(module->getName());
        }
        row->setProperty("eq_gain_db", eqGains);
        row->setProperty("order", order);
        row->setProperty("bypassed", bypassed);
        std::cout << id << " target " << proposal.targetLufs << " LUFS, render " << loudness
                  << " LUFS, peak " << truePeak << " dBTP\n";
        return juce::var(row.get());
    }
}

void measureAssistantRenders(const juce::File& source, const juce::File& reference,
                             const juce::File& outputDirectory, bool automaticTarget)
{
    juce::ScopedNoDenormals noDenormals;
    check(outputDirectory.createDirectory().wasOk(), "Cannot create output directory");
    const auto input = readWav(source);
    const auto guide = readWav(reference);
    juce::DynamicObject::Ptr report = new juce::DynamicObject();
    report->setProperty("input", source.getFileName());
    report->setProperty("reference", reference.getFileName());
    report->setProperty("sample_rate", input.sampleRate);
    report->setProperty("reference_sample_rate", guide.sampleRate);
    report->setProperty("input_frames", input.audio.getNumSamples());
    report->setProperty("reference_frames", guide.audio.getNumSamples());
    report->setProperty("block_frames", blockFrames);
    report->setProperty("automatic_target", automaticTarget);
    report->setProperty("input_lufs", oxygen::dsp::measureProgramLoudness(input.audio, input.sampleRate, [] {}).first);
    report->setProperty("reference_lufs", oxygen::dsp::measureProgramLoudness(guide.audio, guide.sampleRate, [] {}).first);
    juce::Array<juce::var> cases;
    for (bool referenceMatch : { false, true })
        for (bool custom : { false, true })
            cases.add(runCase(input, reference, outputDirectory, referenceMatch, custom, automaticTarget));
    report->setProperty("cases", cases);
    check(outputDirectory.getChildFile("results.json").replaceWithText(juce::JSON::toString(juce::var(report.get()))),
          "Cannot save probe report");
}
