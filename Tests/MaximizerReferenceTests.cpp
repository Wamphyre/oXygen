#include "../Source/Modules/MaximizerModule.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
using oxygen::MaximizerModule;

void set(MaximizerModule& limiter, const char* name, float value)
{
    auto* param = limiter.apvts.getParameter(name);
    param->setValueNotifyingHost(param->convertTo0to1(value));
}

void prepare(MaximizerModule& limiter, double rate, int channels)
{
    limiter.setPlayConfigDetails(channels, channels, rate, 128);
    limiter.prepareToPlay(rate, 128);
}

void process(MaximizerModule& limiter, juce::AudioBuffer<float>& audio)
{
    juce::MidiBuffer midi;
    constexpr int blocks[] { 13, 1, 217, 128, 501, 3 };
    int step = 0;
    for (int offset = 0; offset < audio.getNumSamples();)
    {
        const int size = juce::jmin(blocks[step++ % 6], audio.getNumSamples() - offset);
        juce::AudioBuffer<float> block(audio.getArrayOfWritePointers(), audio.getNumChannels(), offset, size);
        limiter.processBlock(block, midi);
        offset += size;
    }
}

void testAttack()
{
    MaximizerModule limiter;
    set(limiter, "Threshold", 0.0f);
    set(limiter, "Ceiling", -6.0f);
    prepare(limiter, 48000.0, 2);
    juce::AudioBuffer<float> audio(2, 6000);
    audio.clear();
    constexpr int hit = 3000;
    audio.setSample(0, hit, 2.0f);
    for (int n = 0; n < audio.getNumSamples(); ++n)
        audio.setSample(1, n, 0.25f);
    process(limiter, audio);
    const auto* probe = audio.getReadPointer(1);
    const int arrival = hit + limiter.getLatencySamples();
    float largestStep = 0.0f;
    for (int i = arrival - 320; i <= arrival; ++i)
        largestStep = juce::jmax(largestStep, std::abs(probe[i] - probe[i - 1]));
    if (largestStep > 0.003f || probe[arrival] >= 0.08f || std::abs(audio.getSample(0, arrival)) > 0.502f)
        throw std::runtime_error("Lookahead gain must ramp across the quiet channel and catch the peak.");
    std::cout << "Maximizer lookahead, largest step on a 0.25 DC probe: " << largestStep << '\n';
}

double measureSineDistortion(float softClip)
{
    constexpr int rate = 48000, count = rate / 4, start = rate / 2;
    MaximizerModule limiter;
    set(limiter, "Threshold", -12.0f);
    set(limiter, "Ceiling", -1.0f);
    set(limiter, "SoftClip", softClip);
    prepare(limiter, rate, 1);
    juce::AudioBuffer<float> tone(1, rate);
    const auto omega = juce::MathConstants<double>::twoPi * 1000.0 / rate;
    for (int n = 0; n < rate; ++n)
        tone.setSample(0, n, (float) (0.8 * std::sin(omega * n)));
    process(limiter, tone);
    double sine = 0.0, cosine = 0.0;
    for (int n = start; n < start + count; ++n)
    {
        const double sample = tone.getSample(0, n);
        sine += sample * std::sin(omega * n);
        cosine += sample * std::cos(omega * n);
    }
    const double fundamental = 2.0 * (sine * sine + cosine * cosine) / count;
    if (fundamental < count * 0.1)
        throw std::runtime_error("Soft clip comparison lost its fundamental.");
    double residual = 0.0;
    for (int n = start; n < start + count; ++n)
    {
        const double fit = (2.0 / count) * (sine * std::sin(omega * n) + cosine * std::cos(omega * n));
        residual += juce::square(tone.getSample(0, n) - fit);
    }
    return std::sqrt(residual / fundamental);
}

