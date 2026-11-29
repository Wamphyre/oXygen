#include "MultibandCompressorModule.h"
#include "../GUI/MultibandCompressorEditor.h"
#include <cmath>

namespace oxygen
{
    namespace
    {
        constexpr float defaultKneeDb = 4.5f;
        constexpr const char* bandNames[] { "Low", "LowMid", "HighMid", "High" };
    }

    MultibandCompressorModule::MultibandCompressorModule()
        : MasteringModule("Multiband Comp"),
          apvts(*this, nullptr, "Parameters", createParameterLayout())
    {
        for (size_t i = 0; i < controls.size(); ++i)
        {
            const juce::String prefix = bandNames[i];
            controls[i] = { apvts.getRawParameterValue(prefix + "Thresh"), apvts.getRawParameterValue(prefix + "Ratio"),
                            apvts.getRawParameterValue(prefix + "Attack"), apvts.getRawParameterValue(prefix + "Release"),
                            apvts.getRawParameterValue(prefix + "Gain"), apvts.getRawParameterValue(prefix + "Mix"),
                            apvts.getRawParameterValue(prefix + "Knee") };
        }
    }

    MultibandCompressorModule::~MultibandCompressorModule()
    {
    }

    juce::AudioProcessorValueTreeState::ParameterLayout MultibandCompressorModule::createParameterLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;

