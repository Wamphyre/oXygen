#include "VintageModules.h"
#include "OptionalModule.h"
#include "../DSP/SmoothedBiquad.h"
#include "../DSP/VintageEqCurves.h"
#include <array>
#include <cmath>

namespace oxygen
{
namespace
{
using Layout = juce::AudioProcessorValueTreeState::ParameterLayout;
using Smooth = juce::LinearSmoothedValue<float>;
using Coefficients = juce::dsp::IIR::ArrayCoefficients<double>;

void addFloat(Layout& layout, const char* id, const char* name, float low, float high, float initial,
              const char* units = "", float interval = 0.01f, float skew = 1.0f)
{
    layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name,
        juce::NormalisableRange<float>(low, high, interval, skew), initial,
        juce::AudioParameterFloatAttributes().withLabel(units)));
}

void addChoice(Layout& layout, const char* id, const char* name, juce::StringArray options, int initial)
{
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID(id, 1), name, options, initial));
}

void setSmooth(Smooth& value, float target, double sampleRate, bool immediate)
{
    if (immediate)
    {
        value.reset(sampleRate, 0.012);
        value.setCurrentAndTargetValue(target);
    }
    else
        value.setTargetValue(target);
}

float timeStep(double sampleRate, float ms)
{
    return (float) -std::expm1(-1000.0 / (sampleRate * ms));
}

enum class Shape { lowShelf, highShelf, peak, highPass, firstOrderHighPass };

class VintageFilter
{
public:
    void configure(Shape type, double rate, double frequency, double q, double gainDb, bool immediate)
    {
        frequency = juce::jlimit(5.0, rate * 0.45, frequency);
        if (!immediate && juce::exactlyEqual(lastFrequency, frequency) && juce::exactlyEqual(lastQ, q)
            && juce::exactlyEqual(lastGain, gainDb))
            return;
        lastFrequency = frequency;
        lastQ = q;
        lastGain = gainDb;
        if (immediate)
            active = false;
        active |= !juce::exactlyEqual(gainDb, 0.0) || type == Shape::highPass || type == Shape::firstOrderHighPass;
        const double gain = juce::Decibels::decibelsToGain(gainDb);
        std::array<double, 6> coefficients;
        switch (type)
        {
            case Shape::lowShelf:  coefficients = Coefficients::makeLowShelf(rate, frequency, q, gain); break;
            case Shape::highShelf: coefficients = Coefficients::makeHighShelf(rate, frequency, q, gain); break;
            case Shape::peak:      coefficients = Coefficients::makePeakFilter(rate, frequency, q, gain); break;
            case Shape::firstOrderHighPass:
            {
                const double k = std::tan(juce::MathConstants<double>::pi * frequency / rate);
                coefficients = { 1.0, -1.0, 0.0, 1.0 + k, k - 1.0, 0.0 };
                break;
            }
            case Shape::highPass:  coefficients = Coefficients::makeHighPass(rate, frequency, q); break;
        }
        const double a0 = coefficients[3];
        filter.setCoefficients({ coefficients[0] / a0, coefficients[1] / a0, coefficients[2] / a0,
                                 coefficients[4] / a0, coefficients[5] / a0 },
                               immediate ? 0 : juce::roundToInt(rate * 0.012));
    }

    void reset() { filter.reset(); }

    void frame(float& left, float& right, bool stereo)
    {
        if (!active)
            return;
        filter.advance();
        left = (float) filter.processSample(0, left);
        if (stereo)
            right = (float) filter.processSample(1, right);
    }

private:
    dsp::SmoothedBiquad<double> filter;
    double lastFrequency = 0.0, lastQ = 0.0, lastGain = 0.0;
    bool active = false;
};

// The four zero-latency processors share stereo linking and a click-free bypass.
// Steady bypass exits before loading controls or evaluating filter coefficients.
template <typename Module>
class VintageProcessor : public OptionalModule
{
public:
    VintageProcessor(const juce::String& name, Layout layout) : OptionalModule(name, std::move(layout)) {}

