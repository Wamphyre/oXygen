#pragma once

#include <JuceHeader.h>
#include <array>
#include <cmath>

namespace oxygen::dsp
{
    // At a fixed 4x ratio JUCE's windowed-sinc interpolator always traverses
    // the same four phases. Derive the FIR response once from its public impulse
    // response, then process adjacent output samples in vectors on the worker.
    template <class CheckCancellation>
    float reconstructedPeak4x(const juce::AudioBuffer<float>& audio, int channels, int samples,
                              CheckCancellation check)
    {
        constexpr int phases = 4;
        constexpr int taps = 2 * (int) juce::WindowedSincInterpolator::getBaseLatency();
        static const auto kernel = []
        {
            std::array<float, taps> impulse {};
            std::array<float, phases * taps> response {};
            std::array<std::array<float, taps>, phases> out {};
            impulse[0] = 1.0f;
            juce::WindowedSincInterpolator sinc;
            sinc.process(1.0 / phases, impulse.data(), response.data(), phases * taps);
            for (int p = 0; p < phases; ++p)
                for (int i = 0; i < taps; ++i)
                    out[(size_t) p][(size_t) i] = response[(size_t) ((taps - 1 - i) * phases + p)];
            return out;
        }();
        constexpr int chunk = 512;
        std::array<float, chunk + taps - 1> edge {};
        std::array<float, chunk> accumulated {};
        float peak = 0.0f;
        for (int ch = 0; ch < channels && samples > 0; ++ch)
        {
            const float* input = audio.getReadPointer(ch);
            peak = std::max(peak, audio.getMagnitude(ch, 0, samples));
            for (int start = 0; start < samples + taps - 1; start += chunk)
            {
                check();
                const int count = std::min(chunk, samples + taps - 1 - start);
                const int first = start - (taps - 1);
                const int end = start + count;
                const float* window = nullptr;
                if (first >= 0 && end <= samples)
                    window = input + first;
                else
                {
                    edge.fill(0.0f);
                    const int from = std::max(0, first);
                    const int to = std::min(samples, end);
                    if (to > from)
                        std::copy_n(input + from, to - from, edge.data() + (from - first));
                    window = edge.data();
                }
                for (const auto& phase : kernel)
                {
                    juce::FloatVectorOperations::clear(accumulated.data(), count);
                    for (int tap = 0; tap < taps; ++tap)
                        juce::FloatVectorOperations::addWithMultiply(accumulated.data(), window + tap,
                                                                    phase[(size_t) tap], count);
                    const auto extrema = juce::FloatVectorOperations::findMinAndMax(accumulated.data(), count);
                    peak = juce::jmax(peak, std::abs(extrema.getStart()), std::abs(extrema.getEnd()));
                }
            }
        }
        return peak;
    }
}
