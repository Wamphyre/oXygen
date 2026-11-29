#include "StereoImagerModule.h"
#include "../GUI/StereoImagerEditor.h"
#include <cmath>

namespace oxygen
{
    StereoImagerModule::StereoImagerModule()
        : MasteringModule("Stereo Imager"),
          apvts(*this, nullptr, "Parameters", createParameterLayout()),
          widthControls { apvts.getRawParameterValue("LowWidth"), apvts.getRawParameterValue("LowMidWidth"),
                          apvts.getRawParameterValue("HighMidWidth"), apvts.getRawParameterValue("HighWidth") }
    {
    }

    StereoImagerModule::~StereoImagerModule()
    {
    }

    juce::AudioProcessorValueTreeState::ParameterLayout StereoImagerModule::createParameterLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;

        // Crossovers
        layout.add(std::make_unique<juce::AudioParameterFloat>("LowMidX", "Low-Mid Xover",
            juce::NormalisableRange<float>(20.0f, 1000.0f, 1.0f, 0.5f), 200.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("MidHighX", "Mid-High Xover",
            juce::NormalisableRange<float>(500.0f, 5000.0f, 1.0f, 0.5f), 2000.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("HighX", "High Xover",
            juce::NormalisableRange<float>(2000.0f, 15000.0f, 1.0f, 0.5f), 8000.0f));

        // Width per band (0.0 = Mono, 1.0 = Normal, 2.0 = Extra Wide)
        layout.add(std::make_unique<juce::AudioParameterFloat>("LowWidth", "Low Width",
            juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("LowMidWidth", "Low-Mid Width",
            juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("HighMidWidth", "High-Mid Width",
            juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>("HighWidth", "High Width",
            juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.0f));

        layout.add(std::make_unique<juce::AudioParameterBool>("Bypass", "Bypass", false));

        layout.add(std::make_unique<juce::AudioParameterFloat>("Stereoize", "Stereoize Amount",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f));
        layout.add(std::make_unique<juce::AudioParameterChoice>("WidthMode", "Width Mode",
            juce::StringArray { "Protected", "Direct M/S", "Broadband M/S" }, 0));
        layout.add(std::make_unique<juce::AudioParameterFloat>("StereoizeDelay", "Stereoize Delay",
            juce::NormalisableRange<float>(1.0f, 20.0f, 0.1f), 6.0f));
        return layout;
    }

    void StereoImagerModule::prepareToPlay(double sampleRate, int samplesPerBlock)
    {
        crossover.prepare({ sampleRate, static_cast<juce::uint32>(samplesPerBlock),
                            static_cast<juce::uint32>(getTotalNumOutputChannels()) });
        detectorStep = -std::expm1(-1.0 / (sampleRate * 0.100));
        gainStep = static_cast<float>(-std::expm1(-1.0 / (sampleRate * 0.010)));
        // Delay only the generated side component, leaving the centre time-aligned.
        processingRate = sampleRate;
        midDelay.assign(static_cast<size_t>(std::ceil(sampleRate * maxStereoizeDelaySeconds)) + 2, {});
        delaySamples.reset(sampleRate, 0.020);
        broadbandMix.reset(sampleRate, 0.015);
        broadbandWidth.reset(sampleRate, 0.010);
        broadbandSend.reset(sampleRate, 0.010);
        reset();
    }

    void StereoImagerModule::reset()
    {
        // Hosts may seek or bypass for an arbitrary duration. Discard delayed
        // audio from the previous timeline before resuming processing.
        resetOnResume = false;
        crossover.reset();
        std::fill(midDelay.begin(), midDelay.end(), std::array<float, 5> {});
        widthStates = {};
        delaySamples.setCurrentAndTargetValue(static_cast<float>(processingRate * 0.001)
                                              * apvts.getRawParameterValue("StereoizeDelay")->load());
        broadbandMix.setCurrentAndTargetValue(apvts.getRawParameterValue("WidthMode")->load() > 1.5f ? 1.0f : 0.0f);
        broadbandWidth.setCurrentAndTargetValue(widthControls.front()->load());
        broadbandSend.setCurrentAndTargetValue(apvts.getRawParameterValue("Stereoize")->load() * 0.01f);
        delayPosition = 0;
        updateCrossovers();
    }

    void StereoImagerModule::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
    {
        if (apvts.getRawParameterValue("Bypass")->load() > 0.5f)
        {
            resetOnResume = true;
            return;
        }
        if (buffer.getNumChannels() < 2)
            return;
        if (resetOnResume)
            reset();
        juce::ScopedNoDenormals noDenormals;
        updateCrossovers();
        const int mode = juce::roundToInt(apvts.getRawParameterValue("WidthMode")->load());
        const bool direct = mode != 0;
        broadbandMix.setTargetValue(mode == 2 ? 1.0f : 0.0f);
        broadbandWidth.setTargetValue(widthControls.front()->load());
        delaySamples.setTargetValue(static_cast<float>(processingRate * 0.001)
                                    * apvts.getRawParameterValue("StereoizeDelay")->load());
        const int historyLength = static_cast<int>(midDelay.size());
        const float stereoize = apvts.getRawParameterValue("Stereoize")->load() * 0.01f;
        broadbandSend.setTargetValue(stereoize);
        const bool useBroadband = mode == 2 || broadbandMix.isSmoothing();
        std::array<float, 4> sideScales;
        for (size_t i = 0; i < sideScales.size(); ++i)
        {
            const float width = widthControls[i]->load();
            sideScales[i] = (direct || width <= 1.0f) ? width : 1.0f + (width - 1.0f) * 2.0f;
        }
        if (!useBroadband)
        {
            broadbandWidth.skip(buffer.getNumSamples());
            broadbandSend.skip(buffer.getNumSamples());
        }
        auto* left = buffer.getWritePointer(0);
        auto* right = buffer.getWritePointer(1);
        for (int n = 0; n < buffer.getNumSamples(); ++n)
        {
            const float inputL = std::isfinite(left[n]) ? left[n] : 0.0f;
            const float inputR = std::isfinite(right[n]) ? right[n] : 0.0f;
            std::array<float, 4> l, r;
            crossover.processSample(0, inputL, l);
            crossover.processSample(1, inputR, r);
            auto& writeFrame = midDelay[static_cast<size_t>(delayPosition)];
            const float delay = delaySamples.getNextValue();
            const int wholeDelay = static_cast<int>(delay);
            const float fraction = delay - static_cast<float>(wholeDelay);
            int newer = delayPosition - wholeDelay;
            if (newer < 0)
                newer += historyLength;
            const int older = newer == 0 ? historyLength - 1 : newer - 1;
            const auto& nearFrame = midDelay[static_cast<size_t>(newer)];
            const auto& farFrame = midDelay[static_cast<size_t>(older)];
            float outL = 0.0f, outR = 0.0f;
            for (size_t i = 0; i < l.size(); ++i)
            {
                const float delayedMid = nearFrame[i] + fraction * (farFrame[i] - nearFrame[i]);
                writeFrame[i] = 0.5f * (l[i] + r[i]);
                processBand(widthStates[i], direct, sideScales[i], stereoize, l[i], r[i], delayedMid);
                outL += l[i];
                outR += r[i];
            }
            // Keep both histories warm across topology switches. The broadband
            // path has no crossover phase rotation, including on transients.
            const float inputMid = 0.5f * (inputL + inputR);
            writeFrame.back() = inputMid;
            if (useBroadband)
            {
                const float width = broadbandWidth.getNextValue();
                const float send = broadbandSend.getNextValue() * juce::jmax(0.0f, width - 1.0f);
                const float delayedMid = nearFrame.back() + fraction * (farFrame.back() - nearFrame.back());
                const float outputSide = 0.5f * (inputL - inputR) * width + delayedMid * send;
                const float mix = broadbandMix.getNextValue();
                outL = (1.0f - mix) * outL + mix * (inputMid + outputSide);
                outR = (1.0f - mix) * outR + mix * (inputMid - outputSide);
            }
            left[n] = outL;
            right[n] = outR;
            if (++delayPosition == historyLength)
                delayPosition = 0;
        }
    }

    void StereoImagerModule::processBand(WidthState& state, bool direct, float requestedScale, float stereoize,
                                         float& left, float& right, float delayedMid)
    {
        const float mid = 0.5f * (left + right), side = 0.5f * (left - right);
        state.l2 += detectorStep * (static_cast<double>(left) * left - state.l2);
        state.r2 += detectorStep * (static_cast<double>(right) * right - state.r2);
        state.lr += detectorStep * (static_cast<double>(left) * right - state.lr);

        float scale = requestedScale, compensation = 1.0f;
        if (!direct && scale > 1.0f)
        {
            const double denominator = std::sqrt(state.l2 * state.r2);
            const double correlation = denominator > 1.0e-20 ? state.lr / denominator : 1.0;
            const double energy = 0.5 * (state.l2 + state.r2);
            const double side2 = juce::jmax(0.0, 0.5 * (energy - state.lr));
            const double mid2 = juce::jmax(0.0, 0.5 * (energy + state.lr));
            if (correlation < 0.15 || side2 > mid2 * 0.64)
                scale = juce::jmin(scale, 1.10f);
            else if (correlation < 0.35 || side2 > mid2 * 0.36)
                scale = juce::jmin(scale, 1.25f);
            if (energy > 1.0e-20)
                compensation = static_cast<float>(std::sqrt(energy / (mid2 + side2 * scale * scale)));
        }
        state.midGain += gainStep * (compensation - state.midGain);
        state.sideGain += gainStep * (scale * compensation - state.sideGain);
        // The direct mid/side response uses unity delayed send at maximum width.
        // Protected mode also limits the send on already-wide material.
        const float addedGain = (direct ? 1.0f : 0.25f) * juce::jmax(0.0f, scale - 1.0f) * stereoize;
        state.addedSideGain += gainStep * (addedGain - state.addedSideGain);
        const float outputSide = side * state.sideGain + delayedMid * state.addedSideGain;
        left = mid * state.midGain + outputSide;
        right = mid * state.midGain - outputSide;
    }

    void StereoImagerModule::updateCrossovers()
    {
        crossover.setCrossovers(apvts.getRawParameterValue("LowMidX")->load(),
                                apvts.getRawParameterValue("MidHighX")->load(),
                                apvts.getRawParameterValue("HighX")->load());
    }

    juce::AudioProcessorEditor* StereoImagerModule::createEditor()
    {
        return new StereoImagerEditor(*this, apvts);
    }

}