    using OptionalModule::processBlock;

    void prepareToPlay(double sampleRate, int) override
    {
        rate = sampleRate;
        reset();
    }

    void reset() override
    {
        auto& module = static_cast<Module&>(*this);
        module.clearHistory();
        module.update(true);
        wet.reset(rate, 0.006);
        wet.setCurrentAndTargetValue(isBypassed() ? 0.0f : 1.0f);
        dormant = isBypassed();
    }

    void processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&) override
    {
        if (audio.getNumSamples() == 0 || audio.getNumChannels() == 0)
            return;
        const bool bypassed = isBypassed();
        auto& module = static_cast<Module&>(*this);
        wet.setTargetValue(bypassed ? 0.0f : 1.0f);
        if (bypassed && !wet.isSmoothing())
        {
            dormant = true;
            return;
        }
        if (dormant)
            module.clearHistory();
        module.update(dormant);
        dormant = false;

        auto* left = audio.getWritePointer(0);
        auto* right = audio.getNumChannels() > 1 ? audio.getWritePointer(1) : nullptr;
        for (int n = 0; n < audio.getNumSamples(); ++n)
        {
            const float dryL = left[n], dryR = right ? right[n] : 0.0f;
            float outL = dryL, outR = dryR;
            module.frame(outL, outR, right != nullptr);
            const float mix = wet.getNextValue();
            left[n] = dryL + mix * (outL - dryL);
            if (right)
                right[n] = dryR + mix * (outR - dryR);
        }
    }

protected:
    double rate = 44100.0;
    using Control = std::atomic<float>*;
    Control control(const char* id) { return apvts.getRawParameterValue(id); }

private:
    Smooth wet;
    bool dormant = true;
};

class VintageCompressor final : public VintageProcessor<VintageCompressor>
{
public:
    VintageCompressor() : VintageProcessor("Vintage Compressor", layout()) {}

    void clearHistory()
    {
        envelope = reduction = 0.0f;
        for (auto& filter : sidechain)
            filter.reset();
    }

    void update(bool immediate)
    {
        thresholdDb = threshold->load();
        slope = 1.0f - 1.0f / ratio->load();
        const int character = (int) mode->load();
        const float attackScale[] { 1.5f, 1.0f, 0.65f };
        const float releaseScale[] { 0.7f, 1.0f, 1.4f };
        const float kneeDb[] { 0.8f, 1.2f, 6.0f };
        knee = kneeDb[character];
        powerStep = timeStep(rate, std::max(0.1f, attack->load() * 0.125f));
        attackStep = timeStep(rate, attack->load() * attackScale[character] * 0.37f);
        releaseStep = timeStep(rate, release->load() * releaseScale[character] * 0.09f);
        const float kneeStart = juce::Decibels::decibelsToGain(thresholdDb - knee * 0.5f);
        kneeStartPower = kneeStart * kneeStart;
        const float makeupDb = autoGain->load() > 0.5f ? juce::jmin(18.0f, -thresholdDb * slope * 0.55f) : 0.0f;
        setSmooth(makeup, juce::Decibels::decibelsToGain(makeupDb + outputGain->load()), rate, immediate);
        sidechain[0].configure(Shape::highPass, rate, hp->load(), 0.7071, 0.0, immediate);
        sidechain[1].configure(Shape::peak, rate, bellHz->load(), 0.85, bellGain->load(), immediate);
        sidechain[2].configure(Shape::highShelf, rate, shelfHz->load(), 0.7071, shelfGain->load(), immediate);
    }

