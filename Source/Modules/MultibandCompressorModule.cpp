#include "MultibandCompressorModule.h"
#include "../GUI/MultibandCompressorEditor.h"
#include <cmath>

namespace oxygen
{
    namespace
    {
        constexpr double parameterSmoothingSeconds = 0.025;
        constexpr double crossoverSmoothingSeconds = 0.040;
        constexpr float minCrossoverSpacingHz = 20.0f;
        constexpr float softKneeWidthDb = 4.5f;

        struct CrossoverSet
        {
            float lowMid = 200.0f;
            float midHigh = 2000.0f;
            float high = 8000.0f;
        };

        CrossoverSet sanitizeCrossovers(float sampleRate, float lowMid, float midHigh, float high)
        {
            const float nyquist = juce::jmax(80.0f, sampleRate * 0.45f);
            CrossoverSet result;
            result.lowMid = juce::jlimit(20.0f, nyquist - 2.0f * minCrossoverSpacingHz, lowMid);
            result.midHigh = juce::jlimit(result.lowMid + minCrossoverSpacingHz,
                                          nyquist - minCrossoverSpacingHz,
                                          midHigh);
            result.high = juce::jlimit(result.midHigh + minCrossoverSpacingHz, nyquist, high);
            return result;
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
        void initialiseSmoother(juce::LinearSmoothedValue<SampleType>& value,
                                double sampleRate,
                                SampleType initial)
        {
            value.reset(sampleRate, parameterSmoothingSeconds);
            value.setCurrentAndTargetValue(initial);
        }

        template <typename SampleType>
        void ensureBufferSize(juce::AudioBuffer<SampleType>& buffer, int channels, int samples)
        {
            if (buffer.getNumChannels() != channels || buffer.getNumSamples() < samples)
                buffer.setSize(channels, samples, false, false, true);
        }
    }

    MultibandCompressorModule::MultibandCompressorModule()
        : MasteringModule("Multiband Comp"),
          apvts(*this, nullptr, "Parameters", createParameterLayout())
    {
    }

    MultibandCompressorModule::~MultibandCompressorModule() = default;

