#include "../Source/Modules/MultibandCompressorModule.h"
#include "../Source/Modules/StereoImagerModule.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
    void setParameter(juce::AudioProcessorValueTreeState& state, const juce::String& id, float value)
    {
        auto* parameter = state.getParameter(id);
        if (parameter == nullptr)
            throw std::runtime_error("Missing dynamics parameter " + id.toStdString());
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    }

    void render(juce::AudioProcessor& processor, juce::AudioBuffer<float>& audio, double rate, int block)
    {
        // Exercise hosts delivering callbacks larger than the size from prepare.
        processor.setPlayConfigDetails(audio.getNumChannels(), audio.getNumChannels(), rate, 64);
        processor.prepareToPlay(rate, 64);
        juce::MidiBuffer midi;
        for (int offset = 0; offset < audio.getNumSamples(); offset += block)
        {
            juce::AudioBuffer<float> part(audio.getArrayOfWritePointers(), audio.getNumChannels(), offset,
                                          juce::jmin(block, audio.getNumSamples() - offset));
            processor.processBlock(part, midi);
        }
    }

    juce::AudioBuffer<float> compress(const juce::AudioBuffer<float>& input, float mode, float wet,
                                      float ratio, float knee, double rate, int block = 509,
                                      float attackMs = 0.1f,
                                      std::array<float, 3> crossovers = { 1000.0f, 5000.0f, 15000.0f })
    {
        oxygen::MultibandCompressorModule module;
        setParameter(module.apvts, "Detector", mode);
        setParameter(module.apvts, "LowMidX", crossovers[0]);
        setParameter(module.apvts, "MidHighX", crossovers[1]);
        setParameter(module.apvts, "HighX", crossovers[2]);
        for (const auto* id : { "Low", "LowMid", "HighMid", "High" })
        {
            const juce::String band = id;
            setParameter(module.apvts, band + "Thresh", -18.0f);
            setParameter(module.apvts, band + "Attack", attackMs);
            setParameter(module.apvts, band + "Release", 300.0f);
            setParameter(module.apvts, band + "Ratio", ratio);
            setParameter(module.apvts, band + "Mix", wet);
            setParameter(module.apvts, band + "Knee", knee);
        }
        juce::AudioBuffer<float> output(input);
        render(module, output, rate, block);
        return output;
    }

    void testMeasuredCompression()
    {
        // Physical settings and reference renders are documented in
        // docs/dynamics-comparison.md. Columns are measured left-channel gains.
        struct Measurement
        {
            int hz;
            float amplitude, rightFraction, attackMs, peakDb, rmsDb;
        };
        constexpr Measurement grid[] {
            {   37, 0.8f,  1.0f,  0.1f,  -11.975f,  -14.209f },
            {   37, 0.8f, 0.25f,  0.1f,  -11.975f,  -12.162f },
            {   83, 0.8f,  1.0f,  0.1f,  -12.027f,  -14.271f },
            {  997, 0.4f,  1.0f,  0.1f,   -7.525f,   -9.744f },
            {  997, 0.8f,  1.0f,  0.1f,  -12.041f,  -14.254f },
            {  997, 0.8f, 0.25f,  0.1f,  -12.041f,  -12.196f },
            { 9001, 0.8f,  1.0f,  0.1f,  -12.032f,  -13.186f },
            {   37, 0.8f,  1.0f, 10.0f,  -11.774f,  -13.664f },
            {   37, 0.8f, 0.25f, 10.0f,  -11.774f,  -11.610f },
            {   83, 0.8f,  1.0f, 10.0f,  -11.870f,  -13.356f },
            {  997, 0.4f,  1.0f, 10.0f,   -7.500f,   -7.531f },
            {  997, 0.8f,  1.0f, 10.0f,  -12.015f,  -12.046f },
            {  997, 0.8f, 0.25f, 10.0f,  -12.015f,   -9.986f },
            { 9001, 0.8f,  1.0f, 10.0f,  -12.023f,  -12.046f },
            {   37, 0.8f,  1.0f, 50.0f,  -11.795f,  -12.108f },
            {   37, 0.8f, 0.25f, 50.0f,  -11.795f,  -10.054f },
            {   83, 0.8f,  1.0f, 50.0f,  -11.917f,  -12.051f },
            {  997, 0.4f,  1.0f, 50.0f,   -7.514f,   -7.531f },
            {  997, 0.8f,  1.0f, 50.0f,  -12.029f,  -12.046f },
            {  997, 0.8f, 0.25f, 50.0f,  -12.029f,   -9.986f },
            { 9001, 0.8f,  1.0f, 50.0f,  -12.025f,  -12.046f },
        };
        constexpr int rate = 48000;
        std::array<double, 2> totalError {}, maxError {};
        for (const auto& row : grid)
        {
            juce::AudioBuffer<float> tone(2, 2 * rate);
            for (int n = 0; n < tone.getNumSamples(); ++n)
            {
                const float x = static_cast<float>(row.amplitude * std::sin(juce::MathConstants<double>::twoPi * row.hz * n / rate));
                tone.setSample(0, n, x);
                tone.setSample(1, n, row.rightFraction * x);
            }
            std::array<float, 3> crossovers { 20.0f, 5000.0f, 15000.0f };
            if (row.hz < 100)
                crossovers[0] = 1000.0f;
            else if (row.hz > 5000)
                crossovers = { 20.0f, 500.0f, 2000.0f };
            const float inputRms = tone.getRMSLevel(0, rate, rate);
            for (size_t mode = 0; mode < 2; ++mode)
            {
                const auto output = compress(tone, static_cast<float>(mode + 1), 100, 4, 0, rate, 256,
                                             row.attackMs, crossovers);
                const double gainDb = juce::Decibels::gainToDecibels(output.getRMSLevel(0, rate, rate) / inputRms);
                const double error = std::abs(gainDb - (mode == 0 ? row.peakDb : row.rmsDb));
                if (!std::isfinite(error))
                    throw std::runtime_error("Non-finite reference comparison");
                maxError[mode] = juce::jmax(maxError[mode], error);
                totalError[mode] += error;
            }
        }
        const double peakMean = totalError[0] / std::size(grid), rmsMean = totalError[1] / std::size(grid);
        std::cout << "Reference gain errors in dB, mean/max: Peak " << peakMean << "/" << maxError[0]
                  << ", RMS " << rmsMean << "/" << maxError[1] << "\n";
        if (maxError[0] > 0.10 || maxError[1] > 0.50 || peakMean > 0.06 || rmsMean > 0.15)
            throw std::runtime_error("Compressor gain diverged from measured reference grid");
    }

    void testDetectorAndParallel(double rate)
    {
        const int count = static_cast<int>(rate);
        juce::AudioBuffer<float> tone(2, count);
        for (int n = 0; n < count; ++n)
        {
            const float value = 0.8f * static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * 37 * n / rate));
            tone.setSample(0, n, value);
            tone.setSample(1, n, value * 0.25f);
        }
        const auto dry = compress(tone, 1, 0, 4, 4.5f, rate);
        const auto peak = compress(tone, 1, 100, 4, 4.5f, rate);
        const auto parallel = compress(tone, 1, 50, 4, 4.5f, rate, 73);
        const auto rms = compress(tone, 2, 100, 4, 4.5f, rate);
        const auto gainDifference = juce::Decibels::gainToDecibels(
            rms.getRMSLevel(0, count / 2, count / 2) / peak.getRMSLevel(0, count / 2, count / 2));
        // The reference measured -0.187 dB for this particular fast, asymmetric case.
        if (!(std::abs(gainDifference + 0.187f) < 0.15f))
            throw std::runtime_error("Fast RMS calibration differs from the measured response");
        for (int n = 0; n < count; ++n)
        {
            const float midpoint = 0.5f * (dry.getSample(0, n) + peak.getSample(0, n));
            if (!(std::abs(parallel.getSample(0, n) - midpoint) < 2.0e-5f
                  && std::abs(peak.getSample(1, n) - 0.25f * peak.getSample(0, n)) < 2.0e-6f))
                throw std::runtime_error("Parallel mix phase or stereo linking changed");
        }
        std::cout << "Peak vs RMS at " << rate << " Hz: " << gainDifference << " dB\n";

        // Narrow-band stationary measurements from the reference component.
        // Isolate 997 Hz well inside the low-mid passband of our four-way split.
        for (int n = 0; n < count; ++n)
        {
            const float x = 0.8f * static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * 997 * n / rate));
            tone.setSample(0, n, x);
            tone.setSample(1, n, 0.25f * x);
        }
        for (const float attack : { 0.1f, 10.0f, 50.0f })
        {
            const auto wet = compress(tone, 2, 100, 4, 0.0f, rate, 256, attack, { 20.0f, 5000.0f, 15000.0f });
            const float relative = wet.getRMSLevel(0, count / 2, count / 2) / tone.getRMSLevel(0, count / 2, count / 2);
            const float referenceDb = attack == 0.1f ? -12.196f : -9.986f;
            if (!(std::abs(juce::Decibels::gainToDecibels(relative) - referenceDb) < 0.15f))
                throw std::runtime_error("RMS attack or stereo power calibration outside tolerance");
        }

        const float threshold = juce::Decibels::decibelsToGain(-18.0f);
        juce::AudioBuffer<float> dc(1, count);
        juce::FloatVectorOperations::fill(dc.getWritePointer(0), threshold, count);
        const auto hard = compress(dc, 1, 100, 4, 0, rate);
        const auto soft = compress(dc, 1, 100, 4, 12, rate);
        // Centre of a 12 dB quadratic knee at 4:1 is -0.75 * 12 / 8 dB.
        const float aboveHard = juce::Decibels::gainToDecibels(hard.getSample(0, count - 1) / threshold);
        const float belowHard = juce::Decibels::gainToDecibels(soft.getSample(0, count - 1) / hard.getSample(0, count - 1));
        if (!(std::abs(aboveHard) < 0.08f && std::abs(belowHard + 1.125f) < 0.08f))
            throw std::runtime_error("Static knee response differs from the transfer curve");
    }

    void testStereoize(double rate)
    {
        const int samples = static_cast<int>(rate * 0.3);
        const int start = samples / 2;
        constexpr float delayMs = 8.0f;
        const float delaySamples = static_cast<float>(rate * 0.001) * delayMs;
        const int delay = static_cast<int>(delaySamples);
        const float fraction = delaySamples - static_cast<float>(delay);
        juce::AudioBuffer<float> impulse(2, samples);
        impulse.clear();
        for (int channel = 0; channel < 2; ++channel)
            impulse.setSample(channel, start, 0.5f);
        auto image = [&](float amount, float width, int block, int mode = 1)
        {
            oxygen::StereoImagerModule module;
            setParameter(module.apvts, "WidthMode", static_cast<float>(mode));
            setParameter(module.apvts, "Stereoize", amount);
            setParameter(module.apvts, "StereoizeDelay", delayMs);
            for (const auto* id : { "LowWidth", "LowMidWidth", "HighMidWidth", "HighWidth" })
                setParameter(module.apvts, id, width);
            juce::AudioBuffer<float> output(impulse);
            render(module, output, rate, block);
            return output;
        };
        const auto baseline = image(0, 2, 509);
        const auto neutral = image(100, 1, 17);
        const auto widened = image(100, 2, 251);
        const auto broadband = image(100, 2, 73, 2);
        float maxSide = 0.0f, foldError = 0.0f, delayError = 0.0f;
        for (int n = 0; n < samples; ++n)
        {
            const float left = widened.getSample(0, n), right = widened.getSample(1, n);
            const float side = 0.5f * (left - right);
            const float dry = baseline.getSample(0, n);
            const float nearMid = n >= delay ? baseline.getSample(0, n - delay) : 0.0f;
            const float farMid = n > delay ? baseline.getSample(0, n - delay - 1) : 0.0f;
            const float expectedSide = nearMid + fraction * (farMid - nearMid);
            const float rawMid = n == start ? 0.5f : 0.0f;
            const float rawSide = (n == start + delay ? 0.5f * (1.0f - fraction) : 0.0f)
                                + (n == start + delay + 1 ? 0.5f * fraction : 0.0f);
            if (!(std::abs(broadband.getSample(0, n) - (rawMid + rawSide)) < 2.0e-6f
                  && std::abs(broadband.getSample(1, n) - (rawMid - rawSide)) < 2.0e-6f))
                throw std::runtime_error("Broadband impulse differs from the measured delayed side");
            maxSide = juce::jmax(maxSide, std::abs(side));
            foldError = juce::jmax(foldError, std::abs(0.5f * (left + right) - dry));
            delayError = juce::jmax(delayError, std::abs(side - expectedSide));
            if (!(std::abs(neutral.getSample(0, n) - neutral.getSample(1, n)) < 1.0e-7f))
                throw std::runtime_error("Stereoize widened a neutral band");
        }
        if (!(maxSide > 0.05f && foldError < 1.0e-6f && delayError < 1.0e-4f))
            throw std::runtime_error("Delayed-side width or mono fold-down failed");
        std::cout << "Stereoize at " << rate << " Hz: folded peak error " << foldError
                  << ", delayed-side peak error " << delayError << "\n";
    }
    void testDirectWidth()
    {
        constexpr int rate = 48000;
        juce::AudioBuffer<float> input(2, rate);
        for (int n = 0; n < rate; ++n)
        {
            const double phase = juce::MathConstants<double>::twoPi * n / rate;
            const float mid = static_cast<float>(0.24 * std::sin(997.0 * phase));
            const float side = static_cast<float>(0.035 * std::sin(733.0 * phase));
            input.setSample(0, n, mid + side);
            input.setSample(1, n, mid - side);
        }

        for (const float width : { 0.0f, 0.5f, 1.0f, 1.25f, 1.5f, 2.0f })
        {
            oxygen::StereoImagerModule module;
            setParameter(module.apvts, "WidthMode", 1);
            for (const auto* id : { "LowWidth", "LowMidWidth", "HighMidWidth", "HighWidth" })
                setParameter(module.apvts, id, width);
            juce::AudioBuffer<float> out(input);
            render(module, out, rate, 256);
            double mid2 = 0.0, side2 = 0.0;
            for (int n = rate / 2; n < rate; ++n)
            {
                const double l = out.getSample(0, n), r = out.getSample(1, n);
                mid2 += 0.25 * (l + r) * (l + r);
                side2 += 0.25 * (l - r) * (l - r);
            }
            const double midGain = std::sqrt(4.0 * mid2 / rate) / 0.24;
            const double sideGain = std::sqrt(4.0 * side2 / rate) / 0.035;
            if (!(std::abs(midGain - 1.0) < 2.0e-4 && std::abs(sideGain - width) < 2.0e-4))
                throw std::runtime_error("Direct M/S width differs from measured transfer");
        }
        // Bypassing immediately after an impulse must not replay the old delay
        // when the host resumes at a later position in a silent region.
        oxygen::StereoImagerModule imager;
        setParameter(imager.apvts, "WidthMode", 2);
        setParameter(imager.apvts, "LowWidth", 2);
        setParameter(imager.apvts, "Stereoize", 100);
        imager.setPlayConfigDetails(2, 2, rate, 64);
        imager.prepareToPlay(rate, 64);
        juce::MidiBuffer midi;
        juce::AudioBuffer<float> block(2, 64);
        block.clear();
        block.setSample(0, 0, 0.5f);
        block.setSample(1, 0, 0.5f);
        imager.processBlock(block, midi);
        block.clear();
        imager.processBlockBypassed(block, midi);
        for (int i = 0; i < 12; ++i)
        {
            imager.processBlock(block, midi);
            if (!(block.getMagnitude(0, block.getNumSamples()) == 0.0f))
                throw std::runtime_error("Stereoize replayed delayed audio after bypass");
        }

        std::cout << "PASS direct M/S width law and fold-down at six settings\n";
    }

}

void runDynamicsReferenceTests()
{
    testMeasuredCompression();
    testDirectWidth();
    for (const double rate : { 44100.0, 48000.0, 96000.0 })
    {
        testDetectorAndParallel(rate);
        testStereoize(rate);
    }
}