    void frame(float& left, float& right, bool stereo)
    {
        float scL = left, scR = right;
        for (auto& filter : sidechain)
            filter.frame(scL, scR, stereo);
        const float power = juce::jmax(scL * scL, scR * scR);
        envelope += powerStep * (power - envelope);
        float target = 0.0f;
        if (envelope > kneeStartPower)
        {
            const float over = 10.0f * std::log10(envelope) - thresholdDb;
            const float amount = over >= 0.5f * knee ? over : juce::square(over + 0.5f * knee) / (2.0f * knee);
            target = slope * amount;
        }
        const float step = target > reduction ? attackStep : releaseStep;
        reduction += step * (target - reduction);
        const float gain = makeup.getNextValue() * juce::Decibels::decibelsToGain(-reduction);
        left *= gain;
        right *= gain;
    }

private:
    static Layout layout()
    {
        Layout l;
        addFloat(l, "Threshold", "Threshold", -60.0f, 0.0f, -12.0f, "dB");
        addFloat(l, "Ratio", "Ratio", 1.0f, 20.0f, 1.5f);
        addFloat(l, "Attack", "Attack", 0.1f, 100.0f, 20.0f, "ms", 0.1f, 0.5f);
        addFloat(l, "Release", "Release", 5.0f, 300.0f, 50.0f, "ms");
        addChoice(l, "Mode", "Mode", { "Sharp", "Balanced", "Smooth" }, 1);
        l.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID("AutoGain", 1), "Auto Gain", true));
        addFloat(l, "OutputGain", "Output Gain", -24.0f, 24.0f, 0.0f, "dB");
        addFloat(l, "SidechainHP", "Detector High Pass", 20, 400, 40, "Hz", 1, 0.5f);
        addFloat(l, "SidechainBell", "Detector Bell Frequency", 200, 12500, 2000, "Hz", 1, 0.4f);
        addFloat(l, "SidechainBellGain", "Detector Bell Gain", -12, 12, 0, "dB");
        addFloat(l, "SidechainShelf", "Detector Shelf Frequency", 2000, 18000, 6000, "Hz", 1);
        addFloat(l, "SidechainShelfGain", "Detector Shelf Gain", -12, 12, 0, "dB");
        return l;
    }
    Control threshold = control("Threshold"), ratio = control("Ratio"), attack = control("Attack"),
            release = control("Release"), mode = control("Mode"), autoGain = control("AutoGain"),
            outputGain = control("OutputGain"), hp = control("SidechainHP"),
            bellHz = control("SidechainBell"), bellGain = control("SidechainBellGain"),
            shelfHz = control("SidechainShelf"), shelfGain = control("SidechainShelfGain");
    std::array<VintageFilter, 3> sidechain;
    Smooth makeup;
    float thresholdDb = 0, slope = 0, knee = 0, kneeStartPower = 0, envelope = 0, reduction = 0;
    float attackStep = 0, releaseStep = 0, powerStep = 0;
};

class VintageEQ final : public VintageProcessor<VintageEQ>
{
public:
    VintageEQ() : VintageProcessor("Vintage EQ", layout()) {}
    void clearHistory() { for (auto& filter : filters) filter.reset(); }

    void update(bool immediate)
    {
        const auto band = [&](size_t index, Shape shape, const dsp::VintageEqCurve& curve,
                              Control frequency, Control amount, double qScale = 1.0)
        {
            const auto p = dsp::vintageEqResponse(curve, amount->load());
            filters[index].configure(shape, rate, p.frequencyRatio * frequency->load(),
                                     p.q * qScale, p.gainDb, immediate);
        };
        band(0, Shape::lowShelf,  dsp::vintageLowBoost,     lowHz,     lowBoost);
        band(1, Shape::lowShelf,  dsp::vintageLowCut,       lowHz,     lowCut);
        band(2, Shape::peak,      dsp::vintageLowMidBoost,  lowMidHz,  lowMid);
        band(3, Shape::peak,      dsp::vintageMidCut,       midHz,     mid);
        band(4, Shape::peak,      dsp::vintageHighMidBoost, upperHz,   upper);
        band(5, Shape::peak,      dsp::vintageHighBoost,    highHz,    high, 1.0 + 0.5 * highQ->load());
        band(6, Shape::highShelf, dsp::vintageHighCut,      highCutHz, highCut);
    }