    juce::AudioProcessorValueTreeState::ParameterLayout MultibandCompressorModule::createParameterLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;
        layout.add(std::make_unique<juce::AudioParameterFloat>("LowMidX", "Low-Mid Xover",
            juce::NormalisableRange<float>(20.0f, 1000.0f, 1.0f, 0.5f), 200.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("MidHighX", "Mid-High Xover",
            juce::NormalisableRange<float>(500.0f, 5000.0f, 1.0f, 0.5f), 2000.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("HighX", "High Xover",
            juce::NormalisableRange<float>(2000.0f, 15000.0f, 1.0f, 0.5f), 8000.0f));

        const char* bandNames[] = { "Low", "LowMid", "HighMid", "High" };
        for (const auto* name : bandNames)
        {
            const juce::String prefix(name);
            layout.add(std::make_unique<juce::AudioParameterFloat>(prefix + "Thresh", prefix + " Threshold",
                juce::NormalisableRange<float>(-60.0f, 0.0f, 0.1f), -10.0f));
            layout.add(std::make_unique<juce::AudioParameterFloat>(prefix + "Ratio", prefix + " Ratio",
                juce::NormalisableRange<float>(1.0f, 20.0f, 0.1f), 2.0f));
            layout.add(std::make_unique<juce::AudioParameterFloat>(prefix + "Attack", prefix + " Attack",
                juce::NormalisableRange<float>(0.1f, 100.0f, 0.1f), 10.0f));
            layout.add(std::make_unique<juce::AudioParameterFloat>(prefix + "Release", prefix + " Release",
                juce::NormalisableRange<float>(10.0f, 1000.0f, 1.0f), 100.0f));
            layout.add(std::make_unique<juce::AudioParameterFloat>(prefix + "Gain", prefix + " Gain",
                juce::NormalisableRange<float>(-24.0f, 24.0f, 0.1f), 0.0f));
        }

        layout.add(std::make_unique<juce::AudioParameterBool>("Bypass", "Bypass", false));
        return layout;
    }

    void MultibandCompressorModule::prepareToPlay(double sampleRate, int samplesPerBlock)
    {
        prepareState(floatState, sampleRate, samplesPerBlock);
        prepareState(doubleState, sampleRate, samplesPerBlock);
    }

    template <typename SampleType>
    void MultibandCompressorModule::prepareState(DspState<SampleType>& state,
                                                  double sampleRate,
                                                  int samplesPerBlock)
    {
        state.sampleRate = sampleRate;
        state.maxBlockSize = juce::jmax(1, samplesPerBlock);
        state.numChannels = juce::jmax(1, getTotalNumOutputChannels());

        juce::dsp::ProcessSpec spec { sampleRate,
                                      static_cast<juce::uint32>(state.maxBlockSize),
                                      static_cast<juce::uint32>(state.numChannels) };
        state.crossover.prepare(spec);
        state.dryBuffer.setSize(state.numChannels, state.maxBlockSize);
        for (auto& bandBuffer : state.bandBuffers)
            bandBuffer.setSize(state.numChannels, state.maxBlockSize);

        state.lowMidX.reset(sampleRate, crossoverSmoothingSeconds);
        state.midHighX.reset(sampleRate, crossoverSmoothingSeconds);
        state.highX.reset(sampleRate, crossoverSmoothingSeconds);
        state.bypass.prepare(sampleRate);

        for (auto& band : state.bands)
        {
            band.envelope = 0;
            band.rmsPower = 0;
            initialiseSmoother(band.thresholdDb, sampleRate, static_cast<SampleType>(-10));
            initialiseSmoother(band.ratioSlope, sampleRate, static_cast<SampleType>(0.5));
            initialiseSmoother(band.attackCoeff, sampleRate,
                               timeCoefficient(sampleRate, static_cast<SampleType>(10)));
            initialiseSmoother(band.releaseFastCoeff, sampleRate,
                               timeCoefficient(sampleRate, static_cast<SampleType>(50)));
            initialiseSmoother(band.releaseSlowCoeff, sampleRate,
                               timeCoefficient(sampleRate, static_cast<SampleType>(180)));
            initialiseSmoother(band.makeupGain, sampleRate, static_cast<SampleType>(1));
        }

        updateTargets(state, true);
        state.crossover.setCrossovers(state.lowMidX.getCurrentValue(),
                                      state.midHighX.getCurrentValue(),
                                      state.highX.getCurrentValue());
    }

    void MultibandCompressorModule::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
    {
        processBlockInternal(buffer, floatState);
    }

    void MultibandCompressorModule::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer&)
    {
        processBlockInternal(buffer, doubleState);
    }