void testInterSamplePeak(float driveDb, float clipPercent)
{
    for (const double rate : { 44100.0, 48000.0, 96000.0 })
    {
        MaximizerModule limiter;
        set(limiter, "Threshold", -driveDb);
        set(limiter, "SoftClip", clipPercent);
        set(limiter, "Ceiling", -1.0f);
        prepare(limiter, rate, 1);
        juce::AudioBuffer<float> tone(1, 8192);
        // A tone at Fs/4 with a 45-degree phase hides 3.01 dB between samples.
        // At amplitude 1.2 its sample peaks fall below the requested ceiling.
        for (int n = 0; n < tone.getNumSamples(); ++n)
        {
            const double fade = juce::jlimit(0.0, 1.0, juce::jmin(n / 1024.0, (7000 - n) / 1024.0));
            const double phase = juce::MathConstants<double>::pi * (0.5 * n + 0.25);
            tone.setSample(0, n, (float) (1.2 * fade * std::sin(phase)));
        }
        process(limiter, tone);
        juce::WindowedSincInterpolator reference;
        std::vector<float> upsampled((size_t) tone.getNumSamples() * 16);
        reference.process(1.0 / 16.0, tone.getReadPointer(0), upsampled.data(),
                          (int) upsampled.size(), tone.getNumSamples(), 0);
        float peak = 0.0f;
        for (auto value : upsampled)
            peak = juce::jmax(peak, std::abs(value));
        const float db = juce::Decibels::gainToDecibels(peak);
        if (db > -0.95f || db < -2.0f)
            throw std::runtime_error("Intersample-only peak escaped limiting or was excessively attenuated.");
        std::cout << "Maximizer Fs/4 tone, " << driveDb << " dB drive, " << clipPercent
                  << "% soft clip, 16x reconstructed peak at " << rate << " Hz: " << db << " dBTP\n";
    }
}

void testBypassResume()
{
    MaximizerModule limiter;
    set(limiter, "Threshold", 0.0f);
    prepare(limiter, 44100.0, 1);
    juce::AudioBuffer<float> audio(1, 4096);
    for (int n = 0; n < audio.getNumSamples(); ++n)
        audio.setSample(0, n, 0.2f);
    process(limiter, audio);
    // Starting the oversampled clip path on a subthreshold signal must leave
    // a continuous output while its FIR fills and the mix moves.
    for (float amount : { 100.0f, 0.0f, 60.0f, 0.0f })
    {
        set(limiter, "SoftClip", amount);
        for (int n = 0; n < audio.getNumSamples(); ++n)
            audio.setSample(0, n, 0.2f);
        process(limiter, audio);
        for (int n = 0; n < audio.getNumSamples(); ++n)
            if (std::abs(audio.getSample(0, n) - 0.2f) > 0.003f)
                throw std::runtime_error("Soft clip automation interrupted a subthreshold signal.");
    }
    set(limiter, "Bypass", 1.0f);
    audio.clear();
    process(limiter, audio);
    set(limiter, "Bypass", 0.0f);
    audio.clear();
    process(limiter, audio);
    if (audio.getMagnitude(0, audio.getNumSamples()) > 1.0e-6f)
        throw std::runtime_error("Maximizer replayed audio from before bypass.");

    // The wet FIR's low-frequency group delay must agree with the integer bypass delay.
    audio.clear();
    audio.setSample(0, 256, 0.1f);
    process(limiter, audio);
    double moment = 0.0, sum = 0.0;
    for (int n = 0; n < audio.getNumSamples(); ++n)
    {
        moment += (n - 256) * (double) audio.getSample(0, n);
        sum += audio.getSample(0, n);
    }
    if (std::abs(sum) < 0.09 || std::abs(moment / sum - limiter.getLatencySamples()) > 0.03)
        throw std::runtime_error("Maximizer active and bypass signals have different group delays.");
}
}

void runMaximizerReferenceTests()
{
    testAttack();
    const double clean = measureSineDistortion(0.0f);
    const double clipped = measureSineDistortion(100.0f);
    std::cout << "Maximizer 1 kHz THD+N (0% / 100% soft clip): " << clean * 100.0 << "% / "
              << clipped * 100.0 << "%\n";
    if (clean > 0.002 || clipped < 0.05)
        throw std::runtime_error("Clean limiting and saturated limiting must give distinct distortion readings.");
    testInterSamplePeak(0.0f, 0.0f);
    testInterSamplePeak(12.0f, 100.0f);
    testBypassResume();
}
