#include "EqualizerModule.h"
#include "../GUI/EqualizerEditor.h"
#include <cmath>

namespace oxygen
{
    EqualizerModule::EqualizerModule()
        : MasteringModule("Graphic EQ"),
          apvts(*this, nullptr, "Parameters", createParameterLayout())
    {
    }

    EqualizerModule::~EqualizerModule() = default;

    juce::AudioProcessorValueTreeState::ParameterLayout EqualizerModule::createParameterLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;
        layout.add(std::make_unique<juce::AudioParameterBool>("Bypass", "Bypass", false));

        for (int index = 0; index < NumBands; ++index)
        {
            const auto frequencyName = Frequencies[index] >= 1000.0f
                                     ? juce::String(Frequencies[index] / 1000.0f, 1) + "k"
                                     : juce::String(static_cast<int>(Frequencies[index]));
            layout.add(std::make_unique<juce::AudioParameterFloat>(
                "Gain" + juce::String(index), frequencyName + "Hz",
                juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f));
        }
        return layout;
    }

    void EqualizerModule::prepareToPlay(double sampleRate, int)
    {
        prepareState(floatState, sampleRate);
        prepareState(doubleState, sampleRate);
    }

    template <typename SampleType>
    void EqualizerModule::prepareState(DspState<SampleType>& state, double sampleRate)
    {
        state.sampleRate = sampleRate;
        state.coefficientCountdown = 0;
        state.bypass.prepare(sampleRate);

        const auto maxFrequency = static_cast<SampleType>(sampleRate * 0.45);
        for (int band = 0; band < NumBands; ++band)
        {
            const auto gainDb = static_cast<SampleType>(
                apvts.getRawParameterValue("Gain" + juce::String(band))->load());
            state.gainsDb[(size_t) band].reset(sampleRate, parameterSmoothingSeconds);
            state.gainsDb[(size_t) band].setCurrentAndTargetValue(gainDb);
            state.filters[(size_t) band].reset();
            state.filters[(size_t) band].setCoefficients(
                dsp::makePeakCoefficients(sampleRate,
                    juce::jlimit(static_cast<SampleType>(20), maxFrequency,
                                 static_cast<SampleType>(Frequencies[band])),
                    static_cast<SampleType>(BandQValues[(size_t) band]), gainDb), 0);
        }

        state.bypass.setBypassed(apvts.getRawParameterValue("Bypass")->load() > 0.5f);
    }

    void EqualizerModule::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
    {
        processBlockInternal(buffer, floatState);
    }

    void EqualizerModule::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer&)
    {
        processBlockInternal(buffer, doubleState);
    }

    template <typename SampleType>
    void EqualizerModule::processBlockInternal(juce::AudioBuffer<SampleType>& buffer,
                                                DspState<SampleType>& state)
    {
        const int numChannels = buffer.getNumChannels();
        const int numSamples = buffer.getNumSamples();
        if (numChannels == 0 || numSamples == 0)
            return;

        for (int band = 0; band < NumBands; ++band)
        {
            state.gainsDb[(size_t) band].setTargetValue(static_cast<SampleType>(
                apvts.getRawParameterValue("Gain" + juce::String(band))->load()));
        }
        state.bypass.setBypassed(apvts.getRawParameterValue("Bypass")->load() > 0.5f);

        const auto maxFrequency = static_cast<SampleType>(state.sampleRate * 0.45);
        std::array<SampleType*, 2> channelData {};
        for (int channel = 0; channel < numChannels; ++channel)
            channelData[(size_t) channel] = buffer.getWritePointer(channel);

        for (int sample = 0; sample < numSamples; ++sample)
        {
            if (state.coefficientCountdown-- <= 0)
            {
                state.coefficientCountdown = coefficientUpdateInterval - 1;
                for (int band = 0; band < NumBands; ++band)
                {
                    const auto gainDb = state.gainsDb[(size_t) band].skip(coefficientUpdateInterval);
                    state.filters[(size_t) band].setCoefficients(
                        dsp::makePeakCoefficients(state.sampleRate,
                            juce::jlimit(static_cast<SampleType>(20), maxFrequency,
                                         static_cast<SampleType>(Frequencies[band])),
                            static_cast<SampleType>(BandQValues[(size_t) band]), gainDb),
                        coefficientUpdateInterval);
                }
            }

            for (auto& filter : state.filters)
                filter.advance();

            const auto wetMix = state.bypass.getNextWetMix();
            for (int channel = 0; channel < numChannels; ++channel)
            {
                const auto dry = channelData[(size_t) channel][sample];
                auto wet = dry;
                for (auto& filter : state.filters)
                    wet = filter.processSample(channel, wet);

                const auto value = dry + wetMix * (wet - dry);
                channelData[(size_t) channel][sample]
                    = std::isfinite(value) ? value : static_cast<SampleType>(0);
            }
        }
    }

    juce::AudioProcessorEditor* EqualizerModule::createEditor()
    {
        return new EqualizerEditor(*this, apvts);
    }
}
