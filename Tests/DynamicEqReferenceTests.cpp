#include "../Source/Modules/DynamicEqModule.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
using oxygen::DynamicEqModule;

void set(DynamicEqModule& eq, const char* id, float value)
{
    auto* param = eq.apvts.getParameter(id);
    param->setValueNotifyingHost(param->convertTo0to1(value));
}

float toneGain(double frequency, float centre, float q, bool boost, float amplitude = 0.5f,
               bool classic = false, float threshold = -36.0f, float range = 9.0f)
{
    constexpr int rate = 48000;
    DynamicEqModule eq;
    set(eq, "LowFrequency", centre);
    set(eq, "LowQ", q);
    set(eq, "LowThresh", threshold);
    set(eq, "LowRange", range);
    set(eq, "Response", classic ? 1.0f : 0.0f);
    set(eq, "LowDirection", boost ? 1.0f : 0.0f);
    eq.setPlayConfigDetails(1, 1, rate, 128);
    eq.prepareToPlay(rate, 128);
    juce::AudioBuffer<float> block(1, 128);
    juce::MidiBuffer midi;
    double inputEnergy = 0.0, outputEnergy = 0.0;
    for (int offset = 0; offset < rate; offset += 128)
    {
        for (int n = 0; n < block.getNumSamples(); ++n)
            block.setSample(0, n, amplitude * (float) std::sin(juce::MathConstants<double>::twoPi
                                                               * frequency * (offset + n) / rate));
        if (offset >= rate / 2)
            for (int n = 0; n < block.getNumSamples(); ++n)
                inputEnergy += juce::square((double) block.getSample(0, n));
        eq.processBlock(block, midi);
        if (offset >= rate / 2)
            for (int n = 0; n < block.getNumSamples(); ++n)
                outputEnergy += juce::square((double) block.getSample(0, n));
    }
    return (float) (10.0 * std::log10(outputEnergy / inputEnergy));
}

void testMeasuredTransfer()
{
    // Measured bell-response regression targets, 48 kHz, 2600 Hz dual-mono sine.
    // The host read back 2591.7 Hz, Q 4, attack 16 ms and release 170 ms.
    constexpr std::array<int, 18> levels { -60,-54,-48,-42,-39,-36,-33,-30,-27,-24,-21,-18,-15,-12,-9,-6,-3,0 };
    struct Curve { float range, threshold; std::array<double, 18> gain; };
    constexpr Curve curves[] {
        { 3, -36, { -0.002, 0.011, 0.011, 0.011, 0.011, -0.044, -0.234, -0.483, -0.734, -0.986, -1.237, -1.488, -1.739, -1.989, -2.241, -2.492, -2.743, -2.994 } },
        { 6, -36, { -0.013, 0.011, 0.011, 0.011, 0.011, -0.103, -0.482, -0.982, -1.484, -1.986, -2.488, -2.990, -3.492, -3.994, -4.496, -4.998, -5.500, -6.002 } },
        { 9, -36, { -0.021, 0.011, 0.011, 0.011, 0.011, -0.161, -0.727, -1.473, -2.222, -2.971, -3.721, -4.470, -5.219, -5.968, -6.717, -7.467, -8.216, -8.965 } },
        { 12, -36, { -0.027, 0.011, 0.011, 0.011, 0.011, -0.220, -0.976, -1.971, -2.972, -3.972, -4.972, -5.972, -6.972, -7.972, -8.972, -9.972, -10.972, -11.971 } },
        { 9, -24, { -0.021, 0.011, 0.011, 0.011, 0.011, 0.011, 0.011, 0.011, 0.010, -0.256, -1.111, -2.228, -3.350, -4.472, -5.593, -6.715, -7.837, -8.958 } },
        { 9, -12, { -0.021, 0.011, 0.011, 0.011, 0.011, 0.011, 0.011, 0.011, 0.011, 0.011, 0.011, 0.011, 0.007, -0.498, -2.184, -4.427, -6.683, -8.938 } },
    };
    double squaredError = 0.0, largest = 0.0;
    int count = 0;
    for (const auto& curve : curves)
        for (size_t i = 0; i < levels.size(); ++i)
        {
            const float measured = toneGain(2600.0, 2592.0f, 4.0f, false,
                juce::Decibels::decibelsToGain((float) levels[i]), false, curve.threshold, curve.range);
            const double error = std::abs(measured - curve.gain[i]);
            squaredError += error * error;
            largest = std::max(largest, error);
            ++count;
        }
    const double rms = std::sqrt(squaredError / count);
    std::cout << "Dynamic EQ steady bell transfer, " << count << " reference points: "
              << rms << " dB RMS, " << largest << " dB maximum error\n";
    if (rms > 0.1 || largest > 0.35)
        throw std::runtime_error("Dynamic EQ deviates from the measured proportional transfer.");
}

