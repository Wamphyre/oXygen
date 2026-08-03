#include "DynamicEqModule.h"
#include "../GUI/DynamicEqEditor.h"
#include <cmath>

namespace oxygen
{
    namespace
    {
        constexpr float softKneeWidthDb = 3.5f;
        constexpr float dynamicResponseRatio = 1.35f;
        constexpr double parameterSmoothingSeconds = 0.025;
        constexpr std::array<float, DynamicEqModule::NumBands> defaultThresholds { -26.0f, -28.0f, -30.0f, -32.0f };
        constexpr std::array<float, DynamicEqModule::NumBands> attackTimesMs { 16.0f, 11.0f, 4.5f, 2.2f };
        constexpr std::array<float, DynamicEqModule::NumBands> releaseTimesMs { 170.0f, 130.0f, 90.0f, 65.0f };

        template <typename SampleType>
        SampleType timeCoefficient(double sampleRate, SampleType milliseconds)
        {
            if (sampleRate <= 0.0 || milliseconds <= static_cast<SampleType>(0))
                return static_cast<SampleType>(0);

            return std::exp(static_cast<SampleType>(-1)
                            / (static_cast<SampleType>(0.001 * sampleRate) * milliseconds));
        }
    }

    DynamicEqModule::DynamicEqModule()
        : MasteringModule("Dynamic EQ"),
          apvts(*this, nullptr, "Parameters", createParameterLayout())
    {
    }

    DynamicEqModule::~DynamicEqModule() = default;

    juce::AudioProcessorValueTreeState::ParameterLayout DynamicEqModule::createParameterLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;
        layout.add(std::make_unique<juce::AudioParameterBool>("Bypass", "Bypass", false));

