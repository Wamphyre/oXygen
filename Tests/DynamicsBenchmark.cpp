#include "../Source/Modules/MultibandCompressorModule.h"
#include "../Source/Modules/StereoImagerModule.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <random>

namespace
{
    constexpr int rate = 48000;
    constexpr int blockSize = 128;
    constexpr int frames = rate * 2;

    double cpuSeconds()
    {
       #if defined(CLOCK_THREAD_CPUTIME_ID)
        timespec current {};
        if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &current) == 0)
            return static_cast<double>(current.tv_sec) + static_cast<double>(current.tv_nsec) * 1.0e-9;
       #endif
        return static_cast<double>(std::clock()) / CLOCKS_PER_SEC;
    }

    void setParameter(juce::AudioProcessorValueTreeState& state, const juce::String& id, float value)
    {
        auto* parameter = state.getParameter(id);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    }

    void measure(juce::AudioProcessor& module, const juce::AudioBuffer<float>& input, bool active)
    {
        std::array<double, 9> costs {};
        double sumRms = 0.0;
        juce::AudioBuffer<float> buffer(2, frames);
        for (int trial = 0; trial <= static_cast<int>(costs.size()); ++trial)
        {
            module.setPlayConfigDetails(2, 2, rate, blockSize);
            module.prepareToPlay(rate, blockSize);
            buffer.makeCopyOf(input, true);
            juce::MidiBuffer midi;
            const auto begin = cpuSeconds();
            for (int offset = 0; offset < frames; offset += blockSize)
            {
                juce::AudioBuffer<float> block(buffer.getArrayOfWritePointers(), 2, offset, blockSize);
                module.processBlock(block, midi);
            }
            const auto end = cpuSeconds();
            if (trial > 0)
                costs[static_cast<size_t>(trial - 1)] = (end - begin) * 1.0e9 / frames;
            sumRms += buffer.getRMSLevel(0, 0, frames);
        }
        std::sort(costs.begin(), costs.end());
        std::printf("%s %s %.2f ns/stereo frame, left RMS %.6f\n",
                    module.getName().toRawUTF8(), active ? "active" : "defaults",
                    costs[costs.size() / 2], sumRms / (costs.size() + 1));
    }
}

void runDynamicsBenchmark()
{
    juce::AudioBuffer<float> input(2, frames);
    std::mt19937 random(42);
    std::uniform_real_distribution<float> noise(-0.13f, 0.13f);
    for (int n = 0; n < frames; ++n)
    {
        const auto phase = juce::MathConstants<double>::twoPi * n / rate;
        const auto value = 0.30 * std::sin(90.0 * phase) + 0.20 * std::sin(1045.0 * phase) + noise(random);
        input.setSample(0, n, static_cast<float>(value));
        input.setSample(1, n, static_cast<float>(value * 0.8 + noise(random)));
    }
    for (bool active : { false, true })
    {
        oxygen::MultibandCompressorModule compressor;
        oxygen::StereoImagerModule imager;
        if (active)
            for (const auto* id : { "Low", "LowMid", "HighMid", "High" })
            {
                setParameter(compressor.apvts, juce::String(id) + "Thresh", -26.0f);
                setParameter(compressor.apvts, juce::String(id) + "Ratio", 4.0f);
                setParameter(imager.apvts, juce::String(id) + "Width", 1.26f);
            }
        measure(compressor, input, active);
        measure(imager, input, active);
    }
}
