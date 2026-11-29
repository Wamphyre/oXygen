#include "../Source/Modules/ExciterModule.h"
#include "../Source/DSP/ExciterOversampling.h"
#include <cmath>
#include <complex>
#include <iostream>
#include <stdexcept>

namespace
{
    using oxygen::ExciterModule;
    constexpr int rate = 48000;
    void require(bool ok, const char* message)
    {
        if (!ok) throw std::runtime_error(message);
    }

    void set(ExciterModule& module, const char* id, float value)
    {
        auto* parameter = module.apvts.getParameter(id);
        if (!parameter) throw std::runtime_error("Missing Exciter parameter");
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    }

    juce::AudioBuffer<float> tone(int channels, int frames, double frequency, double amplitude, int fs = rate)
    {
        juce::AudioBuffer<float> out(channels, frames);
        for (int ch = 0; ch < channels; ++ch)
            for (int n = 0; n < frames; ++n)
                out.setSample(ch, n, (float) (amplitude * std::sin(juce::MathConstants<double>::twoPi * frequency * n / fs)));
        return out;
    }

    void process(ExciterModule& module, juce::AudioBuffer<float>& audio, int block)
    {
        juce::MidiBuffer midi;
        for (int n = 0; n < audio.getNumSamples(); n += block)
        {
            juce::AudioBuffer<float> section(audio.getArrayOfWritePointers(), audio.getNumChannels(),
                                              n, std::min(block, audio.getNumSamples() - n));
            module.processBlock(section, midi);
        }
    }

    double bin(const juce::AudioBuffer<float>& audio, double hz)
    {
        constexpr int count = 8192;
        std::complex<double> sum {};
        for (int n = 0; n < count; ++n)
        {
            const double angle = -juce::MathConstants<double>::twoPi * hz * n / rate;
            sum += (double) audio.getSample(0, audio.getNumSamples() - count + n)
                   * std::complex<double>(std::cos(angle), std::sin(angle));
        }
        return std::abs(sum) * 2.0 / count;
    }

    double db(double ratio) { return 20.0 * std::log10(std::max(1.0e-12, ratio)); }

    void initialise(ExciterModule& effect, double fs, int channels)
    {
        effect.setPlayConfigDetails(channels, channels, fs, 256);
        effect.prepareToPlay(fs, 256);
    }

    void testFirEquivalence()
    {
        // The original JUCE FIR path is the numerical reference, including
        // its integer-latency all-pass. Exercise the SIMD tail, retained FIR
        // samples across very short callbacks, both channels and reset.
        constexpr int maxBlock = 257;
        constexpr int blockLengths[] { 1, 7, 8, 9, 31, maxBlock, 2, 145 };
        for (int channels : { 1, 2 })
        {
            juce::dsp::Oversampling<float> reference((size_t) channels, 2,
                juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true);
            reference.initProcessing(maxBlock);
            oxygen::dsp::ExciterOversampling efficient;
            efficient.prepare(rate, channels, maxBlock);
            require(efficient.getLatencySamples() == juce::roundToInt(reference.getLatencyInSamples()),
                    "Exciter FIR latency differs from the reference");
            juce::AudioBuffer<float> original(channels, maxBlock), result(channels, maxBlock);
            for (int pass = 0; pass < 2; ++pass)
            {
                reference.reset();
                efficient.reset();
                juce::Random noise(51);
                float largestError = 0.0f;
                for (int block = 0; block < 64; ++block)
                {
                    const int length = blockLengths[block % 8];
                    auto input = juce::dsp::AudioBlock<float>(original).getSubBlock(0, (size_t) length);
                    auto output = juce::dsp::AudioBlock<float>(result).getSubBlock(0, (size_t) length);
                    for (int ch = 0; ch < channels; ++ch)
                        for (int n = 0; n < length; ++n)
                            original.setSample(ch, n, block < 32 ? noise.nextFloat() * 2.0f - 1.0f : 0.0f);

                    auto a = reference.processSamplesUp(input);
                    auto b = efficient.processSamplesUp(input);
                    for (int ch = 0; ch < channels; ++ch)
                    {
                        auto* first = a.getChannelPointer((size_t) ch);
                        auto* second = b.getChannelPointer((size_t) ch);
                        for (size_t n = 0; n < a.getNumSamples(); ++n)
                        {
                            largestError = std::max(largestError, std::abs(first[n] - second[n]));
                            first[n] *= first[n];   // Compare the downsamplers on nonlinear content too.
                            second[n] *= second[n];
                        }
                    }
                    reference.processSamplesDown(input);
                    efficient.processSamplesDown(output);
                    for (int ch = 0; ch < channels; ++ch)
                        for (int n = 0; n < length; ++n)
                            largestError = std::max(largestError,
                                std::abs(original.getSample(ch, n) - result.getSample(ch, n)));
                }
                require(largestError < 2.0e-6f, "Exciter FIR samples diverged from the reference");
            }
        }
    }

}