juce::AudioBuffer<float> automated(double rate, int blockSize)
{
    DynamicEqModule eq;
    set(eq, "LowRange", 8.0f);
    set(eq, "LowThresh", -36.0f);
    eq.setPlayConfigDetails(2, 2, rate, 256);
    eq.prepareToPlay(rate, 256);
    juce::AudioBuffer<float> audio(2, 48000);
    juce::MidiBuffer midi;
    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        for (int n = 0; n < audio.getNumSamples(); ++n)
        {
            const double phase = juce::MathConstants<double>::twoPi * n / rate;
            audio.setSample(ch, n, (float) (0.13 * std::sin(241.0 * phase)
                                   + 0.04 * std::cos((1371.0 + 73.0 * ch) * phase)));
        }

    // The same automation falls inside different host blocks in each render.
    constexpr int interval = 1207;
    for (int offset = 0; offset < audio.getNumSamples();)
    {
        if (offset % interval == 0)
        {
            const int event = offset / interval;
            set(eq, "LowFrequency", event % 2 == 0 ? 20.0f : 20000.0f);
            set(eq, "LowQ", event % 3 == 0 ? 12.0f : 0.25f);
            set(eq, "LowDirection", (float) (event % 2));
        }
        const int size = std::min({ blockSize, interval - offset % interval, audio.getNumSamples() - offset });
        juce::AudioBuffer<float> block(audio.getArrayOfWritePointers(), 2, offset, size);
        eq.processBlock(block, midi);
        offset += size;
    }
    return audio;
}
}

void runDynamicEqReferenceTests()
{
    testMeasuredTransfer();
    const float classic = toneGain(2600.0, 2600.0f, 4.0f, false, 0.5f, true);
    const float cut = toneGain(2600.0, 2600.0f, 4.0f, false);
    const float boost = toneGain(2600.0, 2600.0f, 4.0f, true);
    const float quiet = toneGain(2600.0, 2600.0f, 4.0f, true, 0.001f);
    const float broad = toneGain(1500.0, 1000.0f, 0.6f, false);
    const float narrow = toneGain(1500.0, 1000.0f, 6.0f, false);
    std::cout << "Dynamic EQ at 2.6 kHz (cut / boost / below threshold): " << cut << " / "
              << boost << " / " << quiet << " dB; at 1.5 kHz with centre 1 kHz (Q 0.6 / 6): "
              << broad << " / " << narrow << " dB\n";
    if (std::abs(classic + 9.0f) > 0.05f || std::abs(cut + 7.46f) > 0.1f || std::abs(boost - 7.47f) > 0.1f || std::abs(quiet) > 0.001f
        || broad > -5.0f || std::abs(narrow) > 1.0f)
        throw std::runtime_error("Dynamic EQ frequency, Q, direction or threshold response is incorrect.");

    for (const double rate : { 22050.0, 48000.0, 192000.0 })
    {
        const auto a = automated(rate, 17);
        const auto b = automated(rate, 256);
        for (int ch = 0; ch < a.getNumChannels(); ++ch)
            for (int n = 0; n < a.getNumSamples(); ++n)
            {
                const float value = a.getSample(ch, n);
                if (!std::isfinite(value) || std::abs(value) > 1.0f || std::abs(value - b.getSample(ch, n)) > 2e-6f)
                    throw std::runtime_error("Dynamic EQ retuning is unstable or depends on host blocks.");
            }
    }
}
