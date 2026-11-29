#pragma once

#include <JuceHeader.h>
#include "ExciterVectorOps.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <cmath>
#include <vector>

namespace oxygen::dsp
{
    // Two 2x half-band stages. These are the filters and fractional-delay
    // convention of JUCE's maximum-quality 4x equiripple FIR oversampler.
    // A block of consecutive outputs shares the same coefficient and can be
    // vectorised across time without reordering the sum for any one sample.
    class ExciterOversampling
    {
        struct Kernel
        {
            std::vector<float> pairs;
            float centre = 0.0f;
            int halfOrder = 0;

            void design(float width, float stopbandDb)
            {
                const auto fir = juce::dsp::FilterDesign<float>::designFIRLowpassHalfBandEquirippleMethod(width, stopbandDb);
                halfOrder = (int) fir->getFilterOrder() / 2;
                const auto* coefficients = fir->getRawCoefficients();
                jassert((halfOrder & 1) != 0);
                centre = coefficients[halfOrder];
                pairs.clear();
                for (int k = 0; k < halfOrder; k += 2)
                    pairs.push_back(coefficients[k]);
            }

            // x begins with halfOrder samples of contiguous history. In
            // the nonzero polyphase branch the two symmetric taps have the
            // same coefficient. The centre tap is a separate delayed phase.
            void convolve(const float* x, float* result, int count) const noexcept
            {
                int n = 0;
               #if OXYGEN_EXCITER_AVX2
                if (exciterWide::available())
                    n = exciterWide::convolve(x, result, count, halfOrder, pairs.data(), (int) pairs.size());
               #endif
               #if JUCE_USE_SIMD
                using Vector = juce::dsp::SIMDRegister<float>;
                constexpr int width = (int) Vector::size();
                const auto load = [](const float* address)
                {
                    // Sliding tap windows are generally not vector-aligned.
                    Vector::vSIMDType value;
                    std::memcpy(&value, address, sizeof(value));
                    return Vector::fromNative(value);
                };
                for (; n + 4 * width <= count; n += 4 * width)
                {
                    std::array<Vector, 4> sum { Vector(0.0f), Vector(0.0f), Vector(0.0f), Vector(0.0f) };
                    const auto* early = x + n;
                    const auto* late = early + halfOrder;
                    for (float coefficient : pairs)
                    {
                        const Vector tap(coefficient);
                        for (size_t v = 0; v < sum.size(); ++v)
                            sum[v] += (load(early + v * width) + load(late + v * width)) * tap;
                        ++early;
                        --late;
                    }
                    for (size_t v = 0; v < sum.size(); ++v)
                        std::memcpy(result + n + v * width, &sum[v].value, sizeof(sum[v].value));
                }
               #endif
                for (; n < count; ++n)
                {
                    float sum = 0.0f;
                    const auto* left = x + n;
                    const auto* right = left + halfOrder;
                    for (float coefficient : pairs)
                        sum += (*left++ + *right--) * coefficient;
                    result[n] = sum;
                }
            }
        };

        struct Stage
        {
            Kernel up, down;
            juce::AudioBuffer<float> upInput, downEven, downOdd, oversampled;
            std::vector<float> evenOutput;

            void prepare(int channels, int block, bool first)
            {
                up.design(first ? 0.05f : 0.10f, first ? -90.0f : -80.0f);
                down.design(first ? 0.06f : 0.12f, first ? -75.0f : -65.0f);
                upInput.setSize(channels, up.halfOrder + block);
                downEven.setSize(channels, down.halfOrder + block);
                downOdd.setSize(channels, down.halfOrder / 2 + 1 + block);
                oversampled.setSize(channels, 2 * block);
                evenOutput.resize((size_t) block);
            }

            void reset()
            {
                upInput.clear();
                downEven.clear();
                downOdd.clear();
            }

            static void retainTail(float* storage, int count, int history) noexcept
            {
                std::memmove(storage, storage + count, (size_t) history * sizeof(float));
            }

