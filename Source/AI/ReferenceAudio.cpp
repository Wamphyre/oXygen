#include "ReferenceAudio.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace oxygen
{
    constexpr double referenceAnalysisWindowSeconds = 60.0;

    static bool isSupportedReferenceFile(const juce::File& file)
    {
        return file.existsAsFile() && file.hasFileExtension("wav;flac");
    }

    // Compare equal-length excerpts on a one-second grid, including the
    // exact file tail. Accumulate energy once, recording prefix sums at the
    // start/end boundaries even when the final second is only partly filled.
    static std::optional<int64_t> findRepresentativeExcerptStart(juce::AudioFormatReader& reader,
            int64_t length, const oxygen::InferenceEngine::CancellationCheck& cancelled)
    {
        const auto lastStart = reader.lengthInSamples - length;
        if (lastStart == 0) return 0;
        const int64_t hop = std::max<int64_t>(1, std::llround(reader.sampleRate));
        std::vector<int64_t> starts;
        for (int64_t start = 0; start < lastStart; start += hop)
            starts.push_back(start);
        starts.push_back(lastStart);
        std::vector<double> prefixes(starts.size());
        juce::AudioBuffer<float> block((int) std::min(2u, reader.numChannels), 16384);
        double energy = 0.0, best = -1.0;
        int64_t offset = 0, bestStart = 0;
        size_t nextStart = 0, nextEnd = 0;
        while (nextEnd < starts.size())
        {
            if (cancelled && cancelled()) return {};
            if (nextStart < starts.size() && offset == starts[nextStart])
                prefixes[nextStart++] = energy;
            if (offset == starts[nextEnd] + length)
            {
                const auto score = energy - prefixes[nextEnd];
                if (score > best) { best = score; bestStart = starts[nextEnd]; }
                if (++nextEnd == starts.size()) break;
            }
            auto end = starts[nextEnd] + length;
            if (nextStart < starts.size()) end = std::min(end, starts[nextStart]);
            const int frames = (int) std::min<int64_t>(block.getNumSamples(), end - offset);
            if (!reader.read(&block, 0, frames, offset, true, true)) return {};
            for (int ch = 0; ch < block.getNumChannels(); ++ch)
            {
                const auto* input = block.getReadPointer(ch);
                for (int n = 0; n < frames; ++n)
                    energy += (double) input[n] * input[n];
            }
            offset += frames;
        }
        return bestStart;
    }

    bool readReferenceExcerpt(const juce::File& file, juce::AudioBuffer<float>& audio,
                                   double& sampleRate, juce::String& error,
                                   const InferenceEngine::CancellationCheck& cancelled)
    {
        if (!isSupportedReferenceFile(file))
        {
            error = "Choose a WAV or FLAC reference.";
            return false;
        }
        juce::AudioFormatManager formats;
        formats.registerFormat(new juce::WavAudioFormat(), true);
        formats.registerFormat(new juce::FlacAudioFormat(), true);
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (!reader || reader->numChannels == 0 || reader->lengthInSamples < 1024
            || !std::isfinite(reader->sampleRate) || reader->sampleRate < 16000
            || reader->sampleRate * referenceAnalysisWindowSeconds > std::numeric_limits<int>::max())
        {
            error = "Choose a readable reference with at least 1024 samples and a sample rate of 16 kHz or higher.";
            return false;
        }
        sampleRate = reader->sampleRate;
        const auto length = (int) std::min<int64_t>(reader->lengthInSamples,
                                                    std::llround(sampleRate * referenceAnalysisWindowSeconds));
        auto start = findRepresentativeExcerptStart(*reader, length, cancelled);
        if (!start)
        {
            error = "Unable to scan the reference recording.";
            return false;
        }
        audio.setSize((int) std::min(2u, reader->numChannels), length);
        for (int pos = 0; pos < length; pos += 16384)
        {
            if (cancelled && cancelled()) return false;
            if (!reader->read(&audio, pos, std::min(16384, length - pos), *start + pos, true, true))
            {
                error = "Unable to read audio data from the reference.";
                return false;
            }
        }
        return true;
    }
}
