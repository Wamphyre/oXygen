#pragma once

#include "OptionalModule.h"
#include <array>
#include <vector>

namespace oxygen
{
    /** WOLA analysis and synthesis shared by modules that apply gain to estimated sources. */
    class StemMixModule : public OptionalModule
    {
    public:
        using OptionalModule::processBlock;
        void prepareToPlay(double sampleRate, int maximumBlockSize) final;
        void reset() final;
        void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) final;
        double getTailLengthSeconds() const final { return (double) frameSize / rate; }

    protected:
        using OptionalModule::OptionalModule;
        enum Stem { vocal, bass, drums, other, stemCount };
        using GainCurves = std::array<std::vector<float>, stemCount>;
        static float shelfWeight(float frequency, float crossover);

        // Called once per frame. Curves are preallocated in prepareToPlay.
        // A false result means all source gains are unity: render only aligned dry.
        virtual bool updateStemGains(GainCurves&, const std::vector<float>& frequencies,
                                     double sampleRate, bool refreshAll) = 0;

        // A module can replace only its vocal gain path. The shared transform,
        // dry delay and spectral history stay continuous across source changes.
        virtual void prepareVocalAnalysis(double, size_t, const std::vector<float>&) {}
        virtual const float* vocalWeightsForFrame(const std::vector<float>&, const std::vector<float>&,
                                                  const std::vector<float>&, const std::vector<float>&,
                                                  const std::vector<float>&) { return nullptr; }

    private:
        void analyseFrame(size_t channels);
        float estimatePitch() const;

        GainCurves curves;
        bool curvesValid = false;
        double rate = 48000.0;
        size_t frameSize = 2048, hopSize = 512, position = 0, hopPosition = 0;
        float memory = 0.0f;
        std::unique_ptr<juce::dsp::FFT> fft;
        std::array<std::vector<float>, 2> inputRing, outputRing, spectrum;
        std::vector<float> window, magnitude, midMagnitude, history, bassWeight, frequencyGrid;
        juce::LinearSmoothedValue<float> wet;
    };
}