            void interpolate(const juce::dsp::AudioBlock<const float>& input)
            {
                const int count = (int) input.getNumSamples();
                for (int ch = 0; ch < (int) input.getNumChannels(); ++ch)
                {
                    const auto* src = input.getChannelPointer((size_t) ch);
                    auto* x = upInput.getWritePointer(ch);
                    for (int i = 0; i < count; ++i)
                        x[up.halfOrder + i] = 2.0f * src[i];

                    up.convolve(x, evenOutput.data(), count);
                    const auto* middle = x + up.halfOrder / 2 + 1;
                    auto* out = oversampled.getWritePointer(ch);
                    for (int i = 0; i < count; ++i)
                    {
                        out[2 * i] = evenOutput[(size_t) i];
                        out[2 * i + 1] = middle[i] * up.centre;
                    }
                    retainTail(x, count, up.halfOrder);
                }
            }

            void decimate(juce::dsp::AudioBlock<float>& output)
            {
                const int count = (int) output.getNumSamples();
                const int oddHistory = down.halfOrder / 2 + 1;
                for (int ch = 0; ch < (int) output.getNumChannels(); ++ch)
                {
                    const auto* src = oversampled.getReadPointer(ch);
                    auto* even = downEven.getWritePointer(ch);
                    auto* odd = downOdd.getWritePointer(ch);
                    for (int i = 0; i < count; ++i)
                    {
                        even[down.halfOrder + i] = src[2 * i];
                        odd[oddHistory + i] = src[2 * i + 1];
                    }
                    auto* out = output.getChannelPointer((size_t) ch);
                    down.convolve(even, out, count);
                    for (int i = 0; i < count; ++i)
                        out[i] += odd[i] * down.centre;

                    retainTail(even, count, down.halfOrder);
                    retainTail(odd, count, oddHistory);
                }
            }

            juce::dsp::AudioBlock<float> block(size_t channels, size_t frames)
            {
                return juce::dsp::AudioBlock<float>(oversampled).getSubsetChannelBlock(0, channels).getSubBlock(0, frames);
            }
        };

    public:
        void prepare(double rate, int channels, int blockSize)
        {
            first.prepare(channels, blockSize, true);
            second.prepare(channels, blockSize * 2, false);
            const float rawLatency = (float) (first.up.halfOrder + first.down.halfOrder) / 2.0f
                                   + (float) (second.up.halfOrder + second.down.halfOrder) / 4.0f;
            fractional = std::ceil(rawLatency) - rawLatency;
            if (fractional > 0.0f && fractional < 0.618f)
                fractional += 1.0f;
            latency = juce::roundToInt(rawLatency + fractional);
            juce::ignoreUnused(rate);
            // JUCE folds the selected 0.618..1.618 fractional delay into
            // one first-order Thiran all-pass with no integer delay taps.
            allpass = (1.0f - fractional) / (1.0f + fractional);
            reset();
        }

        void reset()
        {
            first.reset();
            second.reset();
            previousInput.fill(0.0f);
            previousOutput.fill(0.0f);
        }

        int getLatencySamples() const noexcept { return latency; }

        juce::dsp::AudioBlock<float> processSamplesUp(const juce::dsp::AudioBlock<const float>& input)
        {
            first.interpolate(input);
            second.interpolate(first.block(input.getNumChannels(), input.getNumSamples() * 2));
            return second.block(input.getNumChannels(), input.getNumSamples() * 4);
        }

        void processSamplesDown(juce::dsp::AudioBlock<float>& output)
        {
            auto mid = first.block(output.getNumChannels(), output.getNumSamples() * 2);
            second.decimate(mid);
            first.decimate(output);
            if (fractional > 0.0f)
            {
                for (size_t channel = 0; channel < output.getNumChannels(); ++channel)
                {
                    auto* samples = output.getChannelPointer(channel);
                    float x1 = previousInput[channel], y1 = previousOutput[channel];
                    for (size_t i = 0; i < output.getNumSamples(); ++i)
                    {
                        const float x = samples[i];
                        y1 = x1 + allpass * (x - y1);
                        x1 = x;
                        samples[i] = y1;
                    }
                    previousInput[channel] = x1;
                    previousOutput[channel] = y1;
                }
            }
        }

    private:
        Stage first, second;
        std::array<float, 2> previousInput {}, previousOutput {};
        float fractional = 0, allpass = 0;
        int latency = 0;
    };
}