void runExciterTests()
{
    testFirEquivalence();
    for (const int fs : { 22050, 48000, 192000 })
    {
        for (const int channels : { 1, 2 })
        {
            for (int state = 0; state < 3; ++state)
            {
                ExciterModule effect;
                set(effect, "Bypass", state == 2 ? 1.0f : 0.0f);
                set(effect, "Bands", 1);
                set(effect, "Band1Amount", state == 0 ? 0.0f : 11.0f);
                set(effect, "Band1Mix", state == 1 ? 0.0f : 100.0f);
                initialise(effect, fs, channels);
                auto audio = tone(channels, 4096, 731, 0.40, fs);
                const auto dry = audio;
                process(effect, audio, 193);
                const int lag = effect.getLatencySamples();
                require(lag > 0 && lag < 150, "Wrong exciter latency");
                for (int n = 0; n < audio.getNumSamples(); ++n)
                    require(juce::exactlyEqual(audio.getSample(0,n), n < lag ? 0.0f : dry.getSample(0,n-lag)),
                            "Exciter neutral/mix-zero/bypass failed to reconstruct dry audio");
            }
        }
    }

    std::array<double,7> second {}, third {}, fundamental {};
    for (int mode = 0; mode < 7; ++mode)
    {
        ExciterModule effect;
        set(effect,"Bypass",0); set(effect,"Band1Mode",(float) mode); set(effect,"Band1Amount",8);
        initialise(effect, rate, 2);
        auto audio = tone(2, 16384, 375, 0.4);
        process(effect, audio, 197);
        const auto f = bin(audio,375);
        fundamental[(size_t) mode] = db(f / 0.4);
        second[(size_t) mode] = db(bin(audio,750)/f);
        third[(size_t) mode] = db(bin(audio,1125)/f);
        require(std::isfinite(f) && f > 0.05 && audio.getRMSLevel(0,0,16384) < 1.0f,
                "Exciter produced silence or an invalid level");
    }
    std::cout << "Exciter 375 Hz / 0.4 peak / amount 8 (fundamental gain, H2, H3 dB)\n";
    for (size_t m = 0; m < fundamental.size(); ++m)
        std::cout << ExciterModule::modeNames()[(int)m] << " " << fundamental[m] << " " << second[m] << " " << third[m] << "\n";
    require(std::abs(fundamental[5] - 2.1) < 0.5 && std::abs(second[5] + 24.0) < 2.0
                && std::abs(third[5] + 27.8) < 2.5,
            "Triode gain or harmonic balance outside reference tolerance");
    require(second[0] > -30 && second[1] < -75 && second[4] > -25 && third[4] < -70,
            "Symmetric and asymmetric Exciter characters lost their distinct harmonics");

    ExciterModule lowOnly;
    set(lowOnly,"Bypass",0); set(lowOnly,"Bands",1); set(lowOnly,"Band1Amount",8);
    initialise(lowOnly,rate,2);
    auto highTone = tone(2,16384,9000,0.4);
    process(lowOnly,highTone,256);
    require(std::abs(db(bin(highTone,9000)/0.4)) < 0.05, "Low band changes a remote high-frequency fundamental");
    auto lowTone = tone(2,16384,93.75,0.4);
    lowOnly.reset(); process(lowOnly,lowTone,256);
    require(bin(lowTone,187.5) > 0.005, "Low-band Exciter failed to create harmonics");

    ExciterModule bright;
    set(bright,"Bypass",0); set(bright,"Band1Mode",1); set(bright,"Band1Amount",15);
    initialise(bright,rate,1);
    // An odd FFT bin separates the aliased third harmonic from folds of
    // higher harmonics at the internal sample rate.
    constexpr double aliasTone = rate * 1537.0 / 8192.0;
    auto treble = tone(1,16384,aliasTone,0.7);
    process(bright,treble,501);
    const double alias = db(bin(treble,rate - 3.0 * aliasTone)/bin(treble,aliasTone));
    std::cout << "Exciter 9 kHz third harmonic fold: " << alias << " dBc; latency " << bright.getLatencySamples() << "\n";
    require(db(bin(treble,aliasTone) / 0.7) < -4.0, "Alias test did not engage saturation");
    require(alias < -65.0, "Exciter alias suppression failed");

    ExciterModule whole, variable;
    set(whole,"Bypass",0); set(variable,"Bypass",0);
    initialise(whole,rate,2); initialise(variable,rate,2);
    auto lhs = tone(2,8192,534,0.64), rhs = lhs;
    for (auto* effect : { &whole, &variable })
    {
        set(*effect,"Bands",1); set(*effect,"Band1Amount",12); set(*effect,"Band2Mode",4);
        set(*effect,"Band2Amount",5); set(*effect,"LowCrossover",500); set(*effect,"ShelfGain",-8);
    }
    process(whole,lhs,256); process(variable,rhs,37);
    for (int n = 0; n < lhs.getNumSamples(); ++n)
        require(std::abs(lhs.getSample(0,n)-rhs.getSample(0,n)) < 0.00002f, "Exciter automation depends on block size");
}
