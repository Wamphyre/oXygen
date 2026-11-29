#include "DynamicEqModule.h"
#include "../GUI/DynamicEqEditor.h"
#include <cmath>

namespace oxygen
{
    namespace
    {
        constexpr float dynamicResponseRatio = 1.35f;
        constexpr std::array<float, DynamicEqModule::NumBands> defaultThresholds { -26.0f, -28.0f, -30.0f, -32.0f };
        constexpr std::array<float, DynamicEqModule::NumBands> attackTimesMs { 16.0f, 11.0f, 4.5f, 2.2f };
        constexpr std::array<float, DynamicEqModule::NumBands> releaseTimesMs { 170.0f, 130.0f, 90.0f, 65.0f };

        float computeTimeCoefficient(double sampleRate, float timeMs)
        {
            if (sampleRate <= 0.0 || timeMs <= 0.0f)
                return 0.0f;

            return std::exp(-1.0f / (0.001f * timeMs * (float) sampleRate));
        }

        float overKnee(float over, float width)
        {
            if (over > width * 0.5f)
                return over;
            return juce::square(juce::jmax(0.0f, over + width * 0.5f)) / (2.0f * width);
        }
    }

    DynamicEqModule::DynamicEqModule()
        : MasteringModule("Dynamic EQ"),
          apvts(*this, nullptr, "Parameters", createParameterLayout())
    {
        responseParam = apvts.getRawParameterValue("Response");
        for (int band = 0; band < NumBands; ++band)
        {
            const auto i = (size_t) band;
            const juce::String prefix = BandPrefixes[i];
            auto& state = runtimeStates[i];
            state.thresholdParam = apvts.getRawParameterValue(prefix + "Thresh");
            state.rangeParam = apvts.getRawParameterValue(prefix + "Range");
            state.frequencyParam = apvts.getRawParameterValue(prefix + "Frequency");
            state.qParam = apvts.getRawParameterValue(prefix + "Q");
            state.directionParam = apvts.getRawParameterValue(prefix + "Direction");
        }
    }

    DynamicEqModule::~DynamicEqModule() = default;

    juce::AudioProcessorValueTreeState::ParameterLayout DynamicEqModule::createParameterLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;
        layout.add(std::make_unique<juce::AudioParameterBool>("Bypass", "Bypass", false));

        for (int band = 0; band < NumBands; ++band)
        {
            const juce::String prefix = BandPrefixes[(size_t) band];
            layout.add(std::make_unique<juce::AudioParameterFloat>(
                prefix + "Thresh",
                prefix + " Threshold",
                juce::NormalisableRange<float>(-48.0f, -6.0f, 0.1f),
                defaultThresholds[(size_t) band]));
            layout.add(std::make_unique<juce::AudioParameterFloat>(
                prefix + "Range",
                prefix + " Range",
                juce::NormalisableRange<float>(0.0f, 12.0f, 0.1f),
                0.0f));
        }
        juce::NormalisableRange<float> frequencies(20.0f, 20000.0f, 1.0f);
        frequencies.setSkewForCentre(1000.0f);
        for (size_t i = 0; i < BandPrefixes.size(); ++i)
        {
            const juce::String prefix = BandPrefixes[i];
            layout.add(std::make_unique<juce::AudioParameterFloat>(prefix + "Frequency", prefix + " Frequency",
                frequencies, CenterFrequencies[i]));
            layout.add(std::make_unique<juce::AudioParameterFloat>(prefix + "Q", prefix + " Q",
                juce::NormalisableRange<float>(0.25f, 12.0f, 0.01f, 0.45f), BandQValues[i]));
            layout.add(std::make_unique<juce::AudioParameterChoice>(prefix + "Direction", prefix + " Direction",
                juce::StringArray { "Cut", "Boost" }, 0));
        }
        layout.add(std::make_unique<juce::AudioParameterChoice>("Response", "Dynamic Response",
            juce::StringArray { "Proportional", "Classic" }, 0));

