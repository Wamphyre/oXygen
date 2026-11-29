#include "UnlimiterModule.h"
#include <algorithm>
#include <cmath>

namespace oxygen
{
    juce::AudioProcessorValueTreeState::ParameterLayout UnlimiterModule::makeLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;
        const auto add = [&](const char* id, const char* name, float lo, float hi, float initial)
        {
            layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name,
                             juce::NormalisableRange<float>(lo, hi, 0.1f), initial));
        };
        add("Threshold", "Threshold (dB)", -30.0f, 0.0f, 0.0f);
        add("Amount", "Amount (%)", 0.0f, 100.0f, 0.0f);
        add("InputGain", "Input gain (dB)", -18.0f, 18.0f, 0.0f);
        add("OutputGain", "Output gain (dB)", -18.0f, 18.0f, 0.0f);
        return layout;
    }

    UnlimiterModule::UnlimiterModule() : OptionalModule("Unlimiter", makeLayout()),
        thresholdParam(apvts.getRawParameterValue("Threshold")), amountParam(apvts.getRawParameterValue("Amount")),
        inputParam(apvts.getRawParameterValue("InputGain")), outputParam(apvts.getRawParameterValue("OutputGain"))
    {}

    void UnlimiterModule::prepareToPlay(double sampleRate, int)
    {
        const double rate = std::max(1.0, sampleRate);
        lookahead = std::max(8, juce::roundToInt(0.002 * rate));
        const int length = juce::nextPowerOfTwo(lookahead + 4);
        mask = (size_t) length - 1;
        for (auto& channel : channels)
        {
            channel.dry.resize((size_t) length);
            channel.driven.resize((size_t) length);
            channel.recovered.resize((size_t) length);
        }
        densityStep = (float) -std::expm1(-1.0 / (0.080 * rate));
        fastRelease = (float) std::exp(-1.0 / (0.006 * rate));
        slowAttack = (float) std::exp(-1.0 / (0.025 * rate));
        slowRelease = (float) std::exp(-1.0 / (0.120 * rate));
        for (auto* smoothing : { &strength, &threshold, &inputGain, &outputGain, &wet })
            smoothing->reset(rate, 0.010);
        reset();
        setLatencySamples(lookahead);
    }

    void UnlimiterModule::reset()
    {
        for (auto& channel : channels)
        {
            std::fill(channel.dry.begin(), channel.dry.end(), 0.0f);
            std::fill(channel.driven.begin(), channel.driven.end(), 0.0f);
            std::fill(channel.recovered.begin(), channel.recovered.end(), 0.0f);
            channel.flat = channel.hasEnd = false;
        }
        fastEnv = slowEnv = aboveThresholdDensity = 0.0f;
        counter = 0;
        strength.setCurrentAndTargetValue(0.01f * amountParam->load());
        threshold.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(thresholdParam->load()));
        inputGain.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(inputParam->load()));
        outputGain.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(outputParam->load()));
        wet.setCurrentAndTargetValue(isBypassed() ? 0.0f : 1.0f);
    }

    void UnlimiterModule::reconstruct(Channel& channel, float gate, float amount)
    {
        const auto value = [&](uint64_t n) { return channel.driven[index(n)]; };
        if (channel.hasEnd)
        {
            channel.hasEnd = false;
            const uint64_t first = channel.flatStart, last = channel.flatEnd;
            if (counter - first <= (uint64_t) lookahead && first >= 2)
            {
                const float sign = std::copysign(1.0f, value(first));
                const float left = sign * value(first - 1), right = sign * value(last + 1);
                const float rise = left - sign * value(first - 2);
                const float fall = right - sign * value(counter);
                if (rise > 0.0f && fall > 0.0f)
                {
                    // Extrapolate the two unclipped slopes into the missing peak
                    // with a cubic Hermite arc. Cap uncertain extrapolation at +6 dB.
                    const float span = (float) (last - first + 2);
                    for (uint64_t t = first; t <= last; ++t)
                    {
                        const float u = (float) (t - first + 1) / span;
                        const float a = 1.0f - u;
                        const float estimate = a * a * ((1.0f + 2.0f * u) * left + u * span * rise)
                                             + u * u * ((3.0f - 2.0f * u) * right + a * span * fall);
                        const float base = sign * value(t);
                        const float peak = base + amount * juce::jlimit(0.0f, base, estimate - base);
                        // A resolved flat top supersedes the softer crest estimate.
                        channel.recovered[index(t)] = sign * peak;
                    }
                }
            }
        }

        const float x = value(counter), prev = value(counter - 1);
        const bool adjacentFlat = std::abs(x) >= gate
                               && std::abs(x - prev) <= 2.0e-5f * std::abs(x);
        if (adjacentFlat && !channel.flat)
        {
            channel.flatStart = counter - 1;
            channel.flat = true;
        }
        else if (!adjacentFlat && channel.flat)
        {
            channel.flatEnd = counter - 1;
            channel.flat = false;
            channel.hasEnd = true;
        }
    }

    void UnlimiterModule::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&)
    {
        const int count = std::min(2, audio.getNumChannels());
        strength.setTargetValue(0.01f * amountParam->load());
        threshold.setTargetValue(juce::Decibels::decibelsToGain(thresholdParam->load()));
        inputGain.setTargetValue(juce::Decibels::decibelsToGain(inputParam->load()));
        outputGain.setTargetValue(juce::Decibels::decibelsToGain(outputParam->load()));
        wet.setTargetValue(isBypassed() ? 0.0f : 1.0f);
        for (int n = 0; n < audio.getNumSamples(); ++n, ++counter)
        {
            const float in = inputGain.getNextValue(), out = outputGain.getNextValue();
            const float amount = strength.getNextValue(), gate = threshold.getNextValue();
            const float mix = wet.getNextValue();
            const auto write = index(counter), read = index(counter - (uint64_t) lookahead);
            float peak = 0.0f;
            for (int ch = 0; ch < count; ++ch)
            {
                auto& channel = channels[(size_t) ch];
                channel.dry[write] = audio.getSample(ch, n);
                channel.driven[write] = in * channel.dry[write];
                peak = std::max(peak, std::abs(channel.driven[write]));
            }
            fastEnv = std::max(peak, fastRelease * fastEnv);
            const float coefficient = fastEnv > slowEnv ? slowAttack : slowRelease;
            slowEnv += (1.0f - coefficient) * (fastEnv - slowEnv);
            // A lone loud transient is weak evidence of limiting. Estimate how
            // persistently the signal presses above the chosen threshold, then
            // allow the upward curve to open on dense, softly limited material.
            const float pressure = juce::jlimit(0.0f, 1.0f, 10.0f * (peak / gate - 1.0f));
            aboveThresholdDensity += densityStep * (pressure - aboveThresholdDensity);
            const float activity = juce::jlimit(0.0f, 1.0f, (aboveThresholdDensity - 0.025f) / 0.125f);
            const float confidence = activity * activity * (3.0f - 2.0f * activity);
            const float transient = juce::jlimit(0.0f, 1.0f, (fastEnv - slowEnv) / std::max(gate, 1.0e-8f));
            const float excess = std::max(0.0f, peak / gate - 1.0f);
            const float gain = 1.0f + amount * confidence * std::min(1.0f, excess * (0.85f + 1.15f * transient));
            for (int ch = 0; ch < count; ++ch)
            {
                auto& channel = channels[(size_t) ch];
                channel.recovered[write] = channel.driven[write] * gain;
                if (amount > 0.0f && mix > 0.0f)
                    reconstruct(channel, gate, amount);
                else
                    channel.flat = channel.hasEnd = false;
                const float dry = channel.dry[read];
                audio.setSample(ch, n, dry + mix * (out * channel.recovered[read] - dry));
            }
        }
    }
}
