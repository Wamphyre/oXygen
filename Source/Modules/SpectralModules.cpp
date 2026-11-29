#include "SpectralModules.h"
#include "OptionalModule.h"
#include "../DSP/FourBandCrossover.h"
#include "../DSP/SmoothedBiquad.h"

#include <array>
#include <cmath>
#include <complex>
#include <vector>

namespace oxygen
{
namespace
{
using Layout = juce::AudioProcessorValueTreeState::ParameterLayout;
using Control = std::atomic<float>*;
using Filter = dsp::SmoothedBiquad<double>;

void addFloat(Layout& layout, const char* id, const char* name, float lo, float hi, float initial,
              const char* unit, float skew = 1.0f)
{
    const auto attributes = juce::AudioParameterFloatAttributes().withLabel(unit);
    layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name,
               juce::NormalisableRange<float>(lo, hi, 0.01f, skew), initial, attributes));
}

void addChoice(Layout& layout, const char* id, const char* name, const juce::StringArray& choices, int initial)
{
    layout.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID(id, 1), name, choices, initial));
}

float powerDb(float energy)
{
    return 10.0f * std::log10(std::max(energy, 1.0e-12f));
}

float timeStep(double rate, float ms, int samples = 1)
{
    return (float) -std::expm1(-1000.0 * samples / (rate * ms));
}

double gain(float db)
{
    return std::pow(10.0, db * 0.05);
}

constexpr int envelopeInterval = 32;

void setShelf(Filter& filter, double rate, float frequency, float gainDb)
{
    const auto c = juce::dsp::IIR::ArrayCoefficients<double>::makeLowShelf(rate,
                   std::min((double) frequency, rate * 0.43), std::sqrt(0.5), gain(gainDb));
    filter.setCoefficients({ c[0]/c[3], c[1]/c[3], c[2]/c[3], c[4]/c[3], c[5]/c[3] },
                           envelopeInterval);
}

Layout bassLayout()
{
    Layout layout;
    addFloat(layout, "Balance", "Balance", -12, 12, 0, "dB");
    addFloat(layout, "Punch", "Punch", -12, 12, 0, "dB");
    addFloat(layout, "Sustain", "Sustain", 0, 100, 0, "%");
    addFloat(layout, "PeakThreshold", "Peak Threshold", -36, 0, 0, "dBFS");
    addFloat(layout, "Character", "Peak Character", 0, 10, 3, "");
    return layout;
}

class BassControlModule final : public OptionalModule
{
public:
    using OptionalModule::processBlock;
    BassControlModule() : OptionalModule("Bass Control", bassLayout()) {}

    void prepareToPlay(double sampleRate, int maxBlockSize) override
    {
        rate = sampleRate;
        const juce::dsp::ProcessSpec spec { rate, (juce::uint32) std::max(1, maxBlockSize), 2 };
        detector.prepare(spec);
        detector.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
        detector.setCutoffFrequency((float) std::min(170.0, rate * 0.43));
        detector.setResonance(std::sqrt(0.5f));
        attack = timeStep(rate, 0.8f);
        rmsStep = timeStep(rate, 95.0f);
        reset();
    }

    void reset() override
    {
        detector.reset();
        shelf.reset();
        shelf.setCoefficients({}, 0);
        held = power = lastGain = 0.0f;
        tick = 0;
        running = false;
    }

