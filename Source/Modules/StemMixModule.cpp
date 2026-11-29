#include "StemMixModule.h"
#include <algorithm>
#include <cmath>

namespace oxygen
{
    float StemMixModule::shelfWeight(float frequency, float crossover)
    {
        const float x = frequency / crossover;
        const float square = x * x;
        return 1.0f / (1.0f + square * square);
    }

    void StemMixModule::prepareToPlay(double sampleRate, int)
    {
        rate = std::max(1.0, sampleRate);
        const int order = juce::jlimit(9, 13, juce::roundToInt(std::log2(rate * 2048.0 / 48000.0)));
        frameSize = size_t(1) << order;
        hopSize = frameSize / 4;
        const size_t bins = frameSize / 2 + 1;
        fft = std::make_unique<juce::dsp::FFT>(order);
        window.resize(frameSize);
        for (size_t n = 0; n < frameSize; ++n)
            window[n] = std::sin(juce::MathConstants<float>::pi * (float) n / (float) frameSize); // square root of periodic Hann
        for (size_t ch = 0; ch < 2; ++ch)
        {
            inputRing[ch].resize(frameSize);
            outputRing[ch].resize(frameSize);
            spectrum[ch].resize(2 * frameSize);
        }
        magnitude.resize(bins);
        midMagnitude.resize(bins);
        history.resize(bins);
        frequencyGrid.resize(bins);
        bassWeight.resize(bins);
        for (auto& curve : curves)
            curve.resize(bins);
        for (size_t k = 0; k < bins; ++k)
        {
            frequencyGrid[k] = (float) ((double) k * rate / (double) frameSize);
            bassWeight[k] = shelfWeight(frequencyGrid[k], 170.0f);
        }
        prepareVocalAnalysis(rate, frameSize, frequencyGrid);
        memory = (float) std::exp(-(double) hopSize / (0.090 * rate));
        wet.reset(rate, 0.01);
        reset();
        setLatencySamples((int) frameSize);
    }

    void StemMixModule::reset()
    {
        for (auto& ring : inputRing) std::fill(ring.begin(), ring.end(), 0.0f);
        for (auto& ring : outputRing) std::fill(ring.begin(), ring.end(), 0.0f);
        std::fill(history.begin(), history.end(), 0.0f);
        position = hopPosition = 0;
        curvesValid = false;
        wet.setCurrentAndTargetValue(isBypassed() ? 0.0f : 1.0f);
    }

    float StemMixModule::estimatePitch() const
    {
        // Centre-channel harmonic salience: require a fundamental and at least
        // three distinct local peaks. A single centred synth tone stays in Other.
        const float hzPerBin = (float) (rate / (double) frameSize);
        float bestScore = 0.0f, bestPitch = 0.0f;
        for (float hz = 92.0f; hz <= 430.0f; hz *= 1.02930224f) // half-semitone candidates
        {
            float strengths[9] {};
            float peak = 0.0f;
            for (int h = 1; h <= 9; ++h)
            {
                const auto k = (size_t) juce::roundToInt((float) h * hz / hzPerBin);
                if (k < 2 || k + 2 >= midMagnitude.size())
                    break;
                const float centre = midMagnitude[k];
                const float floor = 0.5f * (midMagnitude[k - 2] + midMagnitude[k + 2]);
                strengths[h - 1] = std::max(0.0f, centre - 1.35f * floor);
                peak = std::max(peak, strengths[h - 1]);
            }
            if (peak < 1.0e-6f || strengths[0] < 0.10f * peak)
                continue;
            int supported = 0;
            float score = 0.0f;
            for (int h = 1; h <= 9; ++h)
            {
                supported += strengths[h - 1] > 0.085f * peak ? 1 : 0;
                score += strengths[h - 1] / (1.0f + 0.20f * (h - 1));
            }
            if (supported >= 3 && score > bestScore)
            {
                bestScore = score;
                bestPitch = hz;
            }
        }
        return bestPitch;
    }

