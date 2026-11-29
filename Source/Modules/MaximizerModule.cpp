#include "MaximizerModule.h"
#include "../GUI/MaximizerEditor.h"
#include <array>
#include <cmath>

namespace oxygen
{
    namespace
    {
        struct MaximizerModeTuning
        {
            float clipHeadroomOffsetDb = 0.0f;
            float clipOnsetFraction = 0.38f;
            float releaseScale = 1.0f;
            float adaptiveReleaseMinScale = 0.45f;
            float detectorBias = 1.0f;
        };

        MaximizerModeTuning getModeTuning(int modeIndex)
        {
            switch (static_cast<MaximizerModule::Mode>(modeIndex))
            {
                case MaximizerModule::Mode::Loud:
                    return { -0.18f, 0.24f, 0.84f, 0.30f, 1.0f };

                case MaximizerModule::Mode::Safe:
                    return { 0.40f, 0.58f, 1.22f, 0.68f, 1.02f };

                case MaximizerModule::Mode::Transparent:
                default:
                    return {};
            }
        }

        float decibelsToGainSafe(float db)
        {
            const float gain = juce::Decibels::decibelsToGain(db);
            return std::isfinite(gain) ? gain : 1.0f;
        }

        float computeReleaseCoefficient(double sampleRate, float releaseMs)
        {
            if (sampleRate <= 0.0 || releaseMs <= 0.0f)
                return 0.0f;

            return std::exp(-1.0f / (0.001f * releaseMs * (float) sampleRate));
        }

        float computeAdaptiveReleaseCoefficient(double sampleRate,
                                               float releaseMs,
                                               float currentGain,
                                               float windowGain,
                                               float minimumScale)
        {
            const float gainReduction = juce::jlimit(0.0f, 1.0f, 1.0f - juce::jmin(currentGain, windowGain));
            const float releaseScale = juce::jmap(gainReduction, 0.0f, 1.0f, 1.0f, minimumScale);
            return computeReleaseCoefficient(sampleRate, juce::jmax(1.0f, releaseMs * releaseScale));
        }

        float computeHybridClipHeadroomDb(float driveDb, float releaseMs)
        {
            const float driveHeadroomDb = juce::jmap(juce::jlimit(0.0f, 12.0f, driveDb),
                                                     0.0f, 12.0f,
                                                     1.8f, 0.7f);
            const float releaseTrimDb = juce::jmap(juce::jlimit(40.0f, 220.0f, releaseMs),
                                                   40.0f, 220.0f,
                                                   -0.12f, 0.18f);
            return juce::jlimit(0.5f, 2.2f, driveHeadroomDb + releaseTrimDb);
        }

        float softSaturateToCeiling(float sample, float onset, float ceiling)
        {
            const float safeCeiling = juce::jmax(1.0e-5f, ceiling);
            const float safeOnset = juce::jlimit(0.0f, safeCeiling - 1.0e-6f, onset);
            const float absSample = std::abs(sample);

            if (absSample <= safeOnset || safeCeiling <= safeOnset)
                return sample;

            const float normalized = (absSample - safeOnset) / juce::jmax(1.0e-6f, safeCeiling - safeOnset);
            const float saturated = safeOnset + ((safeCeiling - safeOnset) * std::tanh(normalized));
            return std::copysign(juce::jmin(saturated, safeCeiling), sample);
        }
    }


    MaximizerModule::MaximizerModule()
        : MasteringModule("Maximizer"),
          apvts(*this, nullptr, "Parameters", createParameterLayout())
    {
    }

    MaximizerModule::~MaximizerModule()
    {
    }

    juce::AudioProcessorValueTreeState::ParameterLayout MaximizerModule::createParameterLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;