        // Crossovers
        layout.add(std::make_unique<juce::AudioParameterFloat>("LowMidX", "Low-Mid Xover",
            juce::NormalisableRange<float>(20.0f, 1000.0f, 1.0f, 0.5f), 200.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("MidHighX", "Mid-High Xover",
            juce::NormalisableRange<float>(500.0f, 5000.0f, 1.0f, 0.5f), 2000.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("HighX", "High Xover",
            juce::NormalisableRange<float>(2000.0f, 15000.0f, 1.0f, 0.5f), 8000.0f));

        // Per-band parameters (Low, LowMid, HighMid, High)
        for (int i = 0; i < 4; ++i)
        {
            juce::String prefix = bandNames[i];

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

        layout.add(std::make_unique<juce::AudioParameterChoice>("Detector", "Level detection",
                       juce::StringArray { "Hybrid", "Peak", "RMS" }, 0));
        for (const auto* name : bandNames)
        {
            const juce::String prefix = name;
            layout.add(std::make_unique<juce::AudioParameterFloat>(prefix + "Mix", prefix + " Wet Mix",
                           juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 100.0f));
            layout.add(std::make_unique<juce::AudioParameterFloat>(prefix + "Knee", prefix + " Knee Width",
                           juce::NormalisableRange<float>(0.0f, 18.0f, 0.1f), defaultKneeDb));
        }

        return layout;
    }

    void MultibandCompressorModule::prepareToPlay(double sampleRate, int samplesPerBlock)
    {
        processingRate = sampleRate;
        crossover.prepare({ sampleRate, static_cast<juce::uint32>(samplesPerBlock),
                            static_cast<juce::uint32>(getTotalNumOutputChannels()) });
        for (auto& band : bands)
        {
            band.makeup.reset(sampleRate, 0.010);
            band.wet.reset(sampleRate, 0.010);
        }
        reset();
    }

    void MultibandCompressorModule::reset()
    {
        crossover.reset();
        for (size_t i = 0; i < bands.size(); ++i)
        {
            auto& band = bands[i];
            band.envelope = band.meanSquare = band.heldLevel = 0.0f;
            band.attackMs = band.releaseMs = -1.0f;
            band.makeup.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(controls[i].gain->load()));
            band.wet.setCurrentAndTargetValue(controls[i].mix->load() * 0.01f);
        }
        updateParameters();
    }

    void MultibandCompressorModule::updateParameters()
    {
        crossover.setCrossovers(apvts.getRawParameterValue("LowMidX")->load(),
                                apvts.getRawParameterValue("MidHighX")->load(),
                                apvts.getRawParameterValue("HighX")->load());
        for (size_t i = 0; i < bands.size(); ++i)
        {
            auto& band = bands[i];
            const auto& control = controls[i];
            const float threshold = control.threshold->load();
            const float kneeWidth = control.knee->load();
            if (threshold != band.thresholdDb || kneeWidth != band.kneeWidthDb)
            {
                band.thresholdDb = threshold;
                band.kneeWidthDb = kneeWidth;
                band.kneeStartLevel = juce::Decibels::decibelsToGain(threshold - 0.5f * band.kneeWidthDb);
            }
            band.slope = 1.0f / control.ratio->load() - 1.0f;
            const float attack = control.attack->load(), release = control.release->load();
            if (attack != band.attackMs || release != band.releaseMs)
            {
                // Short time settings track fine structure; longer settings
                // integrate stereo energy. This one-pole approximation is
                // calibrated against measured narrow-band responses.
                const double rmsTimeMs = 0.2 * std::min({ attack, release, 100.0f });
                band.rmsStep = static_cast<float>(-std::expm1(-1.0 / (0.001 * rmsTimeMs * processingRate)));
            }
            if (attack != band.attackMs)
            {
                band.attackMs = attack;
                band.peakDecay = static_cast<float>(std::exp(-1.0 / (0.0015 * attack * processingRate)));
                band.attackCoeff = static_cast<float>(std::exp(-1.0 / (0.001 * attack * processingRate)));
            }
            if (release != band.releaseMs)
            {
                band.releaseMs = release;
                band.releaseCoeff = static_cast<float>(std::exp(-1.0 / (0.001 * release * processingRate)));
            }
            band.makeup.setTargetValue(juce::Decibels::decibelsToGain(control.gain->load()));
            band.wet.setTargetValue(control.mix->load() * 0.01f);
        }
    }

    float MultibandCompressorModule::computeBandGain(BandRuntimeState& band, Detector mode,
                                                      float peak, float channelPower)
    {
        // Track RMS continuously so switching detectors has valid history.
        band.meanSquare += band.rmsStep * (channelPower - band.meanSquare);
        float level;
        if (mode == Detector::hybrid)
        {
            level = juce::jmax(0.72f * peak, 1.10f * std::sqrt(channelPower));
            band.heldLevel = level;
        }
        else
        {
            // Sine-referenced RMS equals the peak amplitude of a sustained
            // dual-mono sine once the power integrator spans several cycles.
            const float detected = mode == Detector::rms ? std::sqrt(2.0f * band.meanSquare) : peak;
            band.heldLevel = juce::jmax(detected, band.peakDecay * band.heldLevel);
            level = band.heldLevel;
        }

        const float coeff = level > band.envelope ? band.attackCoeff : band.releaseCoeff;
        band.envelope = coeff * band.envelope + (1.0f - coeff) * level;
        float gain = 1.0f;
        if (band.slope != 0.0f && band.envelope > band.kneeStartLevel)
        {
            float over = juce::Decibels::gainToDecibels(band.envelope) - band.thresholdDb;
            if (band.kneeWidthDb > 0.0f && over < 0.5f * band.kneeWidthDb)
            {
                const float knee = over + 0.5f * band.kneeWidthDb;
                over = knee * knee / (2.0f * band.kneeWidthDb);
            }
            gain = juce::Decibels::decibelsToGain(over * band.slope);
        }
        return band.makeup.getNextValue() * (1.0f + band.wet.getNextValue() * (gain - 1.0f));
    }

    void MultibandCompressorModule::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
    {
        if (buffer.getNumChannels() == 0 || apvts.getRawParameterValue("Bypass")->load() > 0.5f)
            return;
        juce::ScopedNoDenormals noDenormals;
        updateParameters();
        const auto mode = static_cast<Detector>(juce::roundToInt(apvts.getRawParameterValue("Detector")->load()));
        auto* left = buffer.getWritePointer(0);
        auto* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;
        for (int n = 0; n < buffer.getNumSamples(); ++n)
        {
            std::array<float, 4> l, r;
            crossover.processSample(0, std::isfinite(left[n]) ? left[n] : 0.0f, l);
            if (right != nullptr)
                crossover.processSample(1, std::isfinite(right[n]) ? right[n] : 0.0f, r);
            else
                r = l;
            float outL = 0.0f, outR = 0.0f;
            for (size_t i = 0; i < bands.size(); ++i)
            {
                const float peak = juce::jmax(std::abs(l[i]), std::abs(r[i]));
                const float power = 0.5f * (l[i] * l[i] + r[i] * r[i]);
                const float gain = computeBandGain(bands[i], mode, peak, power);
                outL += l[i] * gain;
                outR += r[i] * gain;
            }
            left[n] = outL;
            if (right != nullptr)
                right[n] = outR;
        }
    }

    juce::AudioProcessorEditor* MultibandCompressorModule::createEditor()
    {
        return new MultibandCompressorEditor(*this, apvts);
    }

}
