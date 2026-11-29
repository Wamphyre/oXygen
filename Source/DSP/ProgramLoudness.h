#pragma once

#include <JuceHeader.h>
#include <array>
#include <cmath>
#include <numeric>
#include <vector>

namespace oxygen::dsp
{
    inline juce::dsp::IIR::Coefficients<double>::Ptr makeKWeightingShelf(double sampleRate)
    {
        constexpr double frequency = 1681.974450955533;
        constexpr double gainDb = 3.999843853973347;
        constexpr double q = 0.7071752369554196;
        constexpr double vbExponent = 0.4996667741545416;
        const auto k = std::tan(juce::MathConstants<double>::pi * frequency / sampleRate);
        const auto vh = std::pow(10.0, gainDb / 20.0);
        const auto vb = std::pow(vh, vbExponent);
        const auto a0 = 1.0 + k / q + k * k;
        return new juce::dsp::IIR::Coefficients<double>(
            (vh + vb * k / q + k * k) / a0,
            2.0 * (k * k - vh) / a0,
            (vh - vb * k / q + k * k) / a0,
            1.0,
            2.0 * (k * k - 1.0) / a0,
            (1.0 - k / q + k * k) / a0);
    }

    inline juce::dsp::IIR::Coefficients<double>::Ptr makeKWeightingHighPass(double sampleRate)
    {
        constexpr double frequency = 38.13547087602444;
        constexpr double q = 0.5003270373238773;
        const auto k = std::tan(juce::MathConstants<double>::pi * frequency / sampleRate);
        const auto a0 = 1.0 + k / q + k * k;
        return new juce::dsp::IIR::Coefficients<double>(
            1.0, -2.0, 1.0,
            1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0);
    }

    // ITU-R BS.1770 K-weighting and gating for the mono/stereo mastering rack.
    // Four 100 ms hops form each integrated block. Thirty hops form the 3 s
    // short-term window. Only complete windows contribute to the gates.
    template <class CheckCancellation>
    std::pair<float, float> measureProgramLoudness(const juce::AudioBuffer<float>& audio,
                                                   double sampleRate, CheckCancellation check)
    {
        const auto toLufs = [](double energy)
        {
            return (float) (-0.691 + 10.0 * std::log10(juce::jmax(energy, 1.0e-12)));
        };
        const int samples = audio.getNumSamples();
        const int channels = juce::jmin(2, audio.getNumChannels());
        if (samples == 0 || channels == 0 || !std::isfinite(sampleRate) || sampleRate < 8000.0)
            return { -100.0f, -100.0f };

        using Filter = juce::dsp::IIR::Filter<double>;
        std::array<Filter, 2> shelves, highPasses;
        auto shelf = makeKWeightingShelf(sampleRate);
        auto highPass = makeKWeightingHighPass(sampleRate);
        for (int ch = 0; ch < channels; ++ch)
        {
            shelves[(size_t) ch].coefficients = shelf;
            highPasses[(size_t) ch].coefficients = highPass;
            shelves[(size_t) ch].reset();
            highPasses[(size_t) ch].reset();
        }

        const auto boundary = [sampleRate](int hop) { return juce::roundToInt(hop * 0.1 * sampleRate); };
        std::array<double, 31> prefix {};
        std::vector<double> blocks;
        blocks.reserve((size_t) (samples / (0.1 * sampleRate)) + 1);
        double total = 0.0;
        float shortTerm = -100.0f;
        for (int hop = 1, start = 0; start < samples; ++hop)
        {
            check();
            const int next = boundary(hop);
            const int end = juce::jmin(next, samples);
            for (int ch = 0; ch < channels; ++ch)
            {
                const auto* input = audio.getReadPointer(ch);
                for (int n = start; n < end; ++n)
                {
                    const double weighted = highPasses[(size_t) ch].processSample(
                        shelves[(size_t) ch].processSample(input[n]));
                    total += weighted * weighted;
                }
            }
            if (end == next)
            {
                prefix[(size_t) hop % prefix.size()] = total;
                const auto meanSquare = [&](int length)
                {
                    const int first = hop - length;
                    return (total - prefix[(size_t) first % prefix.size()]) / (end - boundary(first));
                };
                if (hop >= 4)
                {
                    const double energy = meanSquare(4);
                    if (toLufs(energy) > -70.0f)
                        blocks.push_back(energy);
                }
                if (hop >= 30)
                    shortTerm = juce::jmax(shortTerm, toLufs(meanSquare(30)));
            }
            start = end;
        }
        if (samples < boundary(30))
            shortTerm = toLufs(total / samples);
        if (blocks.empty())
            return { -100.0f, shortTerm };

        const double mean = std::accumulate(blocks.begin(), blocks.end(), 0.0) / (double) blocks.size();
        const double relativeGate = mean * 0.1; // 10 LU below the absolute-gated mean
        double gated = 0.0;
        size_t count = 0;
        for (const double energy : blocks)
            if (energy >= relativeGate)
            {
                gated += energy;
                ++count;
            }
        return { toLufs(gated / (double) count), shortTerm };
    }
}