    void frame(float& left, float& right, bool stereo)
    {
        for (auto& filter : filters)
            filter.frame(left, right, stereo);
    }

private:
    static Layout layout()
    {
        Layout l;
        addFloat(l, "LowFrequency", "Low Frequency", 20, 100, 45, "Hz", 1);
        addFloat(l, "LowBoost", "Low Boost", 0, 10, 0);
        addFloat(l, "LowCut", "Low Cut", 0, 10, 0);
        addFloat(l, "LowMidFrequency", "Low Mid Frequency", 200, 1000, 500, "Hz", 1);
        addFloat(l, "LowMidBoost", "Low Mid Boost", 0, 10, 0);
        addFloat(l, "MidFrequency", "Mid Frequency", 200, 7000, 1500, "Hz", 1, 0.5f);
        addFloat(l, "MidCut", "Mid Cut", 0, 10, 0);
        addFloat(l, "HighMidFrequency", "High Mid Frequency", 1500, 5000, 3000, "Hz", 1);
        addFloat(l, "HighMidBoost", "High Mid Boost", 0, 10, 0);
        addFloat(l, "HighFrequency", "High Boost Frequency", 3000, 16000, 8000, "Hz", 1);
        addFloat(l, "HighBoost", "High Boost", 0, 10, 0);
        addFloat(l, "HighQ", "High Boost Q", 0, 10, 0);
        addFloat(l, "HighCutFrequency", "High Cut Frequency", 5000, 20000, 10000, "Hz", 1);
        addFloat(l, "HighCut", "High Cut", 0, 10, 0);
        return l;
    }
    Control lowHz = control("LowFrequency"), lowBoost = control("LowBoost"), lowCut = control("LowCut"),
            lowMidHz = control("LowMidFrequency"), lowMid = control("LowMidBoost"),
            midHz = control("MidFrequency"), mid = control("MidCut"),
            upperHz = control("HighMidFrequency"), upper = control("HighMidBoost"),
            highHz = control("HighFrequency"), high = control("HighBoost"),
            highQ = control("HighQ"), highCutHz = control("HighCutFrequency"), highCut = control("HighCut");
    std::array<VintageFilter, 7> filters;
};

class VintageLimiter final : public VintageProcessor<VintageLimiter>
{
public:
    VintageLimiter() : VintageProcessor("Vintage Limiter", layout()) {}
    void clearHistory()
    {
        appliedGain = 1.0f;
        heldPeak = runningPower = 0.0f;
    }

    void update(bool immediate)
    {
        const int characterMode = (int) mode->load();
        const float referenceTrimDb[] { 0.15f, 0.35f, 0.0f };
        const float kneeDb[] { 3.0f, 5.2f, 1.0f };
        const float baseTimeMs[] { 12.0f, 5.0f, 22.0f };
        const float characterTimeMs[] { 7.0f, 4.0f, 13.0f };
        const float ceilDb = ceiling->load();
        const float releaseMs = baseTimeMs[characterMode] + characterTimeMs[characterMode] * character->load();
        releaseStep = timeStep(rate, releaseMs);
        slowStep = timeStep(rate, 310.0f + 135.0f * character->load());
        holdDecay = 1.0f - timeStep(rate, 400.0f);
        rmsStep = timeStep(rate, 12.0f);
        knee = kneeDb[characterMode];
        kneeStartRatio = juce::Decibels::decibelsToGain(-0.5f * knee);
        setSmooth(drive, juce::Decibels::decibelsToGain(ceilDb - threshold->load() + referenceTrimDb[characterMode]),
                  rate, immediate);
        setSmooth(ceilingGain, juce::Decibels::decibelsToGain(ceilDb), rate, immediate);
    }

