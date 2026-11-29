#pragma once

#include <JuceHeader.h>
#include <array>
#include <cmath>

namespace oxygen::dsp
{
    /**
        Four-band Linkwitz-Riley crossover with phase-matched branches.

        The centre split is followed by an all-pass section on each branch before
        the lower and upper splits. This gives both sides of the centre crossover
        the same accumulated phase response and avoids the mismatched branch
        topology that otherwise colours the signal around the crossover points.

        The reconstructed signal has flat magnitude and the combined phase
        response of the three crossovers. Parallel processing should mix
        filtered dry and wet bands to preserve this phase alignment.
    */
    template <typename SampleType>
    class FourBandCrossover
    {
    public:
        void prepare(const juce::dsp::ProcessSpec& spec)
        {
            sampleRate = spec.sampleRate;
            rootSplit.prepare(spec);
            lowSplit.prepare(spec);
            highSplit.prepare(spec);
            lowBranchAllPass.setType(juce::dsp::LinkwitzRileyFilterType::allpass);
            highBranchAllPass.setType(juce::dsp::LinkwitzRileyFilterType::allpass);
            lowBranchAllPass.prepare(spec);
            highBranchAllPass.prepare(spec);
            reset();
        }

        void reset()
        {
            rootSplit.reset();
            lowSplit.reset();
            highSplit.reset();
            lowBranchAllPass.reset();
            highBranchAllPass.reset();
            currentLowMid = static_cast<SampleType>(-1);
            currentMidHigh = static_cast<SampleType>(-1);
            currentHigh = static_cast<SampleType>(-1);
        }

        void setCrossovers(SampleType lowMid, SampleType midHigh, SampleType high)
        {
            const auto upper = static_cast<SampleType>(sampleRate * 0.45);
            const auto spacing = std::min(static_cast<SampleType>(20), upper / 4);
            lowMid = juce::jlimit(spacing, upper - 2 * spacing, lowMid);
            midHigh = juce::jlimit(lowMid + spacing, upper - spacing, midHigh);
            high = juce::jlimit(midHigh + spacing, upper, high);

            if (approximatelyEqual(lowMid, currentLowMid)
                && approximatelyEqual(midHigh, currentMidHigh)
                && approximatelyEqual(high, currentHigh))
                return;

            currentLowMid = lowMid;
            currentMidHigh = midHigh;
            currentHigh = high;

            rootSplit.setCutoffFrequency(midHigh);
            lowSplit.setCutoffFrequency(lowMid);
            highSplit.setCutoffFrequency(high);

            // Sum of the low/high outputs of a Linkwitz-Riley split is an
            // all-pass response. Matching these sections on opposite branches
            // keeps the four-way split phase coherent.
            lowBranchAllPass.setCutoffFrequency(high);
            highBranchAllPass.setCutoffFrequency(lowMid);
        }

        void processSample(int channel, SampleType input, std::array<SampleType, 4>& bands)
        {
            SampleType lowPath = 0;
            SampleType highPath = 0;
            rootSplit.processSample(channel, input, lowPath, highPath);

            const auto phaseMatchedLowPath = lowBranchAllPass.processSample(channel, lowPath);
            const auto phaseMatchedHighPath = highBranchAllPass.processSample(channel, highPath);

            lowSplit.processSample(channel, phaseMatchedLowPath, bands[0], bands[1]);
            highSplit.processSample(channel, phaseMatchedHighPath, bands[2], bands[3]);
        }

    private:
        using Filter = juce::dsp::LinkwitzRileyFilter<SampleType>;

        static bool approximatelyEqual(SampleType a, SampleType b)
        {
            return std::abs(a - b) <= static_cast<SampleType>(1.0e-4);
        }

        double sampleRate = 44100.0;
        Filter rootSplit;
        Filter lowSplit;
        Filter highSplit;
        Filter lowBranchAllPass;
        Filter highBranchAllPass;
        SampleType currentLowMid = static_cast<SampleType>(-1);
        SampleType currentMidHigh = static_cast<SampleType>(-1);
        SampleType currentHigh = static_cast<SampleType>(-1);
    };
}
