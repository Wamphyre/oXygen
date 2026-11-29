#include "../Source/Modules/StemEqModule.h"
#include "../Source/Modules/UnlimiterModule.h"
#include <array>
#include <cmath>
#include <iostream>
#include <random>
#include <stdexcept>

namespace
{
    constexpr int rate = 48000;
    const double phase = juce::MathConstants<double>::twoPi / rate;

    void check(bool success, const char* message)
    {
        if (!success) throw std::runtime_error(message);
    }

    void set(oxygen::OptionalModule& m, const juce::String& id, float value)
    {
        auto* p = m.apvts.getParameter(id);
        check(p != nullptr, "Restoration parameter missing");
        p->setValueNotifyingHost(p->convertTo0to1(value));
    }

    template <typename Module>
    juce::AudioBuffer<float> run(Module& m, const juce::AudioBuffer<float>& source,
                                 int blockSize = 256, double sampleRate = rate)
    {
        const int channels = source.getNumChannels();
        m.setPlayConfigDetails(channels, channels, sampleRate, blockSize);
        m.prepareToPlay(sampleRate, blockSize);
        juce::AudioBuffer<float> result(source);
        juce::MidiBuffer midi;
        for (int offset = 0; offset < result.getNumSamples(); offset += blockSize)
        {
            juce::AudioBuffer<float> block(result.getArrayOfWritePointers(), channels, offset,
                                            std::min(blockSize, result.getNumSamples() - offset));
            m.processBlock(block, midi);
        }
        return result;
    }

    double component(const juce::AudioBuffer<float>& a, int delay, double hz, bool side)
    {
        double sine = 0.0, cosine = 0.0;
        for (int n = rate / 2; n < rate; ++n)
        {
            const float l = a.getSample(0, n + delay), r = a.getSample(1, n + delay);
            const double x = 0.5 * (side ? l - r : l + r);
            sine += x * std::sin(phase * hz * n);
            cosine += x * std::cos(phase * hz * n);
        }
        return 4.0 * std::hypot(sine, cosine) / rate;
    }

    void testStems()
    {
        const int count = rate + 4096;
        juce::AudioBuffer<float> mix(2, count);
        std::vector<float> percussion((size_t) count);
        std::mt19937 generator(494);
        std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
        for (int n = 0; n < count; ++n)
        {
            const auto t = phase * n;
            const float drum = noise(generator) * 0.32f * std::exp(-(n % 9211) / 130.0f);
            percussion[(size_t) n] = drum;
            float vowels = 0.0f;
            for (int h = 1; h <= 7; ++h)
                vowels += (float) (0.15 / (1.0 + 0.23 * h) * std::cos(h * 211.0 * t));
            const float mid = vowels + (float) (0.28 * std::sin(62.0 * t)) + drum;
            const float side = (float) (0.18 * std::sin(997.0 * t));
            mix.setSample(0, n, mid + side);
            mix.setSample(1, n, mid - side);
        }
        std::array<juce::AudioBuffer<float>, 4> stems;
        const std::array<juce::String, 4> names { "Vocal", "Bass", "Drums", "Other" };
        int delay = 0;
        for (size_t stem = 0; stem < names.size(); ++stem)
        {
            oxygen::StemEqModule eq;
            set(eq, "Bypass", 0.0f);
            set(eq, names[stem] + "Solo", 1.0f);
            stems[stem] = run(eq, mix);
            delay = eq.getLatencySamples();
        }
        float worst = 0.0f;
        for (int n = delay; n < count; ++n)
            for (int ch = 0; ch < 2; ++ch)
            {
                float sum = 0.0f;
                for (auto& s : stems) sum += s.getSample(ch, n);
                worst = std::max(worst, std::abs(sum - mix.getSample(ch, n - delay)));
            }

        const auto bassRecovery = component(stems[1], delay, 62.0, false) / component(mix, 0, 62.0, false);
        const auto vocalRecovery = component(stems[0], delay, 633.0, false) / component(mix, 0, 633.0, false);
        const auto sideRecovery = component(stems[3], delay, 997.0, true) / component(mix, 0, 997.0, true);
        double drumDot = 0.0, drumEnergy = 0.0;
        for (int n = rate / 3; n < rate; ++n)
        {
            drumDot += percussion[(size_t) n] * stems[2].getSample(0, n + delay);
            drumEnergy += juce::square(percussion[(size_t) n]);
        }
        const double drumRecovery = drumDot / drumEnergy;
        std::cout << "Stem EQ component transfer (bass, vocal harmonic, other, drum projection): "
                  << bassRecovery << ", " << vocalRecovery << ", " << sideRecovery << ", " << drumRecovery
                  << "; four-stem sum max error " << worst << '\n';
        check(worst < 2.0e-5f, "Stem solo signals do not reconstruct the original mix");
        check(bassRecovery > 0.85 && vocalRecovery > 0.60 && sideRecovery > 0.85 && drumRecovery > 0.45,
              "Stem EQ lost component specificity on the labelled fixture");
        check(component(stems[1], delay, 997.0, true) < 0.01 && component(stems[0], delay, 997.0, true) < 0.01,
              "Isolated side tone leaked excessively into vocal/bass stems");

        oxygen::StemEqModule eq;
        set(eq, "Bypass", 0);
        set(eq, "OtherBellFreq", 997);
        set(eq, "OtherBellQ", 1.4f);
        set(eq, "OtherBellGain", 6);
        const auto shaped = run(eq, mix);
        const auto irregular = run(eq, mix, 71);
        const auto lift = juce::Decibels::gainToDecibels(component(shaped, delay, 997, true) / component(mix, 0, 997, true));
        check(lift > 5.0 && lift < 6.2, "Other stem bell did not lift the selected tone");
        for (int ch = 0; ch < 2; ++ch)
            for (int n = 0; n < count; ++n)
                check(std::abs(shaped.getSample(ch, n) - irregular.getSample(ch, n)) < 1.0e-6f,
                      "Stem EQ depends on host block partitions");
    }

