#include "../Source/Modules/OptionalModule.h"
#include "../Source/Modules/SpectralModules.h"
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
using Audio = juce::AudioBuffer<float>;
using Kind = oxygen::SpectralKind;
using Settings = std::initializer_list<std::pair<const char*, float>>;

void expect(bool condition, const char* failure)
{
    if (!condition) throw std::runtime_error(failure);
}

Audio stereoFixture(double rate)
{
    Audio signal(2, juce::roundToInt(rate * 1.2));
    const double twoPi = juce::MathConstants<double>::twoPi;
    for (int n = 0; n < signal.getNumSamples(); ++n)
    {
        const double t = n / rate;
        const double beat = std::exp(-12.0 * std::fmod(t, 0.23));
        const float mid = (float) ((0.16 + 0.44 * beat) * std::sin(twoPi * 61.0 * t)
                                 + 0.06 * std::sin(twoPi * 124.0 * t));
        const float side = (float) ((0.18 + 0.13 * beat) * std::sin(twoPi * 2870.0 * t)
                                  + 0.075 * std::sin(twoPi * 7390.0 * t));
        signal.setSample(0, n, mid + side);
        signal.setSample(1, n, mid - side);
    }
    return signal;
}

Audio render(Kind kind, const Audio& input, double rate, int blockSize, Settings settings, bool enabled = true)
{
    auto module = oxygen::makeSpectralModule(kind);
    auto& processor = dynamic_cast<oxygen::OptionalModule&>(*module);
    expect(processor.getBypassParameter()->getValue() > 0.5f, "New spectral module must start bypassed");
    if (enabled) processor.getBypassParameter()->setValueNotifyingHost(0.0f);
    for (const auto& [key, value] : settings)
    {
        auto* parameter = processor.apvts.getParameter(key);
        expect(parameter != nullptr, "Missing spectral module parameter");
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    }
    const int channels = input.getNumChannels();
    processor.setPlayConfigDetails(channels, channels, rate, blockSize);
    processor.prepareToPlay(rate, blockSize);
    expect(processor.getLatencySamples() == 0, "Causal spectral processor reports delay");
    Audio out(input);
    juce::MidiBuffer midi;
    for (int n = 0; n < out.getNumSamples(); n += blockSize)
    {
        Audio block(out.getArrayOfWritePointers(), channels, n, std::min(blockSize, out.getNumSamples() - n));
        processor.processBlock(block, midi);
    }
    return out;
}

float difference(const Audio& a, const Audio& b)
{
    float maxDiff = 0;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int n = 0; n < a.getNumSamples(); ++n)
        {
            const float sample = a.getSample(ch, n);
            expect(std::isfinite(sample), "Nonfinite output from spectral module");
            maxDiff = std::max(maxDiff, std::abs(sample - b.getSample(ch, n)));
        }
    return maxDiff;
}

double componentLevel(const Audio& audio, bool mid)
{
    double sum = 0;
    for (int n = audio.getNumSamples()/2; n < audio.getNumSamples(); ++n)
    {
        const double l = audio.getSample(0, n), r = audio.getSample(1, n);
        const double sample = mid ? l + r : l - r;
        sum += sample * sample;
    }
    return 10.0 * std::log10(sum);
}
}

void runSpectralModuleTests()
{
    constexpr double rate = 48000.0;
    const auto input = stereoFixture(rate);
    constexpr std::array kinds { Kind::bassControl, Kind::clarity, Kind::impact, Kind::lowEndFocus,
                                 Kind::spectralShaper, Kind::stabilizer };
    constexpr std::array params { "PeakThreshold", "Amount", "LowAmount", "Contrast", "Amount", "Amount" };
    constexpr std::array values { -18.0f, 70.0f, 65.0f, 65.0f, 70.0f, 65.0f };
    for (size_t i = 0; i < kinds.size(); ++i)
    {
        const auto bypass = render(kinds[i], input, rate, 256, { { params[i], values[i] } }, false);
        expect(difference(bypass, input) < 1.0e-8f, "Bypassed optional processor changed samples");
        const auto neutral = render(kinds[i], input, rate, 256, {});
        expect(difference(neutral, input) < 2.0e-6f, "Neutral optional processor changed samples");

        const auto a = render(kinds[i], input, rate, 256, { { params[i], values[i] } });
        const auto b = render(kinds[i], input, rate, 37, { { params[i], values[i] } });
        expect(difference(a, b) < 3.0e-6f, "Spectral modulation follows host block boundaries");
        expect(difference(a, input) > 0.002f, "Active spectral control produced no change");
        const double mid = componentLevel(a, true) - componentLevel(input, true);
        const double side = componentLevel(a, false) - componentLevel(input, false);
        switch (kinds[i])
        {
            case Kind::bassControl: expect(mid < -3 && std::abs(side) < 0.2, "Bass peak control locality"); break;
            case Kind::clarity: expect(std::abs(mid) < 0.3 && side < -0.4, "Clarity missed stereo side energy"); break;
            case Kind::impact: expect(mid > 2 && std::abs(side) < 0.2, "Impact low-band expansion"); break;
            case Kind::lowEndFocus: expect(mid > 0.2 && std::abs(side) < 0.1, "Low contrast control locality"); break;
            case Kind::spectralShaper: expect(std::abs(mid) < 0.2 && side < -2, "Shaper missed high-frequency resonance"); break;
            case Kind::stabilizer:
                expect(std::abs(side - mid) > 0.5, "Stabilizer applied only broadband gain"); break;
        }
    }

    const auto compressed = render(Kind::impact, input, rate, 128, { { "LowAmount", -70 } });
    expect(componentLevel(compressed, true) < componentLevel(input, true) - 2,
           "Negative Impact amount should reduce bass crests");
    const auto selected = render(Kind::spectralShaper, input, rate, 128, { { "Amount", 80 },
                                { "LowHz", 8500 }, { "HighHz", 16500 }, { "Mode", 2 } });
    const auto wide = render(Kind::spectralShaper, input, rate, 128, { { "Amount", 80 },
                            { "LowHz", 1500 }, { "HighHz", 10000 }, { "Mode", 2 } });
    expect(componentLevel(wide, false) < componentLevel(selected, false) - 1,
           "Action region failed to isolate the selected harshness range");
    const auto noBands = render(Kind::stabilizer, input, rate, 128, { { "Amount", 100 },
                               { "LowStrength", 0 }, { "MidStrength", 0 }, { "HighStrength", 0 } });
    expect(difference(noBands, input) < 2.0e-6f, "Stabilizer adjusted regions at zero strength");
    const auto focus = render(Kind::lowEndFocus, input, rate, 128, { { "Contrast", -65 }, { "Character", 1 } });
    expect(componentLevel(focus, true) < componentLevel(input, true) - 0.2,
           "Negative contrast failed to soften the dominant bass notes");

    // A mono bus with sample rates on either side of the nominal 48 kHz setup
    // exercises transform sizing, Nyquist bounds and the single-channel detector.
    for (const double testRate : { 22050.0, 96000.0 })
    {
        const auto stereo = stereoFixture(testRate);
        Audio mono(1, stereo.getNumSamples());
        mono.copyFrom(0, 0, stereo, 0, 0, mono.getNumSamples());
        for (size_t i = 0; i < kinds.size(); ++i)
        {
            const auto out = render(kinds[i], mono, testRate, 79, { { params[i], values[i] } });
            expect(difference(out, mono) > 1.0e-4f, "Spectral mono or sample-rate response lost");
        }
    }
    std::cout << "PASS six causal spectral processors, stereo band selectivity, mono and block partitioning\n";
}