        const char* bandNames[] = { "Low", "LowMid", "HighMid", "High" };
        for (int band = 0; band < NumBands; ++band)
        {
            const juce::String prefix(bandNames[band]);
            layout.add(std::make_unique<juce::AudioParameterFloat>(
                prefix + "Thresh", prefix + " Threshold",
                juce::NormalisableRange<float>(-48.0f, -6.0f, 0.1f), defaultThresholds[(size_t) band]));
            layout.add(std::make_unique<juce::AudioParameterFloat>(
                prefix + "Range", prefix + " Range",
                juce::NormalisableRange<float>(0.0f, 12.0f, 0.1f), 0.0f));
        }
        return layout;
    }

    void DynamicEqModule::prepareToPlay(double sampleRate, int)
    {
        prepareState(floatState, sampleRate);
        prepareState(doubleState, sampleRate);
    }

    template <typename SampleType>
    void DynamicEqModule::prepareState(DspState<SampleType>& state, double sampleRate)
    {
        state.sampleRate = sampleRate;
        state.coefficientCountdown = 0;
        state.bypass.prepare(sampleRate);

        const auto maxFrequency = static_cast<SampleType>(sampleRate * 0.45);
        for (int band = 0; band < NumBands; ++band)
        {
            const auto frequency = juce::jlimit(static_cast<SampleType>(20), maxFrequency,
                                                static_cast<SampleType>(CenterFrequencies[(size_t) band]));
            const auto q = static_cast<SampleType>(BandQValues[(size_t) band]);
            state.detectorFilters[(size_t) band].reset();
            state.dynamicFilters[(size_t) band].reset();
            state.detectorFilters[(size_t) band].setCoefficients(
                dsp::makeBandPassCoefficients(sampleRate, frequency, q), 0);
            state.dynamicFilters[(size_t) band].setCoefficients(
                dsp::makePeakCoefficients(sampleRate, frequency, q, static_cast<SampleType>(0)), 0);

            auto& runtime = state.bands[(size_t) band];
            runtime.envelope = 0;
            runtime.rmsPower = 0;
            runtime.currentReductionDb = 0;
            runtime.detectorAttackCoeff = timeCoefficient(sampleRate,
                static_cast<SampleType>(attackTimesMs[(size_t) band]));
            runtime.detectorReleaseCoeff = timeCoefficient(sampleRate,
                static_cast<SampleType>(releaseTimesMs[(size_t) band]));
            runtime.reductionAttackCoeff = timeCoefficient(sampleRate,
                static_cast<SampleType>(juce::jmax(0.8f, attackTimesMs[(size_t) band] * 0.65f)));
            runtime.reductionReleaseCoeff = timeCoefficient(sampleRate,
                static_cast<SampleType>(releaseTimesMs[(size_t) band] * 1.15f));
            runtime.thresholdDb.reset(sampleRate, parameterSmoothingSeconds);
            runtime.maxCutDb.reset(sampleRate, parameterSmoothingSeconds);

            const char* bandNames[] = { "Low", "LowMid", "HighMid", "High" };
            const juce::String prefix(bandNames[band]);
            runtime.thresholdDb.setCurrentAndTargetValue(static_cast<SampleType>(
                apvts.getRawParameterValue(prefix + "Thresh")->load()));
            runtime.maxCutDb.setCurrentAndTargetValue(static_cast<SampleType>(
                apvts.getRawParameterValue(prefix + "Range")->load()));
        }

        state.bypass.setBypassed(apvts.getRawParameterValue("Bypass")->load() > 0.5f);
    }

    void DynamicEqModule::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
    {
        processBlockInternal(buffer, floatState);
    }

    void DynamicEqModule::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer&)
    {
        processBlockInternal(buffer, doubleState);
    }

    template <typename SampleType>
    void DynamicEqModule::processBlockInternal(juce::AudioBuffer<SampleType>& buffer,
                                                DspState<SampleType>& state)
    {
        const int numChannels = buffer.getNumChannels();
        const int numSamples = buffer.getNumSamples();
        if (numChannels == 0 || numSamples == 0)
            return;

        const char* bandNames[] = { "Low", "LowMid", "HighMid", "High" };
        for (int band = 0; band < NumBands; ++band)
        {
            const juce::String prefix(bandNames[band]);
            state.bands[(size_t) band].thresholdDb.setTargetValue(static_cast<SampleType>(
                juce::jlimit(-48.0f, -6.0f, apvts.getRawParameterValue(prefix + "Thresh")->load())));
            state.bands[(size_t) band].maxCutDb.setTargetValue(static_cast<SampleType>(
                juce::jlimit(0.0f, 12.0f, apvts.getRawParameterValue(prefix + "Range")->load())));
        }
        state.bypass.setBypassed(apvts.getRawParameterValue("Bypass")->load() > 0.5f);

        const auto maxFrequency = static_cast<SampleType>(state.sampleRate * 0.45);
        const auto rmsCoeff = timeCoefficient(state.sampleRate, static_cast<SampleType>(22));
        std::array<SampleType*, 2> channels {};
        for (int channel = 0; channel < numChannels; ++channel)
            channels[(size_t) channel] = buffer.getWritePointer(channel);

        for (int sample = 0; sample < numSamples; ++sample)
        {
            std::array<SampleType, 2> dryFrame {};
            for (int channel = 0; channel < numChannels; ++channel)
                dryFrame[(size_t) channel] = channels[(size_t) channel][sample];

            for (auto& filter : state.detectorFilters)
                filter.advance();

            for (int band = 0; band < NumBands; ++band)
            {
                SampleType peak = 0;
                SampleType meanSquare = 0;
                for (int channel = 0; channel < numChannels; ++channel)
                {
                    const auto isolated = state.detectorFilters[(size_t) band].processSample(
                        channel, dryFrame[(size_t) channel]);
                    peak = juce::jmax(peak, std::abs(isolated));
                    meanSquare += isolated * isolated;
                }
                meanSquare /= static_cast<SampleType>(juce::jmax(1, numChannels));

                auto& runtime = state.bands[(size_t) band];
                runtime.rmsPower = rmsCoeff * runtime.rmsPower
                                 + (static_cast<SampleType>(1) - rmsCoeff) * meanSquare;
                const auto rms = std::sqrt(juce::jmax(runtime.rmsPower,
                                                      static_cast<SampleType>(1.0e-20)));
                const auto crestDb = juce::Decibels::gainToDecibels(
                    juce::jmax(peak / juce::jmax(rms, static_cast<SampleType>(1.0e-10)),
                               static_cast<SampleType>(1.0e-10)));
                const auto peakBlend = juce::jlimit(static_cast<SampleType>(0.28),
                                                    static_cast<SampleType>(0.90),
                                                    static_cast<SampleType>(0.28)
                                                      + crestDb / static_cast<SampleType>(15));
                const auto detector = rms + peakBlend * (peak - rms);
                const auto detectorCoeff = detector > runtime.envelope
                                         ? runtime.detectorAttackCoeff
                                         : runtime.detectorReleaseCoeff;
                runtime.envelope = detectorCoeff * runtime.envelope
                                 + (static_cast<SampleType>(1) - detectorCoeff) * detector;

                const auto thresholdDb = runtime.thresholdDb.getNextValue();
                const auto maxCutDb = runtime.maxCutDb.getNextValue();
                const auto envelopeDb = juce::Decibels::gainToDecibels(
                    juce::jmax(runtime.envelope, static_cast<SampleType>(1.0e-12)));
                const auto overDb = envelopeDb - thresholdDb;
                SampleType desiredReductionDb = 0;
                if (overDb >= static_cast<SampleType>(softKneeWidthDb * 0.5f))
                    desiredReductionDb = overDb;
                else if (overDb > static_cast<SampleType>(-softKneeWidthDb * 0.5f))
                {
                    const auto knee = overDb + static_cast<SampleType>(softKneeWidthDb * 0.5f);
                    desiredReductionDb = knee * knee / static_cast<SampleType>(2.0f * softKneeWidthDb);
                }

                desiredReductionDb = juce::jmin(maxCutDb,
                    desiredReductionDb * static_cast<SampleType>(dynamicResponseRatio));
                const auto reductionCoeff = desiredReductionDb > runtime.currentReductionDb
                                          ? runtime.reductionAttackCoeff
                                          : runtime.reductionReleaseCoeff;
                runtime.currentReductionDb = reductionCoeff * runtime.currentReductionDb
                                           + (static_cast<SampleType>(1) - reductionCoeff) * desiredReductionDb;
                runtime.currentReductionDb = juce::jlimit(static_cast<SampleType>(0), maxCutDb,
                                                          runtime.currentReductionDb);
            }

            if (state.coefficientCountdown-- <= 0)
            {
                state.coefficientCountdown = coefficientUpdateInterval - 1;
                for (int band = 0; band < NumBands; ++band)
                {
                    const auto frequency = juce::jlimit(static_cast<SampleType>(20), maxFrequency,
                        static_cast<SampleType>(CenterFrequencies[(size_t) band]));
                    state.dynamicFilters[(size_t) band].setCoefficients(
                        dsp::makePeakCoefficients(state.sampleRate, frequency,
                            static_cast<SampleType>(BandQValues[(size_t) band]),
                            -state.bands[(size_t) band].currentReductionDb),
                        coefficientUpdateInterval);
                }
            }

            for (auto& filter : state.dynamicFilters)
                filter.advance();

            const auto wetMix = state.bypass.getNextWetMix();
            for (int channel = 0; channel < numChannels; ++channel)
            {
                auto wet = dryFrame[(size_t) channel];
                for (auto& filter : state.dynamicFilters)
                    wet = filter.processSample(channel, wet);

                const auto value = dryFrame[(size_t) channel]
                                 + wetMix * (wet - dryFrame[(size_t) channel]);
                channels[(size_t) channel][sample]
                    = std::isfinite(value) ? value : static_cast<SampleType>(0);
            }
        }
    }

    juce::AudioProcessorEditor* DynamicEqModule::createEditor()
    {
        return new DynamicEqEditor(*this, apvts);
    }
}