    void processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&) override
    {
        if (isBypassed()) { if (running) reset(); return; }
        running = true;
        const int channels = audio.getNumChannels();
        if (channels == 0) return;
        const float release = timeStep(rate, 35.0f + 22.0f * character->load());
        const float thresholdDb = threshold->load();
        const float punchDb = punch->load(), balanceDb = balance->load(), sustainMix = sustain->load() * 0.01f;
        for (int n = 0; n < audio.getNumSamples(); ++n)
        {
            float peak = 0.0f, energy = 0.0f;
            for (int ch = 0; ch < channels; ++ch)
            {
                const float low = detector.processSample(ch, audio.getSample(ch, n));
                energy += low * low;
                peak = std::max(peak, std::abs(low));
            }
            held += (peak > held ? attack : release) * (peak - held);
            power += rmsStep * (energy / (float) channels - power);
            if (tick == 0)
            {
                const float peakDb = powerDb(held * held);
                const float bodyDb = powerDb(power);
                const float transient = juce::jlimit(0.0f, 1.0f, (peakDb - bodyDb - 2.0f) / 10.0f);
                const float activity = juce::jlimit(0.0f, 1.0f, (bodyDb + 70.0f) / 25.0f);
                const float sustainLift = activity * (1.0f - transient) * sustainMix * 6.0f;
                const float reduction = std::max(0.0f, peakDb - thresholdDb) * 0.97f;
                const float target = juce::jlimit(-24.0f, 18.0f, balanceDb + punchDb * transient + sustainLift - reduction);
                if (std::abs(target - lastGain) > 0.005f || (target == 0 && lastGain != 0))
                {
                    setShelf(shelf, rate, 170.0f, target);
                    lastGain = target;
                }
            }
            tick = (tick + 1) % envelopeInterval;
            shelf.advance();
            for (int ch = 0; ch < channels; ++ch)
                audio.setSample(ch, n, (float) shelf.processSample(ch, audio.getSample(ch, n)));
        }
    }

private:
    Control balance = apvts.getRawParameterValue("Balance"), punch = apvts.getRawParameterValue("Punch");
    Control sustain = apvts.getRawParameterValue("Sustain"), threshold = apvts.getRawParameterValue("PeakThreshold");
    Control character = apvts.getRawParameterValue("Character");
    juce::dsp::StateVariableTPTFilter<float> detector;
    Filter shelf;
    double rate = 48000;
    float attack = 0, rmsStep = 0, held = 0, power = 0, lastGain = 0;
    int tick = 0;
    bool running = false;
};

constexpr std::array<const char*, 4> impactIds { "LowAmount", "LowMidAmount", "HighMidAmount", "HighAmount" };

Layout impactLayout()
{
    Layout layout;
    constexpr std::array<const char*, 4> names { "Low Amount", "Low Mid Amount", "High Mid Amount", "High Amount" };
    for (size_t i = 0; i < names.size(); ++i)
        addFloat(layout, impactIds[i], names[i], -100, 100, 0, "%");
    addFloat(layout, "Envelope", "Envelope", 20, 250, 80, "ms");
    addFloat(layout, "LowCrossover", "Low Crossover", 40, 500, 180, "Hz", 0.5f);
    addFloat(layout, "MidCrossover", "Mid Crossover", 550, 3500, 1600, "Hz", 0.5f);
    addFloat(layout, "HighCrossover", "High Crossover", 3600, 16000, 6500, "Hz", 0.5f);
    return layout;
}

class ImpactModule final : public OptionalModule
{
public:
    using OptionalModule::processBlock;
    ImpactModule() : OptionalModule("Impact", impactLayout())
    {
        for (size_t i = 0; i < amount.size(); ++i) amount[i] = apvts.getRawParameterValue(impactIds[i]);
    }

    void prepareToPlay(double sampleRate, int maxBlockSize) override
    {
        rate = sampleRate;
        crossover.prepare({ rate, (juce::uint32) std::max(1, maxBlockSize), 2 });
        reset();
    }

    void reset() override
    {
        crossover.reset();
        for (auto& filter : shelves) { filter.reset(); filter.setCoefficients({}, 0); }
        peaks.fill(0);
        powers.fill(0);
        slowAmplitude.fill(0);
        historyWeight = mediumWeight = 0;
        mediumAmplitude.fill(0);
        lastShelf.fill(0);
        lastCross.fill(0);
        highGain.setCurrentAndTargetValue(1.0f);
        highGain.reset(envelopeInterval);
        tick = 0;
        running = false;
    }

