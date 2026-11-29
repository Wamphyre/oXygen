#include "../Source/Modules/MasterRebalanceModule.h"
#include "../Source/Modules/StemEqModule.h"
#include <cmath>
#include <iostream>
#include <random>
#include <stdexcept>

namespace
{
    void require(bool pass, const char* message)
    {
        if (!pass) throw std::runtime_error(message);
    }

    void set(oxygen::OptionalModule& module, const juce::String& id, float value)
    {
        auto* parameter = module.apvts.getParameter(id);
        require(parameter != nullptr, "Master Rebalance test parameter missing");
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    }

    juce::AudioBuffer<float> music(int channels, int frames, double sampleRate)
    {
        juce::AudioBuffer<float> result(channels, frames);
        std::mt19937 generation(128);
        std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
        for (int n = 0; n < frames; ++n)
        {
            const double phase = juce::MathConstants<double>::twoPi * n / sampleRate;
            double voice = 0.0;
            for (int h = 1; h <= 7; ++h)
                voice += 0.10 * std::sin(phase * 231 * h) / (1 + 0.19 * h);
            const double bass = 0.16 * std::cos(phase * 62);
            const double drum = 0.35 * noise(generation) * std::exp(-(n % 6107) / 80.0);
            const double instrument = 0.14 * std::sin(phase * 997);
            result.setSample(0, n, (float) (voice + bass + drum + instrument));
            if (channels > 1)
                result.setSample(1, n, (float) (voice + bass + drum - instrument));
        }
        return result;
    }

    void process(juce::AudioProcessor& module, juce::AudioBuffer<float>& audio, int first,
                 int end, int block)
    {
        juce::MidiBuffer midi;
        for (int offset = first; offset < end; offset += block)
        {
            juce::AudioBuffer<float> part(audio.getArrayOfWritePointers(), audio.getNumChannels(),
                                           offset, std::min(block, end - offset));
            module.processBlock(part, midi);
        }
    }

    juce::AudioBuffer<float> render(juce::AudioProcessor& module, const juce::AudioBuffer<float>& input,
                                     double rate, int block = 256)
    {
        module.setPlayConfigDetails(input.getNumChannels(), input.getNumChannels(), rate, block);
        module.prepareToPlay(rate, block);
        juce::AudioBuffer<float> output(input);
        process(module, output, 0, output.getNumSamples(), block);
        return output;
    }

