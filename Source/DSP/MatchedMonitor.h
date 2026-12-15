#pragma once
#include "ProgramLoudness.h"

namespace oxygen::dsp
{
    // Audition only. The dry path has already been delayed by the rack latency.
    // Attenuate the louder path, so comparison never adds gain to either signal.
    class MatchedMonitor
    {
        using Filter = juce::dsp::IIR::Filter<double>;
        std::array<Filter, 4> shelf, highPass;
        juce::LinearSmoothedValue<double> dryMix, wetMix;
        double dryPower = 0, wetPower = 0, decay = 0;
        int countdown = 0;

    public:
        enum Mode { off, original, processed };
        std::atomic<Mode> mode { off };

        void prepare(double rate)
        {
            for (size_t i = 0; i < shelf.size(); ++i)
            {
                shelf[i].coefficients = makeKWeightingShelf(rate);
                highPass[i].coefficients = makeKWeightingHighPass(rate);
            }
            decay = std::exp(-1.0 / (rate * 2.0));
            dryMix.reset(rate, 0.015);
            wetMix.reset(rate, 0.015);
            reset();
        }

        void reset()
        {
            for (auto& f : shelf) f.reset();
            for (auto& f : highPass) f.reset();
            dryPower = wetPower = 0;
            countdown = 0;
            dryMix.setCurrentAndTargetValue(0);
            wetMix.setCurrentAndTargetValue(1);
        }

        bool active() const
        {
            return mode.load() != off || dryMix.isSmoothing() || wetMix.isSmoothing()
                || dryMix.getCurrentValue() > 0 || wetMix.getCurrentValue() < 1;
        }

        template<typename Sample>
        void process(juce::AudioBuffer<Sample>& wet, const juce::AudioBuffer<double>& dry)
        {
            const auto selected = mode.load();
            auto* const* out = wet.getArrayOfWritePointers();
            const auto* const* in = dry.getArrayOfReadPointers();
            for (int n = 0; n < wet.getNumSamples(); ++n)
            {
                double d = 0, w = 0;
                for (int ch = 0; ch < wet.getNumChannels(); ++ch)
                {
                    const auto i = (size_t) ch * 2;
                    d += juce::square(highPass[i].processSample(shelf[i].processSample(in[ch][n])));
                    w += juce::square(highPass[i+1].processSample(shelf[i+1].processSample(out[ch][n])));
                }
                dryPower += (1 - decay) * (d - dryPower);
                wetPower += (1 - decay) * (w - wetPower);
                if (--countdown <= 0 || n == 0)
                {
                    countdown = 128;
                    const auto ratio = std::sqrt((dryPower + 1e-10) / (wetPower + 1e-10));
                    dryMix.setTargetValue(selected == original ? std::min(1.0, 1.0 / ratio) : 0.0);
                    wetMix.setTargetValue(selected == original ? 0.0 : selected == processed ? std::min(1.0, ratio) : 1.0);
                }
                const auto a = dryMix.getNextValue(), b = wetMix.getNextValue();
                for (int ch = 0; ch < wet.getNumChannels(); ++ch)
                    out[ch][n] = (Sample) (a * in[ch][n] + b * out[ch][n]);
            }
        }
    };
}