    void processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&) override
    {
        if (isBypassed()) { if (running) reset(); return; }
        running = true;
        const int channels = audio.getNumChannels();
        if (channels == 0) return;
        std::array<float, 4> depth {};
        for (size_t i = 0; i < depth.size(); ++i) depth[i] = amount[i]->load() * 0.01f;
        const std::array<float, 3> cross { lowCross->load(), midCross->load(), highCross->load() };
        crossover.setCrossovers(cross[0], cross[1], cross[2]);
        const float ms = envelope->load();
        const float peakDecay = 1.0f - timeStep(rate, 0.45f * ms);
        const float rmsStep = timeStep(rate, ms);
        const float programStep = timeStep(rate, 60.0f * ms, envelopeInterval);
        const float mediumStep = timeStep(rate, 2.6f * ms, envelopeInterval);
        for (int n = 0; n < audio.getNumSamples(); ++n)
        {
            std::array<float, 4> left {}, right {};
            crossover.processSample(0, audio.getSample(0, n), left);
            if (channels > 1) crossover.processSample(1, audio.getSample(1, n), right);
            for (size_t i = 0; i < left.size(); ++i)
            {
                const float level = std::max(std::abs(left[i]), std::abs(right[i]));
                const float energy = (left[i]*left[i] + right[i]*right[i]) / (float) channels;
                peaks[i] = std::max(level, peakDecay * peaks[i]);
                powers[i] += rmsStep * (energy - powers[i]);
            }
            if (tick == 0)
            {
                std::array<float, 4> gainDb {};
                historyWeight += programStep * (1.0f - historyWeight);
                mediumWeight += mediumStep * (1.0f - mediumWeight);
                const float confidence = juce::jlimit(0.0f, 1.0f, (historyWeight - 0.28f) / 0.55f);
                for (size_t i = 0; i < gainDb.size(); ++i)
                {
                    const float level = std::sqrt(powers[i]);
                    slowAmplitude[i] += programStep * (level - slowAmplitude[i]);
                    mediumAmplitude[i] += mediumStep * (level - mediumAmplitude[i]);
                    const float body = powerDb(powers[i]);
                    const float crest = powerDb(peaks[i] * peaks[i]) - body;
                    const float program = slowAmplitude[i] / historyWeight;
                    // Expand around the recent band level while retaining a
                    // faster onset component. With a negative amount both terms compress.
                    const float recent = mediumAmplitude[i] / mediumWeight;
                    const float excursion = juce::jlimit(-12.0f, 12.0f, powerDb(recent * recent) - powerDb(program * program));
                    gainDb[i] = depth[i] * juce::jlimit(-7.0f - confidence * 5.0f, 12.0f + confidence * 6.0f,
                                                     1.81f * crest + confidence * 1.72f * excursion);
                }
                highGain.setTargetValue((float) gain(gainDb.back()));
                for (size_t i = 0; i < shelves.size(); ++i)
                {
                    const float diff = gainDb[i] - gainDb[i + 1];
                    if (std::abs(diff - lastShelf[i]) > 0.005f || (diff == 0 && lastShelf[i] != 0) || cross[i] != lastCross[i])
                    {
                        setShelf(shelves[i], rate, cross[i], diff);
                        lastShelf[i] = diff;
                        lastCross[i] = cross[i];
                    }
                }
            }
            tick = (tick + 1) % envelopeInterval;
            for (auto& shelf : shelves) shelf.advance();
            const float top = highGain.getNextValue();
            for (int ch = 0; ch < channels; ++ch)
            {
                double value = (double) audio.getSample(ch, n) * top;
                for (auto& shelf : shelves) value = shelf.processSample(ch, value);
                audio.setSample(ch, n, (float) value);
            }
        }
    }
private:
    double rate = 48000.0;
    dsp::FourBandCrossover<float> crossover;
    std::array<Filter, 3> shelves;
    std::array<float, 4> peaks {}, powers {}, slowAmplitude {}, mediumAmplitude {};
    float historyWeight = 0, mediumWeight = 0;
    std::array<float, 3> lastShelf {}, lastCross {};
    std::array<Control, 4> amount {};
    Control envelope = apvts.getRawParameterValue("Envelope");
    Control lowCross = apvts.getRawParameterValue("LowCrossover"), midCross = apvts.getRawParameterValue("MidCrossover");
    Control highCross = apvts.getRawParameterValue("HighCrossover");
    juce::LinearSmoothedValue<float> highGain;
    int tick = 0;
    bool running = false;
};

