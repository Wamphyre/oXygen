#include "EqualizerModule.h"
#include "../GUI/EqualizerEditor.h"
#include <cmath>

namespace oxygen
{

    EqualizerModule::EqualizerModule()
        : MasteringModule("Graphic EQ"),
          apvts(*this, nullptr, "Parameters", createParameterLayout())
    {
        for (int i = 0; i < NumBands; ++i)
        {
            filters.push_back(std::make_unique<Filter>());
            gainParameters[(size_t) i] = apvts.getRawParameterValue("Gain" + juce::String(i));
            smoothedGains[(size_t) i].setCurrentAndTargetValue(0.0f);
        }
    }

    EqualizerModule::~EqualizerModule()
    {
    }

    juce::AudioProcessorValueTreeState::ParameterLayout EqualizerModule::createParameterLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;

        layout.add(std::make_unique<juce::AudioParameterBool>("Bypass", "Bypass", false));

        for (int i = 0; i < NumBands; ++i)
        {
            juce::String freqStr;
            if (Frequencies[i] >= 1000.0f)
                freqStr = juce::String(Frequencies[i] / 1000.0f, 1) + "k";
            else
                freqStr = juce::String((int)Frequencies[i]);

            layout.add(std::make_unique<juce::AudioParameterFloat>(
                "Gain" + juce::String(i),
                freqStr + "Hz",
                juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f),
                0.0f));
        }

        return layout;
    }

    void EqualizerModule::prepareToPlay(double sampleRate, int samplesPerBlock)
    {
        juce::dsp::ProcessSpec spec;
        spec.sampleRate = sampleRate;
        spec.maximumBlockSize = samplesPerBlock;
        spec.numChannels = getTotalNumOutputChannels();

        for (auto& filter : filters)
            filter->prepare(spec);
        preparedSampleRate = sampleRate;
        for (auto& gain : smoothedGains)
            gain.reset(sampleRate, parameterSmoothingSeconds);
        reset();
    }

    void EqualizerModule::reset()
    {
        for (auto& filter : filters)
            filter->reset();
        bandNeedsProcessing.fill(false);
        samplesUntilUpdate = 0;
        for (int band = 0; band < NumBands; ++band)
        {
            const auto i = (size_t) band;
            const float gainDb = gainParameters[i]->load();
            smoothedGains[i].setCurrentAndTargetValue(gainDb);
            setBandGain(band, gainDb);
        }
    }

    void EqualizerModule::setBandGain(int band, float gainDb)
    {
        const auto i = (size_t) band;
        const auto frequency = juce::jmin(Frequencies[band], (float) preparedSampleRate * 0.45f);
        *filters[i]->state = juce::dsp::IIR::ArrayCoefficients<float>::makePeakFilter(
            preparedSampleRate, frequency, BandQValues[i], juce::Decibels::decibelsToGain(gainDb));
        lastGains[i] = gainDb;
        // A freshly reset unity bell has zero residual state. After a band
        // has coloured audio, keep running it so a return to unity decays naturally.
        bandNeedsProcessing[i] |= gainDb != 0.0f;
    }

    void EqualizerModule::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
    {
        if (apvts.getRawParameterValue("Bypass")->load() > 0.5f)
            return;

        bool moving = false;
        for (size_t i = 0; i < smoothedGains.size(); ++i)
        {
            smoothedGains[i].setTargetValue(gainParameters[i]->load());
            moving |= smoothedGains[i].isSmoothing();
        }

        juce::dsp::AudioBlock<float> block(buffer);
        // Keep the control clock continuous between callbacks. Static settings can
        // process the entire block in one pass through each filter.
        for (int offset = 0; offset < buffer.getNumSamples();)
        {
            if (moving && samplesUntilUpdate == 0)
            {
                moving = false;
                for (int band = 0; band < NumBands; ++band)
                {
                    auto& gain = smoothedGains[(size_t) band];
                    const float gainDb = gain.skip(controlInterval);
                    if (gainDb != lastGains[(size_t) band])
                        setBandGain(band, gainDb);
                    moving |= gain.isSmoothing();
                }
            }
            if (samplesUntilUpdate == 0)
                samplesUntilUpdate = controlInterval;
            const int remaining = buffer.getNumSamples() - offset;
            const int count = moving ? juce::jmin(remaining, samplesUntilUpdate) : remaining;
            auto portion = block.getSubBlock((size_t) offset, (size_t) count);
            juce::dsp::ProcessContextReplacing<float> context(portion);
            for (size_t i = 0; i < filters.size(); ++i)
                if (bandNeedsProcessing[i])
                    filters[i]->process(context);
            samplesUntilUpdate = (samplesUntilUpdate + controlInterval - count % controlInterval) % controlInterval;
            offset += count;
        }
    }

    juce::AudioProcessorEditor* EqualizerModule::createEditor()
    {
        return new EqualizerEditor(*this, apvts);
    }

}