        return layout;
    }

    void DynamicEqModule::prepareToPlay(double sampleRate, int samplesPerBlock)
    {
        juce::ignoreUnused(samplesPerBlock);
        processingRate = sampleRate;
        powerCoeff = computeTimeCoefficient(sampleRate, 10.0f);
        classicMix.reset(sampleRate / controlInterval, 0.02);
        for (auto& state : runtimeStates)
        {
            state.frequency.reset(sampleRate / controlInterval, 0.04);
            state.q.reset(sampleRate / controlInterval, 0.04);
            state.direction.reset(sampleRate / controlInterval, 0.02);
        }
        reset();
    }

    void DynamicEqModule::reset()
    {
        controlPosition = 0;
        classicMix.setCurrentAndTargetValue(responseParam->load());
        for (int band = 0; band < NumBands; ++band)
        {
            const auto i = (size_t) band;
            isolationFilters[i].reset();
            dynamicFilters[i].reset();
            dynamicFilters[i].setCoefficients({}, 0);
            auto& state = runtimeStates[i];
            state.envelope = state.appliedGainDb = 0.0f;
            state.localPower = state.trackedPower = 0.0f;
            state.attackCoeff = computeTimeCoefficient(processingRate, attackTimesMs[i]);
            state.releaseCoeff = computeTimeCoefficient(processingRate, releaseTimesMs[i]);
            state.frequency.setCurrentAndTargetValue(juce::jmin((double) state.frequencyParam->load(), 0.45 * processingRate));
            state.q.setCurrentAndTargetValue(state.qParam->load());
            state.direction.setCurrentAndTargetValue(state.directionParam->load() > 0.5f ? 1.0f : -1.0f);
            isolationFilters[i].setCoefficients(dsp::makeBandPassCoefficients(processingRate,
                state.frequency.getCurrentValue(), state.q.getCurrentValue()), 0);
        }
        updateParameters();
    }

    void DynamicEqModule::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
    {
        if (apvts.getRawParameterValue("Bypass")->load() > 0.5f)
            return;
        const int channels = juce::jmin(2, buffer.getNumChannels());
        if (channels == 0 || buffer.getNumSamples() == 0)
            return;
        updateParameters();
        for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
        {
            const float classic = controlPosition == 0 ? classicMix.getNextValue() : classicMix.getCurrentValue();
            std::array<double, 2> dry {}, output {};
            for (int ch = 0; ch < channels; ++ch)
                dry[(size_t) ch] = output[(size_t) ch] = buffer.getSample(ch, sample);
            for (int band = 0; band < NumBands; ++band)
            {
                const auto i = (size_t) band;
                auto& state = runtimeStates[i];
                const bool retuning = controlPosition == 0 && (state.frequency.isSmoothing() || state.q.isSmoothing());
                if (retuning)
                    isolationFilters[i].setCoefficients(dsp::makeBandPassCoefficients(processingRate,
                        state.frequency.getNextValue(), state.q.getNextValue()), controlInterval);
                isolationFilters[i].advance();
                float peak = 0.0f, energy = 0.0f;
                for (int ch = 0; ch < channels; ++ch)
                {
                    const float value = (float) isolationFilters[i].processSample(ch, dry[(size_t) ch]);
                    peak = juce::jmax(peak, std::abs(value));
                    if (classic > 0.0f)
                        energy += value * value;
                }
                const float detector = classic > 0.0f
                    ? juce::jmax(peak * 0.82f, std::sqrt(energy / (float) channels) * 1.20f) : peak;
                const float coefficient = detector > state.envelope ? state.attackCoeff : state.releaseCoeff;
                state.envelope = coefficient * state.envelope + (1.0f - coefficient) * detector;
                state.localPower += (1.0f - powerCoeff) * (peak * peak - state.localPower);
                const float powerBallistics = state.localPower > state.trackedPower ? state.attackCoeff : state.releaseCoeff;
                state.trackedPower += (1.0f - powerBallistics) * (state.localPower - state.trackedPower);
                if (controlPosition == 0)
                {
                    // In proportional mode the range is reached at 0 dBFS. Calibrate
                    // the power detector so a steady sine reads its peak amplitude.
                    float magnitude = 0.0f;
                    if (classic < 1.0f && state.rangeDb > 0.0f)
                    {
                        const float peakDb = 10.0f * std::log10(juce::jmax(2.0f * state.trackedPower, 1.0e-16f));
                        const float fraction = juce::jmin(1.0f, overKnee(peakDb - state.thresholdDb, 5.5f) / -state.thresholdDb);
                        magnitude = state.rangeDb * fraction;
                    }
                    if (classic > 0.0f && state.rangeDb > 0.0f)
                    {
                        const float over = juce::Decibels::gainToDecibels(state.envelope, -160.0f) - state.thresholdDb;
                        const float oldMagnitude = juce::jmin(state.rangeDb, overKnee(over, 3.5f) * dynamicResponseRatio);
                        magnitude = juce::jmap(classic, magnitude, oldMagnitude);
                    }
                    const float gain = magnitude * state.direction.getNextValue();
                    if (std::abs(gain - state.appliedGainDb) > 0.01f
                        || (magnitude <= 0.0f && std::abs(state.appliedGainDb) > 0.0f)
                        || (retuning && magnitude > 0.0f))
                    {
                        dynamicFilters[i].setCoefficients(dsp::makePeakCoefficients(processingRate,
                            state.frequency.getCurrentValue(), state.q.getCurrentValue(), (double) gain), controlInterval);
                        state.appliedGainDb = gain;
                    }
                }
                dynamicFilters[i].advance();
                for (int ch = 0; ch < channels; ++ch)
                    output[(size_t) ch] = dynamicFilters[i].processSample(ch, output[(size_t) ch]);
            }
            controlPosition = (controlPosition + 1) % controlInterval;
            for (int ch = 0; ch < channels; ++ch)
                buffer.setSample(ch, sample, std::isfinite(output[(size_t) ch]) ? (float) output[(size_t) ch] : 0.0f);
        }
    }

    void DynamicEqModule::updateParameters()
    {
        classicMix.setTargetValue(responseParam->load());
        for (auto& state : runtimeStates)
        {
            state.thresholdDb = state.thresholdParam->load();
            state.rangeDb = state.rangeParam->load();
            state.direction.setTargetValue(state.directionParam->load() > 0.5f ? 1.0f : -1.0f);
            state.frequency.setTargetValue(juce::jmin((double) state.frequencyParam->load(), 0.45 * processingRate));
            state.q.setTargetValue(state.qParam->load());
        }
    }

    juce::AudioProcessorEditor* DynamicEqModule::createEditor()
    {
        return new DynamicEqEditor(*this, apvts);
    }
}