const char* spectralName(SpectralKind kind)
{
    switch (kind)
    {
        case SpectralKind::clarity: return "Clarity";
        case SpectralKind::lowEndFocus: return "Low End Focus";
        case SpectralKind::spectralShaper: return "Spectral Shaper";
        case SpectralKind::stabilizer: return "Stabilizer";
        default: jassertfalse; return "";
    }
}

Layout spectralLayout(SpectralKind kind)
{
    Layout layout;
    if (kind == SpectralKind::lowEndFocus)
    {
        addFloat(layout, "Contrast", "Contrast", -100, 100, 0, "%");
        addFloat(layout, "Gain", "Region Gain", -9, 9, 0, "dB");
        addChoice(layout, "Character", "Character", { "Punchy", "Smooth" }, 0);
    }
    else
    {
        addFloat(layout, "Amount", "Amount", 0, 100, 0, "%");
    }
    if (kind == SpectralKind::spectralShaper || kind == SpectralKind::clarity)
    {
        const bool shaper = kind == SpectralKind::spectralShaper;
        addFloat(layout, "Attack", "Attack", 1, 400, shaper ? 1.0f : 100.0f, "ms", 0.5f);
        addFloat(layout, "Release", "Release", 10, 1000, shaper ? 30.0f : 100.0f, "ms", 0.5f);
        addFloat(layout, "Tilt", "Spectral Tilt", -6, 6, 0, "dB/oct");
        if (shaper) addChoice(layout, "Mode", "Intensity", { "Light", "Medium", "Heavy" }, 1);
    }
    if (kind == SpectralKind::stabilizer)
    {
        addFloat(layout, "Speed", "Speed", 0, 100, 50, "%");
        addFloat(layout, "Smoothing", "Frequency Smoothing", 0, 100, 50, "%");
        addChoice(layout, "Mode", "Mode", { "Shape", "Cut" }, 0);
        addChoice(layout, "Target", "Tonal Target", { "Balanced", "Warm", "Bright" }, 0);
        addFloat(layout, "LowStrength", "Low Strength", 0, 100, 100, "%");
        addFloat(layout, "MidStrength", "Mid Strength", 0, 100, 100, "%");
        addFloat(layout, "HighStrength", "High Strength", 0, 100, 100, "%");
    }
    else
    {
        const bool lowEnd = kind == SpectralKind::lowEndFocus;
        const float lo = lowEnd ? 20.0f : (kind == SpectralKind::clarity ? 300.0f : 2000.0f);
        const float hi = lowEnd ? 240.0f : (kind == SpectralKind::clarity ? 20000.0f : 6500.0f);
        addFloat(layout, "LowHz", "Region Low", 20, lowEnd ? 250.0f : 16000.0f, lo, "Hz", 0.35f);
        addFloat(layout, "HighHz", "Region High", lowEnd ? 35.0f : 100.0f, lowEnd ? 500.0f : 20000.0f, hi, "Hz", 0.35f);
    }
    return layout;
}

// A causal analysis sidechain controls a series of minimum-phase bells. It can
// track the spectrum of a channel pair without delaying the dry audio. Packing
// the channels into a complex transform preserves energy in anti-phase signals.
class SpectralEqModule final : public OptionalModule
{
public:
    using OptionalModule::processBlock;
    explicit SpectralEqModule(SpectralKind moduleKind)
        : OptionalModule(spectralName(moduleKind), spectralLayout(moduleKind)), kind(moduleKind)
    {
        amount = control(kind == SpectralKind::lowEndFocus ? "Contrast" : "Amount");
        if (kind != SpectralKind::stabilizer)
        {
            lowHz = control("LowHz");
            highHz = control("HighHz");
        }
        switch (kind)
        {
            case SpectralKind::clarity:
            case SpectralKind::spectralShaper:
                attack = control("Attack"); release = control("Release"); tilt = control("Tilt");
                if (kind == SpectralKind::spectralShaper) mode = control("Mode");
                break;
            case SpectralKind::lowEndFocus:
                regionGain = control("Gain"); mode = control("Character");
                break;
            case SpectralKind::stabilizer:
                speed = control("Speed"); smoothing = control("Smoothing"); mode = control("Mode");
                target = control("Target"); lowStrength = control("LowStrength");
                midStrength = control("MidStrength"); highStrength = control("HighStrength");
                break;
            default: break;
        }
    }