    void frame(float& left, float& right, bool)
    {
        const float inputGain = drive.getNextValue(), limit = ceilingGain.getNextValue();
        const float inputPeak = juce::jmax(std::abs(left), std::abs(right));
        const float peak = inputPeak * inputGain;
        runningPower += rmsStep * (inputPeak * inputPeak - runningPower);
        heldPeak = juce::jmax(inputPeak, heldPeak * holdDecay);
        float targetGain = 1.0f;
        if (peak > limit * kneeStartRatio)
        {
            const float over = juce::Decibels::gainToDecibels(peak / limit);
            targetGain = over >= 0.5f * knee ? limit / peak
                : juce::Decibels::decibelsToGain(-juce::square(over + 0.5f * knee) / (2.0f * knee));
        }
        if (targetGain < appliedGain)
            appliedGain = targetGain;
        else
        {
            // Let a sustained low tone recover within its cycle. A recent peak
            // above the programme RMS needs a longer recovery to avoid pumping.
            const float crestSquared = heldPeak * heldPeak / juce::jmax(runningPower, 1.0e-12f);
            const float transient = juce::jlimit(0.0f, 1.0f, (crestSquared - 3.7f) / 1.2f);
            const float step = releaseStep + transient * (slowStep - releaseStep);
            appliedGain += step * (targetGain - appliedGain);
        }
        const float gain = inputGain * appliedGain;
        left *= gain;
        right *= gain;
    }

private:
    static Layout layout()
    {
        Layout l;
        addFloat(l, "Threshold", "Threshold", -20, 0, -2, "dB");
        addFloat(l, "Ceiling", "Ceiling", -20, 0, 0, "dB");
        addChoice(l, "Mode", "Mode", { "Analog", "Tube", "Modern" }, 1);
        addFloat(l, "Character", "Character", 0, 10, 2);
        return l;
    }
    Control threshold = control("Threshold"), ceiling = control("Ceiling"), mode = control("Mode"),
            character = control("Character");
    Smooth drive, ceilingGain;
    float appliedGain = 1, releaseStep = 0, slowStep = 0, knee = 1, kneeStartRatio = 1;
    float heldPeak = 0, runningPower = 0, holdDecay = 0, rmsStep = 0;
};

class VintageTape final : public VintageProcessor<VintageTape>
{
public:
    VintageTape() : VintageProcessor("Vintage Tape", layout()) {}

    void clearHistory()
    {
        for (auto& filter : head)
            filter.reset();
        states = {};
    }

    void update(bool immediate)
    {
        const int setting = (int) speed->load();
        // Tape speed moves the head resonance and changes the loss across the
        // upper octaves. The independent high-emphasis control follows it.
        const float firstPoleHz[] { 14.9f, 17.4f, 24.0f };
        const float headHz[] { 44.3f, 25.4f, 14.2f };
        const float headQ[] { 1.26f, 1.38f, 1.37f };
        const float dipHz[] { 84.6f, 35.6f, 140.3f };
        const float dipQ[] { 0.87f, 0.69f, 0.41f };
        const float dipDb[] { -1.95f, -2.0f, -1.06f };
        const float tiltHz[] { 3433.0f, 416.0f, 1012.0f };
        const float tiltQ[] { 1.68f, 0.24f, 0.44f };
        const float tiltDb[] { -0.08f, -2.45f, -2.52f };
        const float levelDb[] { 0.81f, 2.37f, 1.95f };
        const float gainDb = input->load(), biasAmount = bias->load();
        head[0].configure(Shape::firstOrderHighPass, rate, firstPoleHz[setting], 1.0, 0.0, immediate);
        head[1].configure(Shape::highPass, rate, headHz[setting], headQ[setting] + 0.22 * (low->load() - 2.0), 0.0, immediate);
        head[2].configure(Shape::peak, rate, dipHz[setting], dipQ[setting], dipDb[setting], immediate);
        head[3].configure(Shape::highShelf, rate, tiltHz[setting], tiltQ[setting], tiltDb[setting], immediate);
        head[4].configure(Shape::highShelf, rate, 13000, 0.47, (high->load() - 4.0) * 0.53 - 0.25 * biasAmount, immediate);
        setSmooth(recordDrive, 0.27f * juce::Decibels::decibelsToGain(gainDb) * (1.0f + 0.25f * biasAmount),
                  rate, immediate);
        setSmooth(trim, juce::Decibels::decibelsToGain(levelDb[setting] + 0.0368f * gainDb), rate, immediate);
        setSmooth(asymmetry, harmonics->load() * 0.047f, rate, immediate);
        setSmooth(preEmphasis, 0.42f - 0.32f * biasAmount, rate, immediate);
        fluxStep = timeStep(rate, 0.085f * (1.0f + 0.45f * (float) setting));
        powerStep = timeStep(rate, 8.0f);
    }