    template <typename SampleType>
    void MultibandCompressorModule::updateTargets(DspState<SampleType>& state, bool snap)
    {
        const auto crossovers = sanitizeCrossovers(static_cast<float>(state.sampleRate),
                                                   apvts.getRawParameterValue("LowMidX")->load(),
                                                   apvts.getRawParameterValue("MidHighX")->load(),
                                                   apvts.getRawParameterValue("HighX")->load());

        auto setValue = [snap] (auto& smoother, SampleType value)
        {
            if (snap)
                smoother.setCurrentAndTargetValue(value);
            else
                smoother.setTargetValue(value);
        };

        setValue(state.lowMidX, static_cast<SampleType>(crossovers.lowMid));
        setValue(state.midHighX, static_cast<SampleType>(crossovers.midHigh));
        setValue(state.highX, static_cast<SampleType>(crossovers.high));

        const char* bandNames[] = { "Low", "LowMid", "HighMid", "High" };
        for (int index = 0; index < 4; ++index)
        {
            const juce::String prefix(bandNames[index]);
            const auto threshold = static_cast<SampleType>(juce::jlimit(-60.0f, 0.0f,
                apvts.getRawParameterValue(prefix + "Thresh")->load()));
            const auto ratio = static_cast<SampleType>(juce::jmax(1.0f,
                apvts.getRawParameterValue(prefix + "Ratio")->load()));
            const auto attackMs = static_cast<SampleType>(juce::jlimit(0.1f, 100.0f,
                apvts.getRawParameterValue(prefix + "Attack")->load()));
            const auto releaseMs = static_cast<SampleType>(juce::jlimit(10.0f, 1000.0f,
                apvts.getRawParameterValue(prefix + "Release")->load()));
            const auto makeup = static_cast<SampleType>(juce::Decibels::decibelsToGain(
                apvts.getRawParameterValue(prefix + "Gain")->load()));

            auto& band = state.bands[(size_t) index];
            setValue(band.thresholdDb, threshold);
            setValue(band.ratioSlope, static_cast<SampleType>(1) - static_cast<SampleType>(1) / ratio);
            setValue(band.attackCoeff, timeCoefficient(state.sampleRate, attackMs));
            setValue(band.releaseFastCoeff, timeCoefficient(state.sampleRate,
                juce::jmax(static_cast<SampleType>(2), releaseMs * static_cast<SampleType>(0.45))));
            setValue(band.releaseSlowCoeff, timeCoefficient(state.sampleRate,
                releaseMs * static_cast<SampleType>(1.8)));
            setValue(band.makeupGain, makeup);
        }

        state.bypass.setBypassed(apvts.getRawParameterValue("Bypass")->load() > 0.5f);
    }

    template <typename SampleType>
    void MultibandCompressorModule::processBlockInternal(juce::AudioBuffer<SampleType>& buffer,
                                                          DspState<SampleType>& state)
    {
        const int numChannels = buffer.getNumChannels();
        const int numSamples = buffer.getNumSamples();
        if (numChannels == 0 || numSamples == 0)
            return;

        updateTargets(state, false);
        ensureBufferSize(state.dryBuffer, numChannels, numSamples);
        for (auto& bandBuffer : state.bandBuffers)
            ensureBufferSize(bandBuffer, numChannels, numSamples);

        for (int channel = 0; channel < numChannels; ++channel)
            state.dryBuffer.copyFrom(channel, 0, buffer, channel, 0, numSamples);

        for (int sample = 0; sample < numSamples; ++sample)
        {
            state.crossover.setCrossovers(state.lowMidX.getNextValue(),
                                          state.midHighX.getNextValue(),
                                          state.highX.getNextValue());

            for (int channel = 0; channel < numChannels; ++channel)
            {
                std::array<SampleType, 4> split {};
                state.crossover.processSample(channel, state.dryBuffer.getSample(channel, sample), split);
                for (int band = 0; band < 4; ++band)
                    state.bandBuffers[(size_t) band].setSample(channel, sample, split[(size_t) band]);
            }
        }

        for (int band = 0; band < 4; ++band)
            processBandToDelta(state.bandBuffers[(size_t) band], state.bands[(size_t) band],
                               state.sampleRate, numSamples);

        std::array<SampleType*, 2> outputPointers {};
        std::array<const SampleType*, 2> dryPointers {};
        std::array<std::array<const SampleType*, 4>, 2> deltaPointers {};
        for (int channel = 0; channel < numChannels; ++channel)
        {
            outputPointers[(size_t) channel] = buffer.getWritePointer(channel);
            dryPointers[(size_t) channel] = state.dryBuffer.getReadPointer(channel);
            for (int band = 0; band < 4; ++band)
                deltaPointers[(size_t) channel][(size_t) band]
                    = state.bandBuffers[(size_t) band].getReadPointer(channel);
        }

        for (int sample = 0; sample < numSamples; ++sample)
        {
            const auto wet = state.bypass.getNextWetMix();
            for (int channel = 0; channel < numChannels; ++channel)
            {
                SampleType delta = 0;
                for (int band = 0; band < 4; ++band)
                    delta += deltaPointers[(size_t) channel][(size_t) band][sample];

                const auto value = dryPointers[(size_t) channel][sample] + wet * delta;
                outputPointers[(size_t) channel][sample]
                    = std::isfinite(value) ? value : static_cast<SampleType>(0);
            }
        }
    }