    void prepareToPlay(double sampleRate, int) override
    {
        rate = sampleRate;
        const double analysisMs = kind == SpectralKind::spectralShaper ? 22.0 : 80.0;
        const int order = juce::jlimit(9, 13, juce::roundToInt(std::log2(rate * analysisMs * 0.001)));
        fft = std::make_unique<juce::dsp::FFT>(order);
        size = 1 << order;
        // Shaper follows fast resonances. The other spectral controls track
        // longer envelopes and use a quarter-frame stride to lower callback cost.
        hop = size / (kind == SpectralKind::spectralShaper ? 8 : 4);
        ring.resize((size_t) size);
        window.resize((size_t) size);
        transformIn.resize((size_t) size);
        transformOut.resize((size_t) size);
        for (int n = 0; n < size; ++n)
            window[(size_t) n] = (float) (0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * n / size));

        bandCount = 0;
        for (size_t i = 0; i < bands.size(); ++i)
        {
            auto& band = bands[i];
            band.hz = 32.0f * std::exp2(0.4f * (float) i);
            band.octave = std::log2(band.hz / 1000.0f);
            if (band.hz > rate * 0.44) break;
            band.coeffs = dsp::makeBandPassCoefficients(rate, (double) band.hz, 3.5);
            ++bandCount;
        }
        binMap.resize((size_t) size / 2);
        for (size_t bin = 1; bin < binMap.size(); ++bin)
        {
            const float hz = (float) (rate * (double) bin / size);
            const float centreIndex = juce::jlimit(0.0f, (float) (bandCount - 1), std::log2(hz / 32.0f) / 0.4f);
            const int lower = (int) centreIndex;
            binMap[bin] = { lower, std::min(bandCount - 1, lower + 1), centreIndex - (float) lower };
        }
        reset();
    }

    void reset() override
    {
        position = filled = sinceFrame = 0;
        programWeight = 0;
        balanceFeedback = 0;
        frameInput = frameOutput = 0;
        running = false;
        for (auto& band : bands)
        {
            band.z1 = {};
            band.z2 = {};
            band.mix.setCurrentAndTargetValue(0);
            band.mix.reset(std::max(1, hop));
            band.gainDb = band.appliedDb = band.programAmplitude = 0;
            band.active = false;
        }
        // A new frame requires size fresh input samples. Old ring contents
        // cannot reach a transform after a bypass, seek or sample-rate change.
    }

    void processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&) override
    {
        if (isBypassed()) { if (running) reset(); return; }
        running = true;
        const int channels = audio.getNumChannels();
        if (channels == 0 || size == 0) return;
        auto* left = audio.getWritePointer(0);
        auto* right = channels > 1 ? audio.getWritePointer(1) : nullptr;
        for (int offset = 0; offset < audio.getNumSamples();)
        {
            // Capture the dry spectrum before processing any audible band.
            const int count = std::min({ hop - sinceFrame, size - position, audio.getNumSamples() - offset });
            for (int n = 0; n < count; ++n)
                ring[(size_t) (position + n)] = { left[offset+n], right == nullptr ? 0.0f : right[offset+n] };
            for (int i = 0; i < bandCount; ++i)
            {
                auto& band = bands[(size_t) i];
                if (!band.active) continue;
                for (int n = offset; n < offset + count; ++n)
                {
                    const double mix = band.mix.getNextValue();
                    left[n] = band.process(0, left[n], mix);
                    if (right != nullptr) right[n] = band.process(1, right[n], mix);
                }
            }
            if (kind == SpectralKind::stabilizer)
            {
                for (int n = 0; n < count; ++n)
                {
                    frameInput += std::norm(ring[(size_t) (position + n)]);
                    const float r = right == nullptr ? 0.0f : right[offset+n];
                    frameOutput += (double) left[offset+n] * left[offset+n] + (double) r*r;
                }
            }
            offset += count;
            position = (position + count) & (size - 1);
            filled = std::min(size, filled + count);
            sinceFrame += count;
            if (sinceFrame == hop)
            {
                sinceFrame = 0;
                if (kind == SpectralKind::stabilizer)
                {
                    if (mode->load() >= 0.5f || amount->load() <= 0.0f)
                        balanceFeedback = 0;
                    else if (frameInput > 1.0e-8 && frameOutput > 1.0e-8)
                    {
                        const float difference = powerDb((float) (frameOutput / frameInput));
                        balanceFeedback = juce::jlimit(-2.0f, 2.0f, balanceFeedback
                            + timeStep(rate, 370.0f, hop) * juce::jlimit(-3.0f, 3.0f, difference));
                    }
                    frameInput = frameOutput = 0;
                }
                if (filled == size) analyse(channels);
            }
        }
    }