    void testUnlimiter()
    {
        const int count = rate / 2;
        juce::AudioBuffer<float> original(1, count), clipped(1, count);
        for (int n = 0; n < count; ++n)
        {
            const float sample = (float) std::sin(phase * 517 * n);
            original.setSample(0, n, sample);
            clipped.setSample(0, n, juce::jlimit(-0.65f, 0.65f, sample));
        }
        oxygen::UnlimiterModule m;
        set(m, "Bypass", 0); set(m, "Threshold", -6.0f); set(m, "Amount", 100);
        const auto restored = run(m, clipped, 41);
        const auto baseline = run(m, clipped, 512);
        const int delay = m.getLatencySamples();
        double before = 0.0, after = 0.0;
        for (int n = rate / 5; n < count - delay; ++n)
        {
            const float sample = restored.getSample(0, n + delay);
            before += juce::square(original.getSample(0, n) - clipped.getSample(0, n));
            after += juce::square(original.getSample(0, n) - sample);
            check(std::abs(sample - baseline.getSample(0, n + delay)) < 1.0e-6f, "Unlimiter block dependence");
            check(std::isfinite(sample) && std::abs(sample) < 1.31f, "Unbounded peak reconstruction");
        }
        const auto improvement = 10.0 * std::log10(before / after);
        std::cout << "Unlimiter clipped sine recovery error improvement " << improvement << " dB\n";
        check(improvement > 6.0, "Unlimiter failed to recover a known clipped waveform");
        for (int n = 0; n < count; ++n)
            clipped.setSample(0, n, 0.1f * original.getSample(0, n));
        // An isolated clean transient exceeds the threshold for only a few samples.
        // The soft-limiting estimator should leave its original crest intact.
        clipped.setSample(0, count / 2, 0.93f);
        const auto quiet = run(m, clipped);
        for (int n = 0; n < count - delay; ++n)
            check(juce::exactlyEqual(quiet.getSample(0, n + delay), clipped.getSample(0, n)), "Unlimiter alters a quiet signal or an isolated undamaged crest");
    }

    template <typename Module>
    void testLatency()
    {
        for (const double sampleRate : { 22050.0, 48000.0, 96000.0, 192000.0 })
        {
            juce::AudioBuffer<float> impulse(1, 18000);
            impulse.clear();
            impulse.setSample(0, 17, 0.5f);
            Module module;
            const auto bypass = run(module, impulse, 73, sampleRate);
            set(module, "Bypass", 0);
            const auto neutral = run(module, impulse, 256, sampleRate);
            for (int n = 0; n < impulse.getNumSamples(); ++n)
            {
                const float expected = n == 17 + module.getLatencySamples() ? 0.5f : 0.0f;
                check(juce::exactlyEqual(bypass.getSample(0, n), expected) && juce::exactlyEqual(neutral.getSample(0, n), expected),
                      "Bypass and neutral restoration latencies do not match PDC");
            }
        }
    }
}

void runRestorationModuleTests()
{
    testStems();
    testUnlimiter();
    testLatency<oxygen::StemEqModule>();
    testLatency<oxygen::UnlimiterModule>();
}