    void frame(float& left, float& right, bool stereo)
    {
        const float gain = recordDrive.getNextValue(), offset = asymmetry.getNextValue();
        const float emphasis = preEmphasis.getNextValue(), makeup = trim.getNextValue();
        const float offsetRoot = std::sqrt(1.0f + offset * offset);
        const float derivativeCorrection = offsetRoot * offsetRoot * offsetRoot;
        const float zero = offset / offsetRoot;
        const auto record = [&](float inputSample, Channel& ch)
        {
            ch.flux += fluxStep * (inputSample - ch.flux);
            const float u = gain * (inputSample + emphasis * (inputSample - ch.flux));
            const float z = u + offset;
            const float root = std::sqrt(1.0f + z * z);
            const float previousZ = ch.previousU + offset;
            if (!juce::approximatelyEqual(offset, ch.previousOffset))
                ch.previousRoot = std::sqrt(1.0f + previousZ * previousZ);
            // First-order antiderivative anti-aliasing for z/sqrt(1+z²).
            // Integrate the nonlinear residual; the linear path retains its phase.
            const float average = (z + previousZ) / (root + ch.previousRoot);
            const float residual = (average - zero) * derivativeCorrection - 0.5f * (u + ch.previousU);
            ch.previousOffset = offset;
            ch.previousRoot = root;
            ch.previousU = u;
            ch.power += powerStep * (inputSample * inputSample - ch.power);
            const float compression = 1.0f / std::sqrt(1.0f + 1.8f * gain * gain * ch.power);
            return makeup * compression * (inputSample + residual / gain);
        };
        left = record(left, states[0]);
        if (stereo)
            right = record(right, states[1]);
        for (auto& filter : head)
            filter.frame(left, right, stereo);
    }

private:
    struct Channel
    {
        float flux = 0.0f, power = 0.0f, previousOffset = 0.0f, previousRoot = 1.0f, previousU = 0.0f;
    };
    static Layout layout()
    {
        Layout l;
        addFloat(l, "InputDrive", "Input Drive", -30, 30, 0, "dB");
        addChoice(l, "Speed", "Speed", { "30 ips", "15 ips", "7.5 ips" }, 0);
        addFloat(l, "Bias", "Bias", -1, 1, 0);
        addFloat(l, "Harmonics", "Even Harmonics", 0, 10, 0);
        addFloat(l, "LowEmphasis", "Low Emphasis", 0, 10, 2);
        addFloat(l, "HighEmphasis", "High Emphasis", 0, 10, 4);
        return l;
    }
    Control input = control("InputDrive"), speed = control("Speed"), bias = control("Bias"),
            harmonics = control("Harmonics"), low = control("LowEmphasis"), high = control("HighEmphasis");
    std::array<VintageFilter, 5> head;
    std::array<Channel, 2> states {};
    Smooth recordDrive, trim, asymmetry, preEmphasis;
    float fluxStep = 0.0f, powerStep = 0.0f;
};
}

std::unique_ptr<MasteringModule> makeVintageModule(VintageKind kind)
{
    switch (kind)
    {
        case VintageKind::compressor: return std::make_unique<VintageCompressor>();
        case VintageKind::equalizer: return std::make_unique<VintageEQ>();
        case VintageKind::limiter: return std::make_unique<VintageLimiter>();
        case VintageKind::tape: return std::make_unique<VintageTape>();
    }
    jassertfalse;
    return {};
}
}