    void StemMixModule::analyseFrame(size_t channels)
    {
        const size_t mask = frameSize - 1;
        for (size_t ch = 0; ch < channels; ++ch)
        {
            auto& data = spectrum[ch];
            for (size_t n = 0; n < frameSize; ++n)
                data[n] = window[n] * inputRing[ch][(position + n) & mask];
            fft->performRealOnlyForwardTransform(data.data(), true);
        }
        for (size_t k = 0; k <= frameSize / 2; ++k)
        {
            const size_t n = 2 * k;
            const auto& l = spectrum[0];
            const auto& r = spectrum[channels - 1];
            const float power = 0.5f * (l[n] * l[n] + l[n + 1] * l[n + 1]
                                       + r[n] * r[n] + r[n + 1] * r[n + 1]);
            magnitude[k] = std::sqrt(power);
            midMagnitude[k] = 0.5f * std::sqrt(juce::square(l[n] + r[n]) + juce::square(l[n + 1] + r[n + 1]));
        }
        if (const auto* weights = vocalWeightsForFrame(magnitude, midMagnitude, history, spectrum[0], spectrum[channels - 1]))
        {
            const float vocalChange = curves[vocal].front() - 1.0f;
            for (size_t k = 0; k <= frameSize / 2; ++k)
            {
                history[k] = memory * history[k] + (1.0f - memory) * magnitude[k];
                const float correction = weights[k] * vocalChange;
                for (size_t ch = 0; ch < channels; ++ch)
                {
                    spectrum[ch][2 * k] *= correction;
                    spectrum[ch][2 * k + 1] *= correction;
                }
            }
        }
        else
        {
            const float pitch = estimatePitch();
            const float hzPerBin = (float) (rate / (double) frameSize);
            const size_t last = frameSize / 2;
            for (size_t k = 0; k <= last; ++k)
            {
                const float level = magnitude[k];
                const float previous = history[k];
                history[k] = memory * previous + (1.0f - memory) * level;
                const float neighbours = 0.25f * (magnitude[k >= 4 ? k - 4 : 0] + magnitude[k >= 2 ? k - 2 : 0]
                                                + magnitude[std::min(last, k + 2)] + magnitude[std::min(last, k + 4)]);
                const float onset = juce::jlimit(0.0f, 1.0f, (level - 1.35f * previous) / (level + 1.0e-9f));
                const float broadband = std::min(1.0f, neighbours / (level + 1.0e-9f));
                const float drumMask = onset * (0.25f + 0.75f * broadband)
                                     + (1.0f - onset) * 0.10f * broadband;
                const float bassMask = (1.0f - drumMask) * bassWeight[k];
                const float residual = 1.0f - drumMask - bassMask;
                float voiceMask = 0.0f;
                if (pitch > 0.0f && frequencyGrid[k] >= 0.65f * pitch && frequencyGrid[k] <= 7000.0f)
                {
                    const float hz = frequencyGrid[k];
                    const float error = std::abs(hz - std::round(hz / pitch) * pitch);
                    const float proximity = std::max(0.0f, 1.0f - error / (1.6f * hzPerBin + 0.008f * hz));
                    const float centred = juce::jlimit(0.0f, 1.0f, midMagnitude[k] / (level + 1.0e-9f));
                    voiceMask = residual * proximity * centred * centred;
                }
                // All stems sum to unity in each time-frequency cell. Synthesize
                // just the change and add it to the exactly aligned dry samples.
                const float correction = bassMask * (curves[bass][k] - 1.0f)
                                       + drumMask * (curves[drums][k] - 1.0f)
                                       + voiceMask * (curves[vocal][k] - 1.0f)
                                       + (residual - voiceMask) * (curves[other][k] - 1.0f);
                for (size_t ch = 0; ch < channels; ++ch)
                {
                    spectrum[ch][2 * k] *= correction;
                    spectrum[ch][2 * k + 1] *= correction;
                }
            }
        }
        for (size_t ch = 0; ch < channels; ++ch)
        {
            auto& data = spectrum[ch];
            fft->performRealOnlyInverseTransform(data.data());
            for (size_t n = 0; n < frameSize; ++n)
                outputRing[ch][(position + n) & mask] += 0.5f * window[n] * data[n];
        }
    }

    void StemMixModule::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&)
    {
        const auto channels = (size_t) std::min(2, audio.getNumChannels());
        wet.setTargetValue(isBypassed() ? 0.0f : 1.0f);
        for (int n = 0; n < audio.getNumSamples(); ++n)
        {
            const float mix = wet.getNextValue();
            for (size_t ch = 0; ch < channels; ++ch)
            {
                const float dry = inputRing[ch][position];
                inputRing[ch][position] = audio.getSample((int) ch, n);
                audio.setSample((int) ch, n, dry + mix * outputRing[ch][position]);
                outputRing[ch][position] = 0.0f;
            }
            position = (position + 1) & (frameSize - 1);
            if (++hopPosition == hopSize)
            {
                hopPosition = 0;
                if (mix > 0.0f || wet.getTargetValue() > 0.0f)
                {
                    const bool hasGain = updateStemGains(curves, frequencyGrid, rate, !curvesValid);
                    curvesValid = true;
                    if (hasGain && channels > 0)
                        analyseFrame(channels);
                }
            }
        }
    }
}
