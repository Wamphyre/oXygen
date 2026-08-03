#include "StereoImagerModule.h"
#include "../GUI/StereoImagerEditor.h"
#include <cmath>

namespace oxygen
{
    namespace
    {
        constexpr double widthSmoothingSeconds = 0.050;
        constexpr double crossoverSmoothingSeconds = 0.040;
        constexpr float minCrossoverSpacingHz = 20.0f;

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
        SampleType timeCoefficient(double sampleRate, double seconds)
        {
            return static_cast<SampleType>(std::exp(-1.0 / juce::jmax(1.0, sampleRate * seconds)));
        }

        template <typename SampleType>
        void ensureBufferSize(juce::AudioBuffer<SampleType>& buffer, int channels, int samples)
        {
            if (buffer.getNumChannels() != channels || buffer.getNumSamples() < samples)
                buffer.setSize(channels, samples, false, false, true);
        }
    }

    StereoImagerModule::StereoImagerModule()
        : MasteringModule("Stereo Imager"),
          apvts(*this, nullptr, "Parameters", createParameterLayout())
    {
    }

    StereoImagerModule::~StereoImagerModule() = default;

    juce::AudioProcessorValueTreeState::ParameterLayout StereoImagerModule::createParameterLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;
        layout.add(std::make_unique<juce::AudioParameterFloat>("LowMidX", "Low-Mid Xover",
            juce::NormalisableRange<float>(20.0f, 1000.0f, 1.0f, 0.5f), 200.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("MidHighX", "Mid-High Xover",
            juce::NormalisableRange<float>(500.0f, 5000.0f, 1.0f, 0.5f), 2000.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("HighX", "High Xover",
            juce::NormalisableRange<float>(2000.0f, 15000.0f, 1.0f, 0.5f), 8000.0f));

        layout.add(std::make_unique<juce::AudioParameterFloat>("LowWidth", "Low Width",
            juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("LowMidWidth", "Low-Mid Width",
            juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("HighMidWidth", "High-Mid Width",
            juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("HighWidth", "High Width",
            juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.0f));
        layout.add(std::make_unique<juce::AudioParameterBool>("Bypass", "Bypass", false));
        return layout;
    }

    void StereoImagerModule::prepareToPlay(double sampleRate, int samplesPerBlock)
    {
        prepareState(floatState, sampleRate, samplesPerBlock);
        prepareState(doubleState, sampleRate, samplesPerBlock);
    }

    template <typename SampleType>
    void StereoImagerModule::prepareState(DspState<SampleType>& state,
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

        for (auto& spatial : state.spatial)
        {
            spatial = {};
            spatial.safeSideScale = static_cast<SampleType>(1);
            spatial.energyCompensation = static_cast<SampleType>(1);
            spatial.requestedWidth.reset(sampleRate, widthSmoothingSeconds);
            spatial.requestedWidth.setCurrentAndTargetValue(static_cast<SampleType>(1));
        }

        updateTargets(state, true);
        state.crossover.setCrossovers(state.lowMidX.getCurrentValue(),
                                      state.midHighX.getCurrentValue(),
                                      state.highX.getCurrentValue());
    }

    void StereoImagerModule::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
    {
        processBlockInternal(buffer, floatState);
    }

    void StereoImagerModule::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer&)
    {
        processBlockInternal(buffer, doubleState);
    }

    template <typename SampleType>
    void StereoImagerModule::updateTargets(DspState<SampleType>& state, bool snap)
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

        const char* widthIds[] = { "LowWidth", "LowMidWidth", "HighMidWidth", "HighWidth" };
        for (int band = 0; band < 4; ++band)
            setValue(state.spatial[(size_t) band].requestedWidth,
                     static_cast<SampleType>(juce::jlimit(0.0f, 2.0f,
                         apvts.getRawParameterValue(widthIds[band])->load())));

        state.bypass.setBypassed(apvts.getRawParameterValue("Bypass")->load() > 0.5f);
    }

    template <typename SampleType>
    void StereoImagerModule::processBlockInternal(juce::AudioBuffer<SampleType>& buffer,
                                                   DspState<SampleType>& state)
    {
        const int numChannels = buffer.getNumChannels();
        const int numSamples = buffer.getNumSamples();
        if (numChannels < 2 || numSamples == 0)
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
            processBandToDelta(state.bandBuffers[(size_t) band], state.spatial[(size_t) band],
                               band, state.sampleRate, numSamples);

        std::array<SampleType*, 2> output {};
        std::array<const SampleType*, 2> dry {};
        std::array<std::array<const SampleType*, 4>, 2> delta {};
        for (int channel = 0; channel < 2; ++channel)
        {
            output[(size_t) channel] = buffer.getWritePointer(channel);
            dry[(size_t) channel] = state.dryBuffer.getReadPointer(channel);
            for (int band = 0; band < 4; ++band)
                delta[(size_t) channel][(size_t) band]
                    = state.bandBuffers[(size_t) band].getReadPointer(channel);
        }

        for (int sample = 0; sample < numSamples; ++sample)
        {
            const auto wet = state.bypass.getNextWetMix();
            for (int channel = 0; channel < 2; ++channel)
            {
                SampleType summedDelta = 0;
                for (int band = 0; band < 4; ++band)
                    summedDelta += delta[(size_t) channel][(size_t) band][sample];

                const auto value = dry[(size_t) channel][sample] + wet * summedDelta;
                output[(size_t) channel][sample]
                    = std::isfinite(value) ? value : static_cast<SampleType>(0);
            }
        }
    }

    template <typename SampleType>
    void StereoImagerModule::processBandToDelta(juce::AudioBuffer<SampleType>& bandBuffer,
                                                 SpatialState<SampleType>& state,
                                                 int bandIndex,
                                                 double sampleRate,
                                                 int numSamples)
    {
        auto* left = bandBuffer.getWritePointer(0);
        auto* right = bandBuffer.getWritePointer(1);
        const auto analysisCoeff = timeCoefficient<SampleType>(sampleRate, 0.30);
        const auto safetyAttack = timeCoefficient<SampleType>(sampleRate, 0.045);
        const auto safetyRelease = timeCoefficient<SampleType>(sampleRate, 0.32);
        const auto energyCoeff = timeCoefficient<SampleType>(sampleRate, 0.30);

        for (int sample = 0; sample < numSamples; ++sample)
        {
            const auto l = left[sample];
            const auto r = right[sample];
            const auto mid = static_cast<SampleType>(0.5) * (l + r);
            const auto side = static_cast<SampleType>(0.5) * (l - r);
            const auto oneMinusAnalysis = static_cast<SampleType>(1) - analysisCoeff;

            state.sumL2 = analysisCoeff * state.sumL2 + oneMinusAnalysis * l * l;
            state.sumR2 = analysisCoeff * state.sumR2 + oneMinusAnalysis * r * r;
            state.sumLR = analysisCoeff * state.sumLR + oneMinusAnalysis * l * r;
            state.sumMid2 = analysisCoeff * state.sumMid2 + oneMinusAnalysis * mid * mid;
            state.sumSide2 = analysisCoeff * state.sumSide2 + oneMinusAnalysis * side * side;

            const auto denominator = std::sqrt(juce::jmax(state.sumL2 * state.sumR2,
                                                          static_cast<SampleType>(1.0e-20)));
            const auto correlation = juce::jlimit(static_cast<SampleType>(-1), static_cast<SampleType>(1),
                                                  state.sumLR / denominator);
            const auto sideRatio = std::sqrt(juce::jmax(state.sumSide2, static_cast<SampleType>(0))
                                           / juce::jmax(state.sumMid2, static_cast<SampleType>(1.0e-20)));

            const auto width = state.requestedWidth.getNextValue();
            auto requestedSideScale = width <= static_cast<SampleType>(1)
                                    ? width
                                    : std::pow(static_cast<SampleType>(2), width - static_cast<SampleType>(1));

            const auto correlationRisk = juce::jlimit(static_cast<SampleType>(0), static_cast<SampleType>(1),
                                                       (static_cast<SampleType>(0.40) - correlation)
                                                         / static_cast<SampleType>(0.55));
            const auto sideRisk = juce::jlimit(static_cast<SampleType>(0), static_cast<SampleType>(1),
                                                (sideRatio - static_cast<SampleType>(0.48))
                                                  / static_cast<SampleType>(0.42));
            const auto risk = juce::jmax(correlationRisk, sideRisk);
            auto safeMaximum = static_cast<SampleType>(2) - risk;
            if (bandIndex == 0)
                safeMaximum = static_cast<SampleType>(1); // Never widen the sub/low band.

            const auto targetSafeScale = juce::jmin(requestedSideScale, safeMaximum);
            const auto safetyCoeff = targetSafeScale < state.safeSideScale ? safetyAttack : safetyRelease;
            state.safeSideScale = safetyCoeff * state.safeSideScale
                                + (static_cast<SampleType>(1) - safetyCoeff) * targetSafeScale;

            SampleType targetCompensation = 1;
            if (state.safeSideScale > static_cast<SampleType>(1))
            {
                const auto originalEnergy = state.sumMid2 + state.sumSide2;
                const auto widenedEnergy = state.sumMid2
                                         + state.sumSide2 * state.safeSideScale * state.safeSideScale;
                targetCompensation = std::sqrt(juce::jmax(originalEnergy, static_cast<SampleType>(1.0e-20))
                                             / juce::jmax(widenedEnergy, static_cast<SampleType>(1.0e-20)));
            }
            state.energyCompensation = energyCoeff * state.energyCompensation
                                     + (static_cast<SampleType>(1) - energyCoeff) * targetCompensation;

            const auto processedMid = mid * state.energyCompensation;
            const auto processedSide = side * state.safeSideScale * state.energyCompensation;
            left[sample] = (processedMid + processedSide) - l;
            right[sample] = (processedMid - processedSide) - r;
        }
    }

    juce::AudioProcessorEditor* StereoImagerModule::createEditor()
    {
        return new StereoImagerEditor(*this, apvts);
    }
}
