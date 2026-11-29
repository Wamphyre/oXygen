#include "../Source/Modules/VintageModules.h"
#include "../Source/Modules/OptionalModule.h"
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
using oxygen::MasteringModule;
using oxygen::VintageKind;

void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

void set(MasteringModule& module, const char* id, float value)
{
    auto* parameter = static_cast<oxygen::OptionalModule&>(module).apvts.getParameter(id);
    require(parameter != nullptr, "Missing Vintage control");
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

juce::AudioBuffer<float> render(MasteringModule& module, const juce::AudioBuffer<float>& input,
                                double rate, int block)
{
    module.setPlayConfigDetails(input.getNumChannels(), input.getNumChannels(), rate, block);
    module.prepareToPlay(rate, block);
    juce::AudioBuffer<float> result(input);
    juce::MidiBuffer midi;
    for (int start = 0; start < result.getNumSamples(); start += block)
    {
        const int count = std::min(block, result.getNumSamples() - start);
        juce::AudioBuffer<float> chunk(result.getArrayOfWritePointers(), result.getNumChannels(), start, count);
        module.processBlock(chunk, midi);
    }
    return result;
}

juce::AudioBuffer<float> tone(int frames, double rate, double hz, double peakDb)
{
    juce::AudioBuffer<float> signal(2, frames);
    const auto gain = juce::Decibels::decibelsToGain(peakDb);
    for (int n = 0; n < frames; ++n)
    {
        const auto s = (float) (gain * std::sin(juce::MathConstants<double>::twoPi * hz * n / rate));
        signal.setSample(0, n, s);
        signal.setSample(1, n, 0.5f * s);
    }
    return signal;
}

double gainOnTone(MasteringModule& module, double hz, double db)
{
    constexpr int rate = 48000;
    const auto input = tone(rate, rate, hz, db);
    const auto out = render(module, input, rate, 183);
    return juce::Decibels::gainToDecibels((double) out.getRMSLevel(0, rate / 2, rate / 2)
                                         / input.getRMSLevel(0, rate / 2, rate / 2));
}

float difference(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    float worst = 0.0f;
    for (int c = 0; c < a.getNumChannels(); ++c)
        for (int n = 0; n < a.getNumSamples(); ++n)
        {
            const float value = a.getSample(c, n) - b.getSample(c, n);
            require(std::isfinite(value), "Non-finite Vintage output");
            worst = std::max(worst, std::abs(value));
        }
    return worst;
}

void testBypassAndBlocks()
{
    for (const auto kind : { VintageKind::compressor, VintageKind::equalizer, VintageKind::limiter, VintageKind::tape })
    {
        auto module = oxygen::makeVintageModule(kind);
        const auto input = tone(12345, 44100, 673, -4);
        require(juce::exactlyEqual(difference(render(*module, input, 44100, 37), input), 0.0f), "Vintage factory bypass changed samples");
        set(*module, "Bypass", 0);
        switch (kind)
        {
            case VintageKind::compressor: set(*module, "Threshold", -30); break;
            case VintageKind::equalizer: set(*module, "LowMidBoost", 6); break;
            case VintageKind::limiter: set(*module, "Threshold", -14); break;
            case VintageKind::tape: set(*module, "InputDrive", 12); break;
        }
        for (const double rate : { 44100.0, 96000.0, 192000.0 })
        {
            const auto small = render(*module, input, rate, 37);
            const auto large = render(*module, input, rate, 512);
            require(difference(small, large) < 1.0e-6f, "Vintage response depends on callback size");
            require(difference(small, input) > 1.0e-4f, "Vintage setting failed to process audio");
            require(module->getLatencySamples() == 0, "Vintage block introduced unreported delay");
        }
    }
}

void testCompressor()
{
    auto module = oxygen::makeVintageModule(VintageKind::compressor);
    set(*module, "Bypass", 0);
    set(*module, "Threshold", -24);
    set(*module, "Ratio", 4);
    set(*module, "AutoGain", 0);
    const double low = gainOnTone(*module, 997, -30);
    const double mid = gainOnTone(*module, 997, -12);
    const double hot = gainOnTone(*module, 997, -1);
    require(std::abs(low) < 0.03 && std::abs(mid + 6.817) < 0.25 && std::abs(hot + 15.070) < 0.25,
            "Vintage Compressor 997 Hz transfer differs from the measured reference");
    require(std::abs(gainOnTone(*module, 55, -6) + 9.9895) < 0.35, "Vintage Compressor bass sensitivity");
    set(*module, "SidechainHP", 300);
    require(gainOnTone(*module, 55, -6) > -1.0, "Sidechain high-pass failed to reject low frequencies");
}

void testEqualizer()
{
    auto module = oxygen::makeVintageModule(VintageKind::equalizer);
    set(*module, "Bypass", 0);
    set(*module, "LowBoost", 6);
    require(std::abs(gainOnTone(*module, 45, -20) - 9.93) < 0.25, "Vintage EQ low boost");
    require(std::abs(gainOnTone(*module, 400, -20) - 2.58) < 0.25, "Vintage EQ low boost shoulder");
    set(*module, "LowBoost", 0);
    set(*module, "LowCut", 6);
    require(std::abs(gainOnTone(*module, 45, -20) + 14.63) < 0.35, "Vintage EQ low attenuation");
    set(*module, "LowCut", 0);
    set(*module, "HighBoost", 6);
    require(std::abs(gainOnTone(*module, 8000, -20) - 4.28) < 0.45, "Vintage EQ high boost");
}

void testLimiter()
{
    auto module = oxygen::makeVintageModule(VintageKind::limiter);
    set(*module, "Bypass", 0);
    set(*module, "Threshold", -10);
    set(*module, "Ceiling", -1);
    require(std::abs(gainOnTone(*module, 997, -30) - 9.3521) < 0.05, "Vintage Limiter drive");
    require(std::abs(gainOnTone(*module, 997, -6) - 4.9951) < 0.18, "Vintage Limiter transfer");
    for (int mode = 0; mode < 3; ++mode)
    {
        set(*module, "Mode", (float) mode);
        const auto out = render(*module, tone(20001, 48000, 55, 6), 48000, 17);
        require(out.getMagnitude(0, out.getNumSamples()) <= juce::Decibels::decibelsToGain(-1.0f) + 1.0e-6f,
                "Vintage Limiter exceeded the sample ceiling");
        for (int n = 0; n < out.getNumSamples(); ++n)
            require(std::abs(out.getSample(1, n) - 0.5f * out.getSample(0, n)) < 1.0e-6f,
                    "Vintage Limiter changed the stereo balance");
    }
}

void testTape()
{
    auto module = oxygen::makeVintageModule(VintageKind::tape);
    set(*module, "Bypass", 0);
    require(std::abs(gainOnTone(*module, 20, -36) + 13.32) < 0.7, "Tape low-end roll-off");
    require(std::abs(gainOnTone(*module, 45, -36) - 1.75) < 0.5, "Tape head bump");
    set(*module, "InputDrive", 24);
    const auto input = tone(48000, 48000, 1000, -6);
    const auto odd = render(*module, input, 48000, 256);
    set(*module, "Harmonics", 10);
    const auto even = render(*module, input, 48000, 256);
    double secondOdd = 0.0, secondEven = 0.0;
    for (int n = 24000; n < input.getNumSamples(); ++n)
    {
        const auto cosine = std::cos(juce::MathConstants<double>::twoPi * 2000 * n / 48000.0);
        secondOdd += odd.getSample(0, n) * cosine;
        secondEven += even.getSample(0, n) * cosine;
    }
    require(std::abs(secondEven) > std::abs(secondOdd) + 5.0, "Even harmonics control has no effect");
    juce::AudioBuffer<float> silence(1, 2048);
    silence.clear();
    set(*module, "InputDrive", -30);
    const auto silent = render(*module, silence, 48000, 17);
    require(silent.getMagnitude(0, 0, silent.getNumSamples()) < 1.0e-5f, "Tape emits DC on reset at nonzero bias");
}
}

void runVintageModuleTests()
{
    testBypassAndBlocks();
    testCompressor();
    testEqualizer();
    testLimiter();
    testTape();
    std::cout << "PASS Vintage transfer, stereo linking, sample ceiling, tape harmonics, bypass and block sizes\n";
}