    double maxDifference(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
    {
        double worst = 0.0;
        for (int ch = 0; ch < a.getNumChannels(); ++ch)
            for (int n = 0; n < a.getNumSamples(); ++n)
            {
                require(std::isfinite(b.getSample(ch, n)), "Master Rebalance produced nonfinite samples");
                worst = std::max(worst, std::abs((double) a.getSample(ch, n) - b.getSample(ch, n)));
            }
        return worst;
    }

    void testNeutralAndBypass()
    {
        for (const double rate : { 22050.0, 48000.0, 96000.0, 192000.0 })
            for (const int channels : { 1, 2 })
            {
                const auto input = music(channels, 13000, rate);
                oxygen::MasterRebalanceModule module;
                set(module, "Bypass", 0);
                const auto neutral = render(module, input, rate, 61);
                const int delay = module.getLatencySamples();
                const int expectedDelay = 1 << juce::roundToInt(std::log2(rate * 2048.0 / 48000.0));
                require(delay == expectedDelay, "Master Rebalance host delay");
                juce::AudioBuffer<float> aligned(channels, input.getNumSamples());
                aligned.clear();
                for (int ch = 0; ch < channels; ++ch)
                    aligned.copyFrom(ch, delay, input, ch, 0, aligned.getNumSamples() - delay);
                require(maxDifference(aligned, neutral) == 0, "0 dB changed the signal");
                set(module, "Source", 2);
                set(module, "Gain", -9);
                set(module, "Bypass", 1);
                require(maxDifference(aligned, render(module, input, rate, 257)) == 0, "Bypass lost PDC");
            }
    }

    void testSourceGain()
    {
        const auto input = music(2, 36000, 48000);
        const std::array<juce::String, 3> names { "Vocal", "Bass", "Drums" };
        for (int source = 0; source < 3; ++source)
        {
            oxygen::StemEqModule isolation;
            set(isolation, "Bypass", 0);
            set(isolation, names[(size_t) source] + "Solo", 1);
            const auto stem = render(isolation, input, 48000);
            require(stem.getRMSLevel(0, 6000, 26000) > 0.01f, "Rebalance source estimate is silent");
            oxygen::MasterRebalanceModule module;
            set(module, "Bypass", 0);
            set(module, "Source", (float) source);
            auto inferredVocal = stem;
            for (const float gainDb : { 6.0f, -6.0f })
            {
                set(module, "Gain", gainDb);
                auto output = render(module, input, 48000, 53);
                const int delay = module.getLatencySamples();
                const float multiplier = juce::Decibels::decibelsToGain(gainDb) - 1.0f;
                // WOLA startup has a partial analysis window. In steady state,
                // bass/drums match their isolation in Stem EQ. Both gain
                // polarities must operate on the same estimated vocal.
                for (int ch = 0; ch < 2; ++ch)
                    for (int n = 2 * delay; n < output.getNumSamples(); ++n)
                    {
                        if (source == 0 && gainDb > 0)
                        {
                            inferredVocal.setSample(ch, n, (output.getSample(ch, n) - input.getSample(ch, n - delay)) / multiplier);
                            continue;
                        }
                        const auto& contribution = source == 0 ? inferredVocal : stem;
                        const float expected = input.getSample(ch, n - delay) + multiplier * contribution.getSample(ch, n);
                        require(std::abs(output.getSample(ch, n) - expected) < 2.0e-5f, "Rebalance gain polarity or bass/drums isolation changed");
                    }
            }
        }
    }

    void testVocalRecovery()
    {
        constexpr int rate = 48000, frames = 6 * rate;
        constexpr double twoPi = juce::MathConstants<double>::twoPi;
        juce::AudioBuffer<float> mixture(2, frames);
        std::vector<float> vocal(frames), instrument(frames), bass(frames);
        double phase = 0;
        for (int n = 0; n < frames; ++n)
        {
            const double t = (double) n / rate;
            const double fundamental = 165.0 + 25.0 * std::sin(twoPi * 1.7 * t);
            phase += twoPi * fundamental / rate;
            double syllable = 0.009 * std::sin(phase); // Quiet fundamental under two formants.
            for (int h = 2; h <= 16; ++h)
            {
                const double hz = h * fundamental;
                const double formants = std::exp(-std::pow((hz - 690.0)/210.0, 2))
                                      + 0.7 * std::exp(-std::pow((hz - 1720.0)/380.0, 2));
                syllable += (0.013 + 0.070 * formants) * std::sin(phase * h) / std::sqrt((double) h);
            }
            vocal[(size_t) n] = (float) (syllable * (0.76 + 0.24 * std::sin(twoPi * 3.1 * t)));
            instrument[(size_t) n] = (float) (0.11 * std::sin(twoPi * 1021.0 * t));
            bass[(size_t) n] = (float) (0.13 * std::sin(twoPi * 72.0 * t));
            const float rightVocal = n < frames / 2 ? 1.0f : 0.80f;
            mixture.setSample(0, n, vocal[(size_t) n] + bass[(size_t) n] + instrument[(size_t) n]);
            mixture.setSample(1, n, rightVocal * vocal[(size_t) n] + bass[(size_t) n] - 0.78f * instrument[(size_t) n]);
        }

        oxygen::MasterRebalanceModule rebalance;
        set(rebalance, "Bypass", 0);
        set(rebalance, "Gain", 6.0f);
        const auto boosted = render(rebalance, mixture, rate, 113);
        const int lag = rebalance.getLatencySamples();
        const double change = juce::Decibels::decibelsToGain(6.0) - 1.0;
        for (int section = 0; section < 2; ++section)
        {
            // Leave two seconds after the pan change for the spatial estimate.
            const int first = section * frames / 2 + 2 * rate;
            const int last  = (section + 1) * frames / 2 - lag;
            double voiceProjection = 0.0, bassProjection = 0.0, otherProjection = 0.0;
            double voiceEnergy = 0.0, bassEnergy = 0.0, otherEnergy = 0.0;
            for (int n = first; n < last; ++n)
            {
                const auto i = (size_t) n;
                const double contribution = (boosted.getSample(0, n + lag) - mixture.getSample(0, n)) / change;
                voiceProjection += contribution * vocal[i];
                bassProjection += contribution * bass[i];
                otherProjection += contribution * instrument[i];
                voiceEnergy += (double) vocal[i] * vocal[i];
                bassEnergy += (double) bass[i] * bass[i];
                otherEnergy += (double) instrument[i] * instrument[i];
            }
            std::cout << "Vocal recovery " << (section ? "panned" : "centred") << " projections: "
                      << voiceProjection / voiceEnergy << ", " << bassProjection / bassEnergy << ", "
                      << otherProjection / otherEnergy << '\n';
            require(voiceProjection / voiceEnergy > 0.65, "Masked-fundamental vocal recovery too low");
            require(std::abs(bassProjection / bassEnergy) < 0.08 && std::abs(otherProjection / otherEnergy) < 0.035,
                    "Vocal recovery brought up a nonvocal source");
        }
    }

    void testAutomatedSourceChange()
    {
        const auto input = music(2, 42000, 48000);
        const auto automate = [&](int block)
        {
            juce::AudioBuffer<float> audio(input);
            oxygen::MasterRebalanceModule module;
            set(module, "Bypass", 0);
            set(module, "Gain", 6);
            module.setPlayConfigDetails(2, 2, 48000, block);
            module.prepareToPlay(48000, block);
            process(module, audio, 0, 10327, block);
            set(module, "Source", 1);
            set(module, "Gain", -6);
            process(module, audio, 10327, 19981, block);
            set(module, "Bypass", 1);
            process(module, audio, 19981, 27135, block);
            set(module, "Source", 2);
            set(module, "Gain", 3);
            set(module, "Bypass", 0);
            process(module, audio, 27135, audio.getNumSamples(), block);
            return audio;
        };
        require(maxDifference(automate(17), automate(512)) < 1.0e-7, "Source automation depends on host block partition");
        oxygen::MasterRebalanceModule saved;
        set(saved, "Source", 1);
        set(saved, "Gain", -4.25f);
        set(saved, "Bypass", 0);
        oxygen::MasterRebalanceModule restored;
        restored.apvts.replaceState(saved.apvts.copyState());
        require(maxDifference(render(saved, input, 48000), render(restored, input, 48000)) == 0,
                "Master Rebalance state round-trip changed audio");
    }
}

void runMasterRebalanceTests()
{
    testNeutralAndBypass();
    testSourceGain();
    testVocalRecovery();
    testAutomatedSourceChange();
    std::cout << "PASS Master Rebalance source gain, neutral, bypass, PDC, state and automation\n";
}