private:
    static constexpr size_t maxBands = 24;
    using Profile = std::array<float, maxBands>;
    struct Band
    {
        dsp::BiquadCoefficients<double> coeffs;
        std::array<double, 2> z1 {}, z2 {};
        juce::LinearSmoothedValue<double> mix;
        // A unity-centre bandpass in parallel with the dry signal gives a
        // bell. Modulating its level leaves its poles fixed throughout a ramp.
        float process(size_t ch, float x, double amount)
        {
            const double feed = x * coeffs.b0;
            const double filtered = feed + z1[ch];
            z1[ch] = z2[ch] - coeffs.a1 * filtered;
            z2[ch] = -feed - coeffs.a2 * filtered;
            return (float) (x + filtered * amount);
        }

        float hz = 0, octave = 0, gainDb = 0, appliedDb = 0, programAmplitude = 0;
        bool active = false;
    };
    struct Bin { int lower, upper; float fraction; };

    Control control(const char* id) { return apvts.getRawParameterValue(id); }
    void analyse(int channels)
    {
        for (int i = 0; i < size; ++i)
            transformIn[(size_t) i] = ring[(size_t) ((position + i) & (size - 1))] * window[(size_t) i];
        fft->perform(transformIn.data(), transformOut.data(), false);
        Profile powers {}, levels {}, peaks {};
        for (size_t k = 1; k < binMap.size(); ++k)
        {
            const float power = std::norm(transformOut[k]) + std::norm(transformOut[(size_t) size - k]);
            const auto& bin = binMap[k];
            powers[(size_t) bin.lower] += power * (1.0f - bin.fraction);
            powers[(size_t) bin.upper] += power * bin.fraction;
            if (kind == SpectralKind::clarity)
            {
                peaks[(size_t) bin.lower] = std::max(peaks[(size_t) bin.lower], power * (1.0f - bin.fraction));
                peaks[(size_t) bin.upper] = std::max(peaks[(size_t) bin.upper], power * bin.fraction);
            }
        }
        const double normalise = 1.0 / ((double) channels * size * size * 0.375);
        float strongest = -120.0f;
        for (int i = 0; i < bandCount; ++i)
        {
            levels[(size_t) i] = powerDb((float) (powers[(size_t) i] * normalise));
            strongest = std::max(strongest, levels[(size_t) i]);
        }
        // Restrict confidence to populated bands. A spectral gap should never
        // request an extreme boost or become the reference for neighbouring bins.
        const float floor = std::max(-85.0f, strongest - 36.0f);
        Profile local {}, presence {}, concentration {}, historyDelta {};
        const float programStep = timeStep(rate, 3500.0f, hop);
        programWeight += programStep * (1.0f - programWeight);
        double broadPower = 0.0;
        const int smoothRadius = kind == SpectralKind::stabilizer ? 1 + juce::roundToInt(smoothing->load() * 0.03f) : 2;
        for (int i = 0; i < bandCount; ++i)
        {
            const auto b = (size_t) i;
            const float bandPower = (float) (powers[b] * normalise);
            broadPower += bandPower;
            if (kind == SpectralKind::stabilizer || kind == SpectralKind::clarity)
            {
                auto& average = bands[b].programAmplitude;
                average += programStep * (std::sqrt(bandPower) - average);
                const float amplitude = average / programWeight;
                historyDelta[b] = juce::jlimit(-12.0f, 12.0f, powerDb(amplitude * amplitude) - levels[b]);
            }
            presence[b] = juce::jlimit(0.0f, 1.0f, (levels[b] - floor) / 12.0f);
            // Strong narrow tones occupy few FFT bins inside a wide auditory band.
            // A pink-noise target distributes energy throughout that band.
            if (kind == SpectralKind::clarity)
            {
                const float bandwidthBins = std::max(1.0f, 0.28f * bands[b].hz * (float) (size / rate));
                concentration[b] = std::max(0.0f, powerDb(peaks[b] * bandwidthBins / std::max(powers[b], 1.0e-12f)) - 6.0f);
            }
            float sum = 0, weight = 0;
            for (int j = std::max(0, i - smoothRadius); j <= std::min(bandCount - 1, i + smoothRadius); ++j)
            {
                const float w = (float) (smoothRadius + 1 - std::abs(j-i));
                if (kind == SpectralKind::stabilizer)
                    sum += w * (float) (powers[(size_t) j] * normalise);
                else
                    sum += w * std::max(floor, levels[(size_t) j]);
                weight += w;
            }
            local[b] = kind == SpectralKind::stabilizer ? powerDb(sum / weight) : sum / weight;
        }
        updateGains(levels, local, presence, concentration, historyDelta, powerDb((float) broadPower));
    }

    void updateGains(const Profile& levels, const Profile& local, const Profile& presence, const Profile& concentration,
                     const Profile& historyDelta, float programDb)
    {
        const bool stabilize = kind == SpectralKind::stabilizer;
        const bool focus = kind == SpectralKind::lowEndFocus;
        const bool shaper = kind == SpectralKind::spectralShaper;
        const float strength = amount->load() * 0.01f;
        const float lo = stabilize ? 20.0f : lowHz->load();
        const float hi = stabilize ? (float) (rate * 0.5) : std::max(lo * 1.04f, highHz->load());
        const float speedMs = stabilize ? 55.0f + 1100.0f * std::pow(1.0f - speed->load() * 0.01f, 2.0f) : 0.0f;
        const float attackMs = stabilize ? speedMs : (focus ? (mode->load() < 0.5f ? 18.0f : 85.0f) : attack->load());
        const float releaseMs = stabilize ? speedMs * 1.7f : (focus ? 2.5f * attackMs : release->load());
        const float attackStep = timeStep(rate, attackMs, hop), releaseStep = timeStep(rate, releaseMs, hop);
        const float tiltDbOct = tilt == nullptr ? 0.0f : tilt->load();
        const int targetIndex = target == nullptr ? 0 : juce::roundToInt(target->load());
        const float targetSlope = targetIndex == 1 ? -3.8f : (targetIndex == 2 ? -1.8f : -3.0f);
        const float lowMultiplier = stabilize ? lowStrength->load() * 0.01f : 1.0f;
        const float midMultiplier = stabilize ? midStrength->load() * 0.01f : 1.0f;
        const float highMultiplier = stabilize ? highStrength->load() * 0.01f : 1.0f;
        const float focusGain = focus ? regionGain->load() : 0.0f;
        const float shaperDepth = shaper ? 0.7f + 0.3f * mode->load() : 1.0f;
        const float maskingLevel = 1.55f * std::max(0.0f, programDb + 18.0f)
                                 + 1.4f * std::max(0.0f, programDb + 15.0f);
        float reference = 0.0f, referenceWeight = 0.0f;
        for (int i = 0; i < bandCount; ++i)
        {
            const auto b = (size_t) i;
            if (bands[b].hz < lo || bands[b].hz > hi) continue;
            const float base = stabilize ? local[b] - targetSlope * bands[b].octave : local[b];
            reference += base * presence[b];
            referenceWeight += presence[b];
        }
        reference /= std::max(referenceWeight, 0.001f);
        Profile requests {};
        double inputEnergy = 0.0, predictedEnergy = 0.0;
        for (int i = 0; i < bandCount; ++i)
        {
            const auto b = (size_t) i;
            auto& band = bands[b];
            float wanted = 0.0f;
            // A partial overlap with the selected region fades the edge.
            const float edge = stabilize ? 1.0f : juce::jlimit(0.0f, 1.0f, 1.0f + std::min(
                                   std::log2(band.hz / lo), std::log2(hi / band.hz)) / 0.4f);
            if (edge > 0.0f)
            {
                if (shaper)
                {
                    const float excess = std::max(0.0f, levels[b] + 42.0f + maskingLevel);
                    const float prominence = std::max(0.0f, levels[b] - local[b]);
                    const float tiltBias = tiltDbOct * std::log2(band.hz / std::sqrt(lo * hi));
                    wanted = -strength * shaperDepth * juce::jlimit(0.0f, 18.0f, excess * 0.255f + prominence * 0.25f + tiltBias);
                }
                else if (focus)
                {
                    wanted = focusGain * 0.58f + strength * juce::jlimit(-5.0f, 5.0f,
                              (levels[b] - reference) * 0.078f + (levels[b] - local[b]) * 0.036f);
                }
                else if (stabilize)
                {
                    const float section = band.hz < 180.0f ? lowMultiplier : (band.hz < 4000.0f ? midMultiplier : highMultiplier);
                    const float error = reference + targetSlope * band.octave - local[b];
                    const float upLimit = mode->load() < 0.5f ? 4.0f : 0.0f;
                    const float move = juce::jlimit(-6.0f, upLimit, error * 0.38f + historyDelta[b] * 0.33f);
                    wanted = strength * section * (move > 0.0f ? 0.72f * move : move);
                }
                else
                {
                    const float pinkTarget = reference + tiltDbOct * std::log2(band.hz / std::sqrt(lo * hi));
                    wanted = strength * juce::jlimit(-6.0f, 5.0f, 0.21f * (pinkTarget - levels[b]) - 0.09f * concentration[b] + 0.33f * historyDelta[b]);
                }
                wanted *= presence[b] * edge;
            }
            requests[b] = wanted;
            if (stabilize)
            {
                const double energy = std::pow(10.0, (double) levels[b] * 0.1);
                inputEnergy += energy;
                predictedEnergy += energy * std::pow(10.0, (double) wanted * 0.1);
            }
        }
        // Shape mode balances the energy-weighted requests around unity to
        // avoid turning a change in spectral tilt into a broadband level shift.
        const float meanTrim = stabilize && mode->load() < 0.5f && inputEnergy > 1.0e-9
                             ? 0.90f * powerDb((float) (predictedEnergy / inputEnergy)) : 0.0f;
        for (int i = 0; i < bandCount; ++i)
        {
            const auto b = (size_t) i;
            auto& band = bands[b];
            const float section = band.hz < 180.0f ? lowMultiplier : (band.hz < 4000.0f ? midMultiplier : highMultiplier);
            const float wanted = requests[b] - (meanTrim + balanceFeedback) * presence[b] * section;
            const float step = std::abs(wanted) > std::abs(band.gainDb) ? attackStep : releaseStep;
            band.gainDb += step * (wanted - band.gainDb);
            if (std::abs(band.gainDb) < 0.002f) band.gainDb = 0;
            if (std::abs(band.gainDb - band.appliedDb) > 0.005f || (band.gainDb == 0 && band.appliedDb != 0))
            {
                band.mix.setTargetValue(gain(band.gainDb) - 1.0);
                band.appliedDb = band.gainDb;
                band.active = true;
            }
        }
    }

    SpectralKind kind;
    Control amount = nullptr, lowHz = nullptr, highHz = nullptr, regionGain = nullptr;
    Control attack = nullptr, release = nullptr, tilt = nullptr, mode = nullptr;
    Control speed = nullptr, smoothing = nullptr, target = nullptr;
    Control lowStrength = nullptr, midStrength = nullptr, highStrength = nullptr;
    double rate = 48000;
    float programWeight = 0, balanceFeedback = 0;
    double frameInput = 0, frameOutput = 0;
    int size = 0, hop = 0, position = 0, sinceFrame = 0, filled = 0, bandCount = 0;
    bool running = false;
    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<std::complex<float>> ring, transformIn, transformOut;
    std::vector<float> window;
    std::vector<Bin> binMap;
    std::array<Band, maxBands> bands;
};
}

std::unique_ptr<MasteringModule> makeSpectralModule(SpectralKind kind)
{
    if (kind == SpectralKind::bassControl) return std::make_unique<BassControlModule>();
    if (kind == SpectralKind::impact) return std::make_unique<ImpactModule>();
    return std::make_unique<SpectralEqModule>(kind);
}
}