    template <typename SampleType>
    void MultibandCompressorModule::processBandToDelta(juce::AudioBuffer<SampleType>& bandBuffer,
                                                        BandRuntimeState<SampleType>& state,
                                                        double sampleRate,
                                                        int numSamples)
    {
        const int numChannels = bandBuffer.getNumChannels();
        const auto rmsCoeff = timeCoefficient(sampleRate, static_cast<SampleType>(30));

        for (int sample = 0; sample < numSamples; ++sample)
        {
            SampleType peak = 0;
            SampleType meanSquare = 0;
            for (int channel = 0; channel < numChannels; ++channel)
            {
                const auto value = bandBuffer.getSample(channel, sample);
                peak = juce::jmax(peak, std::abs(value));
                meanSquare += value * value;
            }
            meanSquare /= static_cast<SampleType>(juce::jmax(1, numChannels));
            state.rmsPower = rmsCoeff * state.rmsPower + (static_cast<SampleType>(1) - rmsCoeff) * meanSquare;
            const auto rms = std::sqrt(juce::jmax(state.rmsPower, static_cast<SampleType>(1.0e-20)));

            const auto crestDb = juce::Decibels::gainToDecibels(
                juce::jmax(peak / juce::jmax(rms, static_cast<SampleType>(1.0e-10)),
                           static_cast<SampleType>(1.0e-10)));
            const auto transientAmount = juce::jlimit(static_cast<SampleType>(0), static_cast<SampleType>(1),
                                                      (crestDb - static_cast<SampleType>(3)) / static_cast<SampleType>(9));
            const auto detector = rms + transientAmount * (peak - rms);

            const auto attack = state.attackCoeff.getNextValue();
            const auto releaseFast = state.releaseFastCoeff.getNextValue();
            const auto releaseSlow = state.releaseSlowCoeff.getNextValue();
            const auto release = releaseSlow + transientAmount * (releaseFast - releaseSlow);
            const auto coefficient = detector > state.envelope ? attack : release;
            state.envelope = coefficient * state.envelope
                           + (static_cast<SampleType>(1) - coefficient) * detector;

            const auto thresholdDb = state.thresholdDb.getNextValue();
            const auto slope = state.ratioSlope.getNextValue();
            const auto envelopeDb = juce::Decibels::gainToDecibels(
                juce::jmax(state.envelope, static_cast<SampleType>(1.0e-12)));
            const auto overDb = envelopeDb - thresholdDb;
            SampleType reductionDb = 0;

            if (overDb >= static_cast<SampleType>(softKneeWidthDb * 0.5f))
                reductionDb = slope * overDb;
            else if (overDb > static_cast<SampleType>(-softKneeWidthDb * 0.5f))
            {
                const auto knee = overDb + static_cast<SampleType>(softKneeWidthDb * 0.5f);
                reductionDb = slope * knee * knee / static_cast<SampleType>(2.0f * softKneeWidthDb);
            }

            const auto dynamicsGain = juce::Decibels::decibelsToGain(-reductionDb);
            const auto totalGain = dynamicsGain * state.makeupGain.getNextValue();
            const auto deltaGain = totalGain - static_cast<SampleType>(1);

            for (int channel = 0; channel < numChannels; ++channel)
            {
                auto* data = bandBuffer.getWritePointer(channel);
                data[sample] *= deltaGain;
            }
        }
    }

    juce::AudioProcessorEditor* MultibandCompressorModule::createEditor()
    {
        return new MultibandCompressorEditor(*this, apvts);
    }
}
