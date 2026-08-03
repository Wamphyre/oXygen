#include "MaximizerModule.h"
#include "../GUI/MaximizerEditor.h"
#include <array>
#include <cmath>

namespace oxygen
{
    namespace
    {
        template <typename SampleType>
        struct MaximizerModeTuning
        {
            SampleType clipHeadroomOffsetDb = static_cast<SampleType>(8.0);
            SampleType clipOnsetFraction = static_cast<SampleType>(0.82);
            SampleType releaseScale = 1;
            SampleType adaptiveReleaseMinScale = static_cast<SampleType>(0.45);
            SampleType detectorBias = 1;
            SampleType safetyMarginDb = static_cast<SampleType>(0.42);
        };

        template <typename SampleType>
        MaximizerModeTuning<SampleType> modeTuning(int modeIndex)
        {
            switch (static_cast<MaximizerModule::Mode>(modeIndex))
            {
                case MaximizerModule::Mode::Loud:
                    return { static_cast<SampleType>(-0.18), static_cast<SampleType>(0.24),
                             static_cast<SampleType>(0.84), static_cast<SampleType>(0.30),
                             static_cast<SampleType>(1.0), static_cast<SampleType>(0.35) };
                case MaximizerModule::Mode::Safe:
                    return { static_cast<SampleType>(4.0), static_cast<SampleType>(0.75),
                             static_cast<SampleType>(1.22), static_cast<SampleType>(0.68),
                             static_cast<SampleType>(1.015), static_cast<SampleType>(0.50) };
                case MaximizerModule::Mode::Transparent:
                default:
                    return {};
            }
        }

        template <typename SampleType>
        MaximizerModeTuning<SampleType> interpolateTuning(SampleType morph)
        {
            const auto lower = juce::jlimit(0, 2, static_cast<int>(std::floor(morph)));
            const auto upper = juce::jlimit(0, 2, lower + 1);
            const auto amount = juce::jlimit(static_cast<SampleType>(0), static_cast<SampleType>(1),
                                             morph - static_cast<SampleType>(lower));
            const auto a = modeTuning<SampleType>(lower);
            const auto b = modeTuning<SampleType>(upper);
            const auto mix = [amount](SampleType x, SampleType y) { return x + amount * (y - x); };
            return { mix(a.clipHeadroomOffsetDb, b.clipHeadroomOffsetDb),
                     mix(a.clipOnsetFraction, b.clipOnsetFraction),
                     mix(a.releaseScale, b.releaseScale),
                     mix(a.adaptiveReleaseMinScale, b.adaptiveReleaseMinScale),
                     mix(a.detectorBias, b.detectorBias),
                     mix(a.safetyMarginDb, b.safetyMarginDb) };
        }

        template <typename SampleType>
        SampleType timeCoefficient(double sampleRate, SampleType milliseconds)
        {
            if (sampleRate <= 0.0 || milliseconds <= static_cast<SampleType>(0))
                return static_cast<SampleType>(0);
            return std::exp(static_cast<SampleType>(-1)
                            / (static_cast<SampleType>(0.001 * sampleRate) * milliseconds));
        }

        template <typename SampleType>
        SampleType computeHybridClipHeadroomDb(SampleType driveDb, SampleType releaseMs)
        {
            const auto driveHeadroom = juce::jmap(juce::jlimit(static_cast<SampleType>(0),
                                                               static_cast<SampleType>(12), driveDb),
                                                   static_cast<SampleType>(0), static_cast<SampleType>(12),
                                                   static_cast<SampleType>(1.8), static_cast<SampleType>(0.7));
            const auto releaseTrim = juce::jmap(juce::jlimit(static_cast<SampleType>(40),
                                                              static_cast<SampleType>(220), releaseMs),
                                                 static_cast<SampleType>(40), static_cast<SampleType>(220),
                                                 static_cast<SampleType>(-0.12), static_cast<SampleType>(0.18));
            return juce::jlimit(static_cast<SampleType>(0.5), static_cast<SampleType>(2.2),
                                driveHeadroom + releaseTrim);
        }