        layout.add(std::make_unique<juce::AudioParameterFloat>("Threshold", "Threshold",
            juce::NormalisableRange<float>(-60.0f, 0.0f, 0.1f), -0.1f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("Ceiling", "Ceiling",
            juce::NormalisableRange<float>(-60.0f, 0.0f, 0.1f), -0.1f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("Release", "Release",
            juce::NormalisableRange<float>(1.0f, 500.0f, 0.1f, 0.5f), 10.0f));
        layout.add(std::make_unique<juce::AudioParameterChoice>("Mode", "Mode",
            juce::StringArray { "Transparent", "Loud", "Safe" }, 0));

        layout.add(std::make_unique<juce::AudioParameterBool>("Bypass", "Bypass", false));
        layout.add(std::make_unique<juce::AudioParameterFloat>("SoftClip", "Soft Clip",
            juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 0.0f));

        return layout;
    }

    void MaximizerModule::prepareToPlay(double sampleRate, int samplesPerBlock)
    {
        preparedBlockSize = juce::jmax(1, samplesPerBlock);
        oversampling.reset();
        oversampling.initProcessing((size_t) preparedBlockSize);
        detectorOversampling.initProcessing((size_t) preparedBlockSize);

        const auto oversamplingFactor = (int) oversampling.getOversamplingFactor();
        processingRate = sampleRate;
        const auto oversampledRate = sampleRate * oversamplingFactor;
        const int firLatency = juce::roundToInt(oversampling.getLatencyInSamples());
        // The complete FIR round-trip bounds the interpolation delay of the
        // second detector. Reserve that much of the lookahead for peak detection.
        const int lookaheadSamples = juce::jmax(firLatency + 1, juce::roundToInt(sampleRate * lookaheadTimeMs * 0.001));
        const int bufferSize = lookaheadSamples + 1;
        delayBuffer.setSize((int) maxSupportedChannels, bufferSize);
        gainReductionMinimum.prepare((size_t) bufferSize);
        gainHistory.resize((size_t) (bufferSize - firLatency));
        inverseWindowSize = 1.0 / (double) gainHistory.size();
        blockCeilings.resize((size_t) preparedBlockSize);
        clipDryDelay.setSize((int) maxSupportedChannels, firLatency + 1);
        clipScratch.setSize((int) maxSupportedChannels, preparedBlockSize);

        inputDriveSmoothed.reset(sampleRate, parameterSmoothingMs * 0.001);
        ceilingGainSmoothed.reset(sampleRate, parameterSmoothingMs * 0.001);
        clipMixSmoothed.reset(sampleRate, parameterSmoothingMs * 0.001);
        clipOnsetSmoothed.reset(oversampledRate, parameterSmoothingMs * 0.001);
        clipCeilingSmoothed.reset(oversampledRate, parameterSmoothingMs * 0.001);
        wetMix.reset(sampleRate, 0.01);
        totalLatencySamples = lookaheadSamples + firLatency;
        bypassDelayBuffer.setSize((int) maxSupportedChannels, totalLatencySamples + 1);
        dryScratch.setSize((int) maxSupportedChannels, preparedBlockSize);
        setLatencySamples(totalLatencySamples);
        reset();
    }

    void MaximizerModule::reset()
    {
        if (preparedBlockSize == 0)
            return;
        bypassDelayBuffer.clear();
        bypassDelayWritePosition = 0;
        wetSuspended = apvts.getRawParameterValue("Bypass")->load() > 0.5f;
        wetMix.setCurrentAndTargetValue(wetSuspended ? 0.0f : 1.0f);
        warmupRemaining = 0;

        resetLimiterState();
        updateParameters();

        inputDriveSmoothed.setCurrentAndTargetValue(inputDriveSmoothed.getTargetValue());
        ceilingGainSmoothed.setCurrentAndTargetValue(ceilingGainSmoothed.getTargetValue());
        clipMixSmoothed.setCurrentAndTargetValue(clipMixSmoothed.getTargetValue());
        clipOnsetSmoothed.setCurrentAndTargetValue(clipOnsetSmoothed.getTargetValue());
        clipCeilingSmoothed.setCurrentAndTargetValue(clipCeilingSmoothed.getTargetValue());
    }

    void MaximizerModule::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
    {
        const int numChannels = buffer.getNumChannels();
        const int numSamples = buffer.getNumSamples();
        if (numChannels == 0 || numChannels > (int) maxSupportedChannels || numSamples == 0 || preparedBlockSize == 0)
            return;

        updateParameters();
        const bool bypassed = apvts.getRawParameterValue("Bypass")->load() > 0.5f;
        for (int offset = 0; offset < numSamples;)
        {
            const int size = juce::jmin(preparedBlockSize, numSamples - offset);
            juce::AudioBuffer<float> chunk(buffer.getArrayOfWritePointers(), numChannels, offset, size);
            processChunk(chunk, bypassed);
            offset += size;
        }
    }

    void MaximizerModule::processChunk(juce::AudioBuffer<float>& buffer, bool bypassed)
    {
        if (bypassed && wetMix.getCurrentValue() <= 0.0f)
        {
            wetSuspended = true;
            processBypassDelay(buffer, &buffer);
            return;
        }
        if (wetSuspended)
        {
            // Refill the lookahead and FIR histories before blending in the new audio.
            resetLimiterState();
            warmupRemaining = totalLatencySamples + juce::roundToInt(oversampling.getLatencyInSamples());
            wetSuspended = false;
        }
        wetMix.setTargetValue(bypassed || warmupRemaining > 0 ? 0.0f : 1.0f);
        const bool needsDry = wetMix.getCurrentValue() < 1.0f || bypassed;
        processBypassDelay(buffer, needsDry ? &dryScratch : nullptr);
        processWet(buffer);
        if (needsDry)
        {
            for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
            {
                const float wet = wetMix.getNextValue();
                for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                {
                    const float dry = dryScratch.getSample(ch, sample);
                    buffer.setSample(ch, sample, dry + wet * (buffer.getSample(ch, sample) - dry));
                }
                if (warmupRemaining > 0 && --warmupRemaining == 0 && !bypassed)
                    wetMix.setTargetValue(1.0f);
            }
        }
    }

    void MaximizerModule::processWet(juce::AudioBuffer<float>& buffer)
    {
        const int numChannels = buffer.getNumChannels();
        const int numSamples = buffer.getNumSamples();
        juce::dsp::AudioBlock<float> outputBlock(buffer);
        constexpr int factor = 1 << oversamplingFactorExponent;
        const auto modeTuning = getModeTuning(lastModeIndex);
        const float effectiveRelease = juce::jmax(1.0f, lastRelease * modeTuning.releaseScale);
        for (int n = 0; n < numSamples; ++n)
        {
            const float drive = inputDriveSmoothed.getNextValue();
            blockCeilings[(size_t) n] = ceilingGainSmoothed.getNextValue();
            for (int ch = 0; ch < numChannels; ++ch)
                buffer.setSample(ch, n, buffer.getSample(ch, n) * drive);
        }

        const bool clipping = clipMixSmoothed.getTargetValue() > 0.0f || clipMixSmoothed.isSmoothing();
        if (clipping)
        {
            if (clipSuspended)
            {
                oversampling.reset();
                clipWarmupRemaining = 2 * clipDryDelay.getNumSamples();
            }
            auto up = oversampling.processSamplesUp(outputBlock);
            for (size_t n = 0; n < up.getNumSamples(); ++n)
            {
                const float onset = clipOnsetSmoothed.getNextValue();
                const float ceiling = clipCeilingSmoothed.getNextValue();
                for (int ch = 0; ch < numChannels; ++ch)
                {
                    auto& x = up.getChannelPointer((size_t) ch)[n];
                    x = softSaturateToCeiling(x, onset, ceiling);
                }
            }
            juce::AudioBuffer<float> activeScratch(clipScratch.getArrayOfWritePointers(), numChannels, numSamples);
            juce::dsp::AudioBlock<float> clipped(activeScratch);
            oversampling.processSamplesDown(clipped);
        }
        else
        {
            clipOnsetSmoothed.skip(numSamples * factor);
            clipCeilingSmoothed.skip(numSamples * factor);
        }
        clipSuspended = !clipping;

        for (int n = 0; n < numSamples; ++n)
        {
            const int read = clipDelayPosition + 1 == clipDryDelay.getNumSamples() ? 0 : clipDelayPosition + 1;
            float mix = 0.0f;
            if (clipWarmupRemaining > 0)
                --clipWarmupRemaining;
            else
                mix = clipMixSmoothed.getNextValue();
            for (int ch = 0; ch < numChannels; ++ch)
            {
                clipDryDelay.setSample(ch, clipDelayPosition, buffer.getSample(ch, n));
                const float dry = clipDryDelay.getSample(ch, read);
                const float combined = mix > 0.0f ? (1.0f - mix) * dry + mix * clipScratch.getSample(ch, n) : dry;
                buffer.setSample(ch, n, std::isfinite(combined) ? combined : 0.0f);
            }
            clipDelayPosition = read;
        }
        // Removing out-of-band clipping harmonics can increase the reconstructed
        // crest. Limit the signal after that filter with an independent 4x detector.
        const auto reconstructed = detectorOversampling.processSamplesUp(outputBlock);
        for (int sample = 0; sample < numSamples; ++sample)
        {
            const float ceilingGain = blockCeilings[(size_t) sample];
            float detectorPeak = 0.0f;
            for (int channel = 0; channel < numChannels; ++channel)
            {
                const float value = buffer.getSample(channel, sample);
                delayBuffer.setSample(channel, delayWritePosition, value);
                detectorPeak = juce::jmax(detectorPeak, std::abs(value));
                const auto* phases = reconstructed.getChannelPointer((size_t) channel) + sample * factor;
                for (int phase = 0; phase < factor; ++phase)
                    detectorPeak = juce::jmax(detectorPeak, std::abs(phases[phase]));
            }
            detectorPeak *= modeTuning.detectorBias;

            const float targetGain = (detectorPeak > ceilingGain && detectorPeak > 0.0f)
                                   ? (ceilingGain / detectorPeak)
                                   : 1.0f;
            const float windowGain = gainReductionMinimum.push(juce::jlimit(0.0f, 1.0f, targetGain));

            if (windowGain < currentGain)
                currentGain = windowGain;
            else if (currentGain < windowGain)
                currentGain = windowGain + (currentGain - windowGain)
                                          * computeAdaptiveReleaseCoefficient(processingRate,
                                                                              effectiveRelease,
                                                                              currentGain,
                                                                              windowGain,
                                                                              modeTuning.adaptiveReleaseMinScale);

            // The moving minimum holds the detected peak through its delayed
            // playback. Average inside that hold to approach its target smoothly.
            auto& oldestGain = gainHistory[gainWritePosition];
            gainSum += (double) currentGain - oldestGain;
            oldestGain = currentGain;
            gainWritePosition = gainWritePosition + 1 == gainHistory.size() ? 0 : gainWritePosition + 1;
            const float envelope = (float) (gainSum * inverseWindowSize);
            const int readPosition = delayWritePosition + 1 == delayBuffer.getNumSamples() ? 0 : delayWritePosition + 1;
            for (int channel = 0; channel < numChannels; ++channel)
            {
                const float outputSample = delayBuffer.getSample(channel, readPosition) * envelope;
                // A descending automated ceiling can overtake audio already in the delay.
                buffer.setSample(channel, sample, std::isfinite(outputSample)
                    ? juce::jlimit(-ceilingGain, ceilingGain, outputSample) : 0.0f);
            }

            delayWritePosition = readPosition;
        }

    }

    void MaximizerModule::updateParameters()
    {
        clipMixSmoothed.setTargetValue(apvts.getRawParameterValue("SoftClip")->load() * 0.01f);
        const float thresh = juce::jlimit(-60.0f, 0.0f, apvts.getRawParameterValue("Threshold")->load());
        const float rel = juce::jlimit(1.0f, 500.0f, apvts.getRawParameterValue("Release")->load());
        const float ceil = juce::jlimit(-60.0f, 0.0f, apvts.getRawParameterValue("Ceiling")->load());
        const int mode = juce::jlimit(0, 2, juce::roundToInt(apvts.getRawParameterValue("Mode")->load()));

        if (std::abs(thresh - lastThreshold) <= 0.001f
            && std::abs(rel - lastRelease) <= 0.001f
            && std::abs(ceil - lastCeiling) <= 0.001f
            && mode == lastModeIndex)
            return;

        lastThreshold = thresh;
        lastRelease = rel;
        lastCeiling = ceil;
        lastModeIndex = mode;

        inputDriveSmoothed.setTargetValue(juce::Decibels::decibelsToGain(-thresh));
        // Reserve headroom for peaks between detector phases and the subsequent gain ramp.
        constexpr float reconstructionMargin = 0.954992586f;
        const float ceiling = juce::Decibels::decibelsToGain(ceil) * reconstructionMargin;
        ceilingGainSmoothed.setTargetValue(ceiling);
        const auto tuning = getModeTuning(mode);
        const float headroom = juce::jlimit(0.35f, 2.6f,
            computeHybridClipHeadroomDb(-thresh, juce::jmax(1.0f, rel * tuning.releaseScale)) + tuning.clipHeadroomOffsetDb);
        clipOnsetSmoothed.setTargetValue(ceiling * decibelsToGainSafe(headroom * tuning.clipOnsetFraction));
        clipCeilingSmoothed.setTargetValue(ceiling * decibelsToGainSafe(headroom));
        if (!std::isfinite(inputDriveSmoothed.getTargetValue()))
            inputDriveSmoothed.setCurrentAndTargetValue(1.0f);
        if (!std::isfinite(ceilingGainSmoothed.getTargetValue()))
            ceilingGainSmoothed.setCurrentAndTargetValue(1.0f);
    }

    void MaximizerModule::resetLimiterState()
    {
        oversampling.reset();
        detectorOversampling.reset();
        clipDryDelay.clear();
        clipDelayPosition = clipWarmupRemaining = 0;
        clipSuspended = false;
        delayBuffer.clear();
        gainReductionMinimum.reset();
        std::fill(gainHistory.begin(), gainHistory.end(), 1.0f);
        gainSum = (double) gainHistory.size();
        currentGain = 1.0f;
        delayWritePosition = 0;
        gainWritePosition = 0;
    }

    void MaximizerModule::processBypassDelay(const juce::AudioBuffer<float>& input, juce::AudioBuffer<float>* delayed)
    {
        const int numChannels = input.getNumChannels();
        const int numSamples = input.getNumSamples();
        if (numChannels == 0 || numSamples == 0 || bypassDelayBuffer.getNumSamples() <= 1)
            return;

        std::array<const float*, maxSupportedChannels> inputPointers {};
        std::array<float*, maxSupportedChannels> outputPointers {};
        std::array<float*, maxSupportedChannels> delayPointers {};

        for (int channel = 0; channel < numChannels; ++channel)
        {
            inputPointers[(size_t) channel] = input.getReadPointer(channel);
            outputPointers[(size_t) channel] = delayed != nullptr ? delayed->getWritePointer(channel) : nullptr;
            delayPointers[(size_t) channel] = bypassDelayBuffer.getWritePointer(channel);
        }

        const int delayBufferSize = bypassDelayBuffer.getNumSamples();
        for (int sample = 0; sample < numSamples; ++sample)
        {
            const int readPosition = bypassDelayWritePosition + 1 == delayBufferSize ? 0 : bypassDelayWritePosition + 1;

            for (int channel = 0; channel < numChannels; ++channel)
            {
                auto* delayData = delayPointers[(size_t) channel];
                delayData[bypassDelayWritePosition] = inputPointers[(size_t) channel][sample];

                if (delayed != nullptr)
                    outputPointers[(size_t) channel][sample] = delayData[readPosition];
            }

            bypassDelayWritePosition = readPosition;
        }
    }

    juce::AudioProcessorEditor* MaximizerModule::createEditor()
    {
        return new MaximizerEditor(*this, apvts);
    }

}
