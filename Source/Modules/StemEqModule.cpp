#include "StemEqModule.h"
#include <algorithm>
#include <cmath>

namespace oxygen
{
    namespace
    {
        constexpr std::array<const char*, 4> stemNames { "Vocal", "Bass", "Drums", "Other" };
    }

    StemEqModule::Settings StemEqModule::Controls::read() const noexcept
    {
        return { gain->load(), low->load(), frequency->load(), q->load(),
                 bell->load(), high->load(), solo->load() >= 0.5f };
    }

    juce::AudioProcessorValueTreeState::ParameterLayout StemEqModule::makeLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;
        for (const juce::String name : stemNames)
        {
            const auto add = [&](const char* id, const char* label, juce::NormalisableRange<float> range, float initial)
            {
                layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(name + id, 1),
                               name + " " + label, range, initial));
            };
            layout.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(name + "Solo", 1),
                                                                   name + " Solo", false));
            add("Gain", "Trim (dB)", { -24.0f, 12.0f, 0.1f }, 0.0f);
            add("LowShelf", "Low shelf 180 Hz (dB)", { -12.0f, 12.0f, 0.1f }, 0.0f);
            add("BellFreq", "Bell frequency (Hz)", { 30.0f, 20000.0f, 1.0f, 0.3f }, 1000.0f);
            add("BellQ", "Bell Q", { 0.3f, 8.0f, 0.01f, 0.5f }, 1.0f);
            add("BellGain", "Bell gain (dB)", { -18.0f, 18.0f, 0.1f }, 0.0f);
            add("HighShelf", "High shelf 6 kHz (dB)", { -12.0f, 12.0f, 0.1f }, 0.0f);
        }
        return layout;
    }

    StemEqModule::StemEqModule() : StemMixModule("Stem EQ", makeLayout())
    {
        for (size_t i = 0; i < controls.size(); ++i)
        {
            const juce::String prefix(stemNames[i]);
            const auto param = [&](const char* suffix) { return apvts.getRawParameterValue(prefix + suffix); };
            controls[i] = { param("Gain"), param("LowShelf"), param("BellFreq"), param("BellQ"),
                            param("BellGain"), param("HighShelf"), param("Solo") };
        }
    }

    bool StemEqModule::updateStemGains(GainCurves& gains, const std::vector<float>& frequencies,
                                       double sampleRate, bool refreshAll)
    {
        std::array<Settings, stemCount> next;
        bool anySolo = false;
        for (size_t i = 0; i < controls.size(); ++i)
        {
            next[i] = controls[i].read();
            anySolo |= next[i].solo;
        }
        if (!refreshAll && next == cachedSettings)
            return !neutral;
        neutral = !anySolo;
        const bool previouslySoloed = std::any_of(cachedSettings.begin(), cachedSettings.end(),
                                                   [](const auto& entry) { return entry.solo; });
        for (size_t i = 0; i < gains.size(); ++i)
        {
            const auto& s = next[i];
            const bool mute = anySolo && !s.solo;
            neutral &= std::max({ std::abs(s.gain), std::abs(s.low), std::abs(s.bell), std::abs(s.high) }) < 1.0e-7f;
            const auto& old = cachedSettings[i];
            const bool oldMuted = previouslySoloed && !old.solo;
            if (!refreshAll && s == old && mute == oldMuted)
                continue;
            const float centre = std::min(s.frequency, (float) sampleRate * 0.49f);
            const float gain = juce::Decibels::decibelsToGain(s.bell);
            for (size_t k = 0; k < gains[i].size(); ++k)
            {
                const float hz = frequencies[k];
                const float ratio = hz / centre;
                const float distance = (1.0f - ratio * ratio) * s.q;
                const float d2 = distance * distance;
                const float r2 = ratio * ratio;
                const float bellGain = std::sqrt((d2 + r2 * gain) / (d2 + r2 / gain));
                const float trimDb = s.gain + s.low * shelfWeight(hz, 180.0f)
                                             + s.high * (1.0f - shelfWeight(hz, 6000.0f));
                gains[i][k] = mute ? 0.0f : juce::Decibels::decibelsToGain(trimDb) * bellGain;
            }
        }
        cachedSettings = next;
        return !neutral;
    }

}