        template <typename SampleType>
        SampleType softSaturateToCeiling(SampleType sample, SampleType onset, SampleType ceiling)
        {
            const auto safeCeiling = juce::jmax(static_cast<SampleType>(1.0e-9), ceiling);
            const auto safeOnset = juce::jlimit(static_cast<SampleType>(0),
                                                safeCeiling - static_cast<SampleType>(1.0e-9), onset);
            const auto magnitude = std::abs(sample);
            if (magnitude <= safeOnset)
                return sample;

            const auto range = juce::jmax(static_cast<SampleType>(1.0e-9), safeCeiling - safeOnset);
            const auto normalised = (magnitude - safeOnset) / range;
            const auto shaped = safeOnset + range * std::tanh(normalised);
            return std::copysign(juce::jmin(shaped, safeCeiling), sample);
        }

        template <typename SampleType>
        SampleType interpolatedPeak(SampleType previous, SampleType current)
        {
            // The FIR stage already reconstructs at 4x. These intermediate
            // points add a conservative guard between reconstructed samples.
            auto peak = juce::jmax(std::abs(previous), std::abs(current));
            peak = juce::jmax(peak,
                std::abs(previous + static_cast<SampleType>(0.25) * (current - previous)));
            peak = juce::jmax(peak,
                std::abs(previous + static_cast<SampleType>(0.50) * (current - previous)));
            return juce::jmax(peak,
                std::abs(previous + static_cast<SampleType>(0.75) * (current - previous)));
        }
    }

    MaximizerModule::MaximizerModule()
        : MasteringModule("Maximizer"),
          apvts(*this, nullptr, "Parameters", createParameterLayout())
    {
    }

    MaximizerModule::~MaximizerModule() = default;

    juce::AudioProcessorValueTreeState::ParameterLayout MaximizerModule::createParameterLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            "Threshold", "Threshold", juce::NormalisableRange<float>(-60.0f, 0.0f, 0.1f), -0.1f));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            "Ceiling", "Ceiling", juce::NormalisableRange<float>(-60.0f, 0.0f, 0.1f), -0.1f));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            "Release", "Release", juce::NormalisableRange<float>(1.0f, 500.0f, 0.1f, 0.5f), 10.0f));
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            "Mode", "Mode", juce::StringArray { "Transparent", "Loud", "Safe" }, 0));
        layout.add(std::make_unique<juce::AudioParameterBool>("Bypass", "Bypass", false));
        return layout;
    }

    void MaximizerModule::prepareToPlay(double sampleRate, int samplesPerBlock)
    {
        prepareState(floatState, sampleRate, samplesPerBlock);
        prepareState(doubleState, sampleRate, samplesPerBlock);
        setLatencySamples(floatState.totalLatencySamples);
    }

    template <typename SampleType>
    void MaximizerModule::prepareState(DspState<SampleType>& state, double sampleRate, int samplesPerBlock)
    {
        state.sampleRate = sampleRate;
        state.maximumBlockSize = juce::jmax(1, samplesPerBlock);
        state.oversampling.reset();
        state.oversampling.initProcessing(static_cast<size_t>(state.maximumBlockSize));
        state.oversampledRate = sampleRate * static_cast<double>(state.oversampling.getOversamplingFactor());
        state.oversampledLookaheadSamples = juce::jmax(1, juce::roundToInt(
            state.oversampledRate * lookaheadTimeMs * 0.001));

        const auto lookaheadBaseSamples = juce::jmax(1, juce::roundToInt(sampleRate * lookaheadTimeMs * 0.001));
        const auto oversamplingLatency = juce::roundToInt(state.oversampling.getLatencyInSamples());
        state.totalLatencySamples = lookaheadBaseSamples + oversamplingLatency;

        const auto channels = static_cast<int>(maxSupportedChannels);
        state.lookaheadDelay.setSize(channels, state.oversampledLookaheadSamples + 1, false, true, false);
        state.latencyDelay.setSize(channels, state.totalLatencySamples + 1, false, true, false);
        state.alignedDry.setSize(channels, state.maximumBlockSize, false, true, false);
        state.minimumCapacity = state.oversampledLookaheadSamples + 3;
        state.minimumValues.assign(static_cast<size_t>(state.minimumCapacity), static_cast<SampleType>(1));
        state.minimumIndices.assign(static_cast<size_t>(state.minimumCapacity), 0);
        state.previousDrivenSamples.assign(maxSupportedChannels, static_cast<SampleType>(0));

        state.inputDrive.reset(state.oversampledRate, parameterSmoothingMs * 0.001);
        state.ceilingGain.reset(state.oversampledRate, parameterSmoothingMs * 0.001);
        state.releaseMs.reset(state.oversampledRate, 0.04);
        state.modeMorph.reset(state.oversampledRate, 0.04);
        state.bypass.prepare(sampleRate);
        updateTargets(state, true);
        resetState(state);
    }

    template <typename SampleType>
    void MaximizerModule::resetState(DspState<SampleType>& state)
    {
        state.oversampling.reset();
        state.lookaheadDelay.clear();
        state.latencyDelay.clear();
        state.alignedDry.clear();
        std::fill(state.minimumValues.begin(), state.minimumValues.end(), static_cast<SampleType>(1));
        std::fill(state.minimumIndices.begin(), state.minimumIndices.end(), 0);
        std::fill(state.previousDrivenSamples.begin(), state.previousDrivenSamples.end(), static_cast<SampleType>(0));
        state.currentGain = static_cast<SampleType>(1);
        state.shortPower = 0;
        state.longPower = 0;
        state.lookaheadWritePosition = 0;
        state.latencyWritePosition = 0;
        state.minimumHead = 0;
        state.minimumTail = 0;
        state.sampleCounter = 0;
    }

    template <typename SampleType>
    void MaximizerModule::updateTargets(DspState<SampleType>& state, bool snap)
    {
        const auto thresholdDb = static_cast<SampleType>(juce::jlimit(
            -60.0f, 0.0f, apvts.getRawParameterValue("Threshold")->load()));
        const auto ceilingDb = static_cast<SampleType>(juce::jlimit(
            -60.0f, 0.0f, apvts.getRawParameterValue("Ceiling")->load()));
        const auto release = static_cast<SampleType>(juce::jlimit(
            1.0f, 500.0f, apvts.getRawParameterValue("Release")->load()));
        const auto mode = static_cast<SampleType>(juce::jlimit(
            0, 2, juce::roundToInt(apvts.getRawParameterValue("Mode")->load())));
        const auto drive = juce::Decibels::decibelsToGain(-thresholdDb);
        const auto ceiling = juce::Decibels::decibelsToGain(ceilingDb);

        if (snap)
        {
            state.inputDrive.setCurrentAndTargetValue(drive);
            state.ceilingGain.setCurrentAndTargetValue(ceiling);
            state.releaseMs.setCurrentAndTargetValue(release);
            state.modeMorph.setCurrentAndTargetValue(mode);
        }
        else
        {
            state.inputDrive.setTargetValue(drive);
            state.ceilingGain.setTargetValue(ceiling);
            state.releaseMs.setTargetValue(release);
            state.modeMorph.setTargetValue(mode);
        }
        state.bypass.setBypassed(apvts.getRawParameterValue("Bypass")->load() > 0.5f);
    }

    template <typename SampleType>
    void MaximizerModule::renderLatencyMatchedDry(const juce::AudioBuffer<SampleType>& input,
                                                   DspState<SampleType>& state)
    {
        const int numChannels = input.getNumChannels();
        const int numSamples = input.getNumSamples();
        const int delaySize = state.latencyDelay.getNumSamples();
        for (int sample = 0; sample < numSamples; ++sample)
        {
            const int readPosition = (state.latencyWritePosition + 1) % delaySize;
            for (int channel = 0; channel < numChannels; ++channel)
            {
                auto* delay = state.latencyDelay.getWritePointer(channel);
                delay[state.latencyWritePosition] = input.getSample(channel, sample);
                state.alignedDry.setSample(channel, sample, delay[readPosition]);
            }
            state.latencyWritePosition = readPosition;
        }
    }

    template <typename SampleType>
    void MaximizerModule::pushMinimum(DspState<SampleType>& state, SampleType value)
    {
        const auto next = [&state](int position) { return (position + 1) % state.minimumCapacity; };
        const auto previous = [&state](int position)
        {
            return (position + state.minimumCapacity - 1) % state.minimumCapacity;
        };

        while (state.minimumHead != state.minimumTail)
        {
            const int back = previous(state.minimumTail);
            if (state.minimumValues[static_cast<size_t>(back)] < value)
                break;
            state.minimumTail = back;
        }

        state.minimumValues[static_cast<size_t>(state.minimumTail)] = value;
        state.minimumIndices[static_cast<size_t>(state.minimumTail)] = state.sampleCounter;
        state.minimumTail = next(state.minimumTail);

        const auto oldestAllowed = state.sampleCounter - state.oversampledLookaheadSamples;
        while (state.minimumHead != state.minimumTail
               && state.minimumIndices[static_cast<size_t>(state.minimumHead)] < oldestAllowed)
            state.minimumHead = next(state.minimumHead);
    }

    void MaximizerModule::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
    {
        processBlockInternal(buffer, floatState);
    }

    void MaximizerModule::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer&)
    {
        processBlockInternal(buffer, doubleState);
    }

    template <typename SampleType>
    void MaximizerModule::processBlockInternal(juce::AudioBuffer<SampleType>& buffer,
                                                DspState<SampleType>& state)
    {
        const int numChannels = buffer.getNumChannels();
        const int numSamples = buffer.getNumSamples();
        if (numChannels == 0 || numSamples == 0)
            return;

        // Hosts should honour the prepared maximum block size. This guarded
        // resize only handles non-conforming hosts and is not used normally.
        if (numSamples > state.alignedDry.getNumSamples())
            state.alignedDry.setSize(static_cast<int>(maxSupportedChannels), numSamples, false, true, true);

        updateTargets(state, false);
        renderLatencyMatchedDry(buffer, state);

        juce::dsp::AudioBlock<SampleType> baseBlock(buffer);
        auto oversampledBlock = state.oversampling.processSamplesUp(baseBlock);
        const int oversampledSamples = static_cast<int>(oversampledBlock.getNumSamples());
        const int delaySize = state.lookaheadDelay.getNumSamples();
        const auto shortCoeff = timeCoefficient(state.oversampledRate, static_cast<SampleType>(12));
        const auto longCoeff = timeCoefficient(state.oversampledRate, static_cast<SampleType>(180));

        std::array<SampleType*, maxSupportedChannels> oversampledChannels {};
        for (int channel = 0; channel < numChannels; ++channel)
            oversampledChannels[static_cast<size_t>(channel)] = oversampledBlock.getChannelPointer(
                static_cast<size_t>(channel));

        for (int sample = 0; sample < oversampledSamples; ++sample)
        {
            const auto drive = state.inputDrive.getNextValue();
            const auto userCeiling = state.ceilingGain.getNextValue();
            const auto release = state.releaseMs.getNextValue();
            const auto tuning = interpolateTuning(state.modeMorph.getNextValue());
            const auto driveDb = juce::jmax(static_cast<SampleType>(0),
                juce::Decibels::gainToDecibels(juce::jmax(drive, static_cast<SampleType>(1.0e-12))));
            const auto clipHeadroomDb = juce::jlimit(static_cast<SampleType>(0.35),
                                                     static_cast<SampleType>(12.0),
                computeHybridClipHeadroomDb(driveDb, release * tuning.releaseScale)
                    + tuning.clipHeadroomOffsetDb);
            const auto stageCeiling = userCeiling * juce::Decibels::decibelsToGain(clipHeadroomDb);
            const auto clipOnset = juce::jmin(stageCeiling - static_cast<SampleType>(1.0e-9),
                userCeiling * juce::Decibels::decibelsToGain(clipHeadroomDb * tuning.clipOnsetFraction));
            const auto detectorCeiling = userCeiling
                                       * juce::Decibels::decibelsToGain(-tuning.safetyMarginDb);

            SampleType detectorPeak = 0;
            for (int channel = 0; channel < numChannels; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                const auto driven = oversampledChannels[index][sample] * drive;
                const auto shaped = softSaturateToCeiling(driven, clipOnset, stageCeiling);
                state.lookaheadDelay.setSample(channel, state.lookaheadWritePosition, shaped);
                detectorPeak = juce::jmax(detectorPeak,
                    interpolatedPeak(state.previousDrivenSamples[index], shaped));
                state.previousDrivenSamples[index] = shaped;
            }
            detectorPeak *= tuning.detectorBias;

            const auto targetGain = detectorPeak > detectorCeiling
                                  ? detectorCeiling / juce::jmax(detectorPeak, static_cast<SampleType>(1.0e-12))
                                  : static_cast<SampleType>(1);
            pushMinimum(state, juce::jlimit(static_cast<SampleType>(0), static_cast<SampleType>(1), targetGain));
            const auto windowGain = state.minimumValues[static_cast<size_t>(state.minimumHead)];

            const auto power = detectorPeak * detectorPeak;
            state.shortPower = shortCoeff * state.shortPower + (static_cast<SampleType>(1) - shortCoeff) * power;
            state.longPower = longCoeff * state.longPower + (static_cast<SampleType>(1) - longCoeff) * power;
            const auto shortRms = std::sqrt(juce::jmax(state.shortPower, static_cast<SampleType>(1.0e-20)));
            const auto longRms = std::sqrt(juce::jmax(state.longPower, static_cast<SampleType>(1.0e-20)));
            const auto transientRatio = juce::jlimit(static_cast<SampleType>(0), static_cast<SampleType>(1),
                (shortRms / juce::jmax(longRms, static_cast<SampleType>(1.0e-10))
                    - static_cast<SampleType>(1)) / static_cast<SampleType>(2.5));
            const auto reduction = juce::jlimit(static_cast<SampleType>(0), static_cast<SampleType>(1),
                                                 static_cast<SampleType>(1) - windowGain);
            const auto programScale = juce::jlimit(tuning.adaptiveReleaseMinScale,
                                                   static_cast<SampleType>(1.35),
                static_cast<SampleType>(1.10)
                  - transientRatio * (static_cast<SampleType>(1.10) - tuning.adaptiveReleaseMinScale)
                  + reduction * static_cast<SampleType>(0.25));
            const auto releaseCoeff = timeCoefficient(state.oversampledRate,
                juce::jmax(static_cast<SampleType>(1), release * tuning.releaseScale * programScale));

            if (windowGain < state.currentGain)
            {
                // The gain minimum becomes visible a full lookahead interval
                // before the corresponding audio sample. Use that time to make
                // a very fast, continuous attack instead of a discontinuous
                // gain step that would create new inter-sample overshoots.
                const auto attackMs = static_cast<SampleType>(0.32);
                const auto attackCoeff = timeCoefficient(state.oversampledRate, attackMs);
                state.currentGain = windowGain + (state.currentGain - windowGain) * attackCoeff;
            }
            else
                state.currentGain = windowGain + (state.currentGain - windowGain) * releaseCoeff;

            const int readPosition = (state.lookaheadWritePosition + 1) % delaySize;
            for (int channel = 0; channel < numChannels; ++channel)
            {
                const auto output = state.lookaheadDelay.getSample(channel, readPosition)
                                  * state.currentGain;
                oversampledChannels[static_cast<size_t>(channel)][sample]
                    = std::isfinite(output) ? output : static_cast<SampleType>(0);
            }

            state.lookaheadWritePosition = readPosition;
            ++state.sampleCounter;
        }

        state.oversampling.processSamplesDown(baseBlock);

        for (int sample = 0; sample < numSamples; ++sample)
        {
            const auto wetMix = state.bypass.getNextWetMix();
            for (int channel = 0; channel < numChannels; ++channel)
            {
                const auto dry = state.alignedDry.getSample(channel, sample);
                const auto wet = buffer.getSample(channel, sample);
                const auto output = dry + wetMix * (wet - dry);
                buffer.setSample(channel, sample,
                    std::isfinite(output) ? output : static_cast<SampleType>(0));
            }
        }
    }

    juce::AudioProcessorEditor* MaximizerModule::createEditor()
    {
        return new MaximizerEditor(*this, apvts);
    }
}
