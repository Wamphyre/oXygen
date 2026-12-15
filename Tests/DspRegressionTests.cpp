#include <JuceHeader.h>
#include "../Source/AI/MasteringParameterApplier.h"
#include "../Source/DSP/SlidingMinimum.h"
#include "../Source/DSP/EqResponseFit.h"
#include "../Source/DSP/ProgramLoudness.h"
#include <chrono>
#include <iostream>
#include <random>
#include <stdexcept>

void runAssistantWorkflowTests();
void runMasteringAuditTests();
void measureAssistantRenders(const juce::File&, const juce::File&, const juce::File&, bool automaticTarget);
void runCaptureAndReferenceTests();
void testLegacyRackState();
void testRackWorkerRestart();
void runRackParameterTests();
void runModuleQATests();
void runOptionalRackTests();
void runRestorationModuleTests();
void runSpectralModuleTests();
void runVintageModuleTests();
void runExciterTests();
void runMasterRebalanceTests();
void exportOptionalModuleStates(const juce::File& directory);
void runAssistantCancellationTests();
void runDynamicsBenchmark();
void runDynamicsReferenceTests();
void runDynamicEqReferenceTests();
void runMaximizerReferenceTests();

namespace
{
void require(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}
void set(juce::AudioProcessorValueTreeState& state, const juce::String& id, float value)
{
    auto* parameter = state.getParameter(id);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}
juce::AudioBuffer<float> signal(double rate, int channels, double seconds = 3.0)
{
    juce::AudioBuffer<float> audio(channels, (int) (rate * seconds));
    for (int ch = 0; ch < channels; ++ch)
        for (int n = 0; n < audio.getNumSamples(); ++n)
        {
            const double t = n / rate;
            double value = 0.0;
            for (int band = 0; band < 15; ++band)
            {
                const double frequency = oxygen::EqualizerModule::Frequencies[band];
                if (frequency > rate * 0.43) continue;
                value += std::sin(juce::MathConstants<double>::twoPi * frequency * t + band * 0.47 + ch * band * 0.09)
                       * std::pow(100.0 / frequency, 0.30);
            }
            const double envelope = 0.65 + 0.35 * std::exp(-18.0 * std::fmod(t, 0.5));
            audio.setSample(ch, n, (float) (value * envelope * 0.018));
        }
    return audio;
}
void prepare(juce::AudioProcessor& module, double rate, int channels)
{
    module.setPlayConfigDetails(channels, channels, rate, 512);
    module.prepareToPlay(rate, 512);
}
juce::AudioBuffer<float> render(juce::AudioProcessor& module, const juce::AudioBuffer<float>& input,
                                 double rate, bool variable, bool doublePath = false)
{
    prepare(module, rate, input.getNumChannels());
    juce::AudioBuffer<float> output(input);
    juce::MidiBuffer midi;
    constexpr int sizes[] { 1, 13, 127, 512, 71, 256, 3 };
    int step = 0;
    for (int offset = 0; offset < output.getNumSamples();)
    {
        const int count = juce::jmin(variable ? sizes[step++ % 7] : 512, output.getNumSamples() - offset);
        if (doublePath)
        {
            juce::AudioBuffer<double> block(output.getNumChannels(), count);
            for (int ch = 0; ch < block.getNumChannels(); ++ch)
                for (int n = 0; n < count; ++n) block.setSample(ch, n, output.getSample(ch, offset + n));
            module.processBlock(block, midi);
            for (int ch = 0; ch < block.getNumChannels(); ++ch)
                for (int n = 0; n < count; ++n) output.setSample(ch, offset + n, (float) block.getSample(ch, n));
        }
        else
        {
            juce::AudioBuffer<float> block(output.getArrayOfWritePointers(), output.getNumChannels(), offset, count);
            module.processBlock(block, midi);
        }
        offset += count;
    }
    return output;
}
float difference(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    float error = 0.0f;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int n = 0; n < a.getNumSamples(); ++n)
            error = juce::jmax(error, std::abs(a.getSample(ch, n) - b.getSample(ch, n)));
    return error;
}
float rmsDb(const juce::AudioBuffer<float>& audio)
{
    double energy = 0.0;
    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        for (int n = 0; n < audio.getNumSamples(); ++n)
        {
            const auto x = audio.getSample(ch, n);
            require(std::isfinite(x), "Non-finite render");
            energy += (double) x * x;
        }
    return (float) (10.0 * std::log10(energy / (audio.getNumSamples() * audio.getNumChannels()) + 1.0e-20));
}
float truePeakDb(const juce::AudioBuffer<float>& audio)
{
    float peak = audio.getMagnitude(0, audio.getNumSamples());
    std::vector<float> up((size_t) audio.getNumSamples() * 8);
    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
    {
        juce::WindowedSincInterpolator interpolator;
        interpolator.process(0.125, audio.getReadPointer(ch), up.data(), (int) up.size(), audio.getNumSamples(), 0);
        for (float value : up) peak = juce::jmax(peak, std::abs(value));
    }
    return juce::Decibels::gainToDecibels(peak);
}
void testMinimum()
{
    std::mt19937 random(42);
    for (const size_t window : { 1u, 5u, 961u, 3841u })
    {
        oxygen::dsp::SlidingMinimum minimum;
        minimum.prepare(window);
        std::vector<float> naive(window, 1.0f);
        for (size_t n = 0; n < 20000; ++n)
        {
            float value = n % 2000 < 1000 ? (float) (random() % 100) / 100.0f : (float) (n % 1000) / 1000.0f;
            naive[n % window] = value;
            require(minimum.push(value) == *std::min_element(naive.begin(), naive.end()), "Lookahead minimum differs");
        }
        minimum.reset();
        require(minimum.push(1.0f) == 1.0f, "Minimum reset");
    }
    std::cout << "PASS exact lookahead minimum (random, ramps, ties, wrap and reset)\n";
}
void testCrossovers()
{
    for (const double rate : { 44100.0, 48000.0, 96000.0 })
    {
        for (const double frequency : { 40.0, 120.0, 200.0, 1400.0, 2000.0, 6000.0, 8000.0, 14000.0 })
        {
            juce::AudioBuffer<float> tone(2, (int) rate);
            for (int ch = 0; ch < 2; ++ch)
                for (int n = 0; n < tone.getNumSamples(); ++n)
                    tone.setSample(ch, n, (float) (0.1 * std::sin(juce::MathConstants<double>::twoPi * frequency * n / rate)));
            oxygen::StereoImagerModule imager;
            oxygen::MultibandCompressorModule compressor;
            for (const auto* band : { "Low", "LowMid", "HighMid", "High" })
                set(compressor.apvts, juce::String(band) + "Ratio", 1.0f);
            for (auto* module : { (juce::AudioProcessor*) &imager, (juce::AudioProcessor*) &compressor })
            {
                auto result = render(*module, tone, rate, false);
                const int start = (int) (rate * 0.5);
                const float ratio = result.getRMSLevel(0, start, start) / tone.getRMSLevel(0, start, start);
                require(std::abs(juce::Decibels::gainToDecibels(ratio)) < 0.025f, "Crossover colours unity response");
            }
        }
    }
    std::cout << "PASS flat crossover magnitude at 44.1/48/96 kHz\n";
}
void testBlockSizes()
{
    const auto audio = signal(48000.0, 2, 1.0);
    oxygen::MasteringParameters params;
    params.dynamicEqRanges.fill(3.0f);
    params.dynamicEqThresholds.fill(-40.0f);
    params.maximizerThreshold = -10.0f;
    params.highWidth = 1.2f;
    for (int kind = 0; kind < 4; ++kind)
    {
        auto make = [kind]() -> std::unique_ptr<juce::AudioProcessor>
        {
            if (kind == 0) return std::make_unique<oxygen::DynamicEqModule>();
            if (kind == 1) return std::make_unique<oxygen::MultibandCompressorModule>();
            if (kind == 2) return std::make_unique<oxygen::StereoImagerModule>();
            return std::make_unique<oxygen::MaximizerModule>();
        };
        auto a = make(), b = make(), c = make();
        for (auto* module : { a.get(), b.get(), c.get() }) oxygen::applyParametersToModule(module, params);
        auto fixed = render(*a, audio, 48000.0, false);
        auto variable = render(*b, audio, 48000.0, true);
        auto doubleOutput = render(*c, audio, 48000.0, true, true);
        require(difference(fixed, variable) < 2.0e-5f, "Host block size changes module " + std::to_string(kind));
        require(difference(variable, doubleOutput) < 2.0e-5f, "Double fallback changes module " + std::to_string(kind));
    }
    std::cout << "PASS variable blocks and float/double paths\n";
}
void testAutomationTiming()
{
    auto input = signal(48000.0, 2, 0.2);
    const auto automated = [&](int blockSize)
    {
        auto output = input;
        oxygen::EqualizerModule eq;
        oxygen::GainModule gain;
        prepare(eq, 48000.0, 2);
        prepare(gain, 48000.0, 2);
        juce::MidiBuffer midi;
        constexpr int event = 2021;
        for (int offset = 0; offset < output.getNumSamples();)
        {
            if (offset == event)
            {
                set(eq.apvts, "Gain8", 10.0f);
                auto* trim = dynamic_cast<juce::RangedAudioParameter*>(gain.getParameters()[0]);
                trim->setValueNotifyingHost(trim->convertTo0to1(0.35f));
            }
            const int end = offset < event ? event : output.getNumSamples();
            const int count = juce::jmin(blockSize, end - offset);
            juce::AudioBuffer<float> section(output.getArrayOfWritePointers(), 2, offset, count);
            eq.processBlock(section, midi);
            gain.processBlock(section, midi);
            offset += count;
        }
        return output;
    };
    require(difference(automated(7), automated(1024)) < 3.0e-6f, "EQ or trim automation depends on host block size");

    oxygen::GainModule gain;
    gain.getParameters()[0]->setValueNotifyingHost(0.25f);
    prepare(gain, 48000.0, 1);
    juce::AudioBuffer<float> block(1, 512);
    juce::MidiBuffer midi;
    for (bool bypass : { true, false })
    {
        gain.getBypassParameter()->setValueNotifyingHost(bypass ? 1.0f : 0.0f);
        float previous = bypass ? 0.5f : 1.0f;
        for (int pass = 0; pass < 2; ++pass)
        {
            std::fill_n(block.getWritePointer(0), 512, 1.0f);
            gain.processBlock(block, midi);
            for (int n = 0; n < 512; ++n)
            {
                const float sample = block.getSample(0, n);
                require(std::abs(sample - previous) < 0.001f, "Trim bypass discontinuity");
                previous = sample;
            }
        }
        require(std::abs(previous - (bypass ? 1.0f : 0.5f)) < 1e-6f, "Trim bypass did not settle");
    }
}

void testProgramLoudness()
{
    for (const int rate : { 44100, 48000, 96000 })
    {
        juce::AudioBuffer<float> tone(2, 4 * rate);
        for (int n = 0; n < tone.getNumSamples(); ++n)
        {
            const auto value = (float) (0.1 * std::sin(juce::MathConstants<double>::twoPi * 997.0 * n / rate));
            for (int ch = 0; ch < 2; ++ch)
                tone.setSample(ch, n, value);
        }
        const auto [integrated, shortTerm] = oxygen::dsp::measureProgramLoudness(tone, rate, [] {});
        require(std::abs(integrated + 20.0f) < 0.08f && std::abs(shortTerm + 20.0f) < 0.08f,
                "Dual-mono 997 Hz reference differs from -20 LUFS");
        tone.clear(1, 0, tone.getNumSamples());
        const auto mono = oxygen::dsp::measureProgramLoudness(tone, rate, [] {});
        require(std::abs(integrated - mono.first - 3.0103f) < 0.001f, "Loudness channel energy sum");
        tone.applyGain(0.001f);
        require(oxygen::dsp::measureProgramLoudness(tone, rate, [] {}).first == -100.0f, "Absolute loudness gate");
    }
}
void testLimiterSafety()
{
    for (double rate : { 44100.0, 48000.0, 96000.0 })
        for (int mode = 0; mode < 3; ++mode)
        {
            auto input = signal(rate, 2, 0.25);
            input.applyGain(0.9f / input.getMagnitude(0, input.getNumSamples()));
            oxygen::MaximizerModule limiter;
            set(limiter.apvts, "Threshold", -6.0f);
            set(limiter.apvts, "Ceiling", -1.0f);
            set(limiter.apvts, "Release", 120.0f);
            set(limiter.apvts, "Mode", (float) mode);
            const auto output = render(limiter, input, rate, true);
            const float peak = truePeakDb(output);
            std::cout << "Limiter " << rate << " Hz, mode " << mode << ": " << peak << " dBTP\n";
            require(peak <= -0.70f, "Hot limiter render exceeds true-peak tolerance: " + std::to_string(peak));
            oxygen::MaximizerModule bypass;
            set(bypass.apvts, "Bypass", 1.0f);
            juce::AudioBuffer<float> impulse(2, 2048);
            impulse.clear();
            impulse.setSample(0, 0, 0.5f);
            const auto delayed = render(bypass, impulse, rate, true);
            require(delayed.getSample(0, bypass.getLatencySamples()) == 0.5f, "Bypass latency mismatch");
        }
    std::cout << "PASS hot limiter renders in all modes and latency-compensated bypass at 44.1/48/96 kHz\n";
}

std::array<double, 15> toneProfile(const juce::AudioBuffer<float>& audio, double rate)
{
    std::array<double, 15> profile {};
    for (int band = 0; band < 15; ++band)
    {
        double real = 0.0, imaginary = 0.0;
        for (int n = (int) rate; n < audio.getNumSamples(); ++n)
        {
            const double phase = juce::MathConstants<double>::twoPi * oxygen::EqualizerModule::Frequencies[band] * n / rate;
            real += audio.getSample(0, n) * std::cos(phase);
            imaginary += audio.getSample(0, n) * std::sin(phase);
        }
        profile[(size_t) band] = 10.0 * std::log10(real * real + imaginary * imaginary + 1.0e-20);
    }
    const double mean = std::accumulate(profile.begin(), profile.end(), 0.0) / 15.0;
    for (auto& value : profile) value -= mean;
    return profile;
}
double tonalError(const juce::AudioBuffer<float>& source, const juce::AudioBuffer<float>& reference)
{
    const auto a = toneProfile(source, 48000.0), b = toneProfile(reference, 48000.0);
    double sum = 0.0;
    for (size_t i = 0; i < a.size(); ++i) sum += (a[i] - b[i]) * (a[i] - b[i]);
    return std::sqrt(sum / 15.0);
}
void testAssistant()
{
    oxygen::InferenceEngine engine;
    auto reference = signal(48000.0, 2);
    auto source = reference;
    oxygen::EqualizerModule colour;
    for (int band = 0; band < 15; ++band)
        set(colour.apvts, "Gain" + juce::String(band), band < 6 ? 1.5f : -1.5f);
    source = render(colour, source, 48000.0, false);
    const auto params = engine.matchReference(source, 48000.0, reference, 48000.0);
    require(params.usedAnalysis, "Reference analysis failed");
    oxygen::EqualizerModule correction;
    oxygen::applyParametersToModule(&correction, params);
    auto corrected = render(correction, source, 48000.0, false);
    const double before = tonalError(source, reference), after = tonalError(corrected, reference);
    std::cout << "Reference tonal RMS error: " << before << " -> " << after << " dB\n";
    require(after < before * 0.65, "Reference matching does not improve measured tone");

    const auto half = engine.matchReference(source, 48000.0, reference, 48000.0, {}, 0.5f);
    const auto zero = engine.matchReference(source, 48000.0, reference, 48000.0, {}, 0.0f);
    for (size_t i = 0; i < params.eqBandGains.size(); ++i)
    {
        require(std::abs(half.eqBandGains[i] - 0.5f * params.eqBandGains[i]) < 0.001f,
                "Reference EQ amount did not scale the fitted dB curve");
        require(zero.eqBandGains[i] == 0.0f, "0% reference EQ should be flat");
    }

    const auto smooth = engine.matchReference(source, 48000.0, reference, 48000.0, {}, 1.0f, 2.0f);
    const auto curveVariation = [](const auto& gains)
    {
        float variation = 0.0f;
        for (size_t i = 1; i < gains.size(); ++i)
            variation += std::abs(gains[i] - gains[i - 1]);
        return variation;
    };
    require(curveVariation(smooth.eqBandGains) < curveVariation(params.eqBandGains),
            "Reference smoothing failed to reduce variation in the correction curve");
    auto quieterReference = reference;
    quieterReference.applyGain(0.25f);
    const auto identical = engine.matchReference(reference, 48000.0, quieterReference, 48000.0);
    for (float gain : identical.eqBandGains) require(std::abs(gain) < 0.05f, "Reference EQ depends on level");

    source = reference;
    source.applyGain(0.2f);
    const auto suggestion = engine.predict(source, 48000.0, { oxygen::AssistantGenre::Pop, oxygen::ArtisticDirection::Balanced });
    require(suggestion.usedAnalysis && suggestion.maximizerThreshold < -8.0f, "Quiet source retains fixed gain cap");
    oxygen::MultibandCompressorModule dynamics;
    oxygen::applyParametersToModule(&dynamics, suggestion);
    auto compressed = render(dynamics, source, 48000.0, true);
    auto neutral = suggestion;
    neutral.lowRatio = neutral.lowMidRatio = neutral.highMidRatio = neutral.highRatio = 1.0f;
    oxygen::applyParametersToModule(&dynamics, neutral);
    const auto uncompressed = render(dynamics, source, 48000.0, true);
    const auto reduction = rmsDb(uncompressed) - rmsDb(compressed);
    std::cout << "Assistant quiet-source multiband reduction: " << reduction << " dB\n";
    require(reduction > 0.1f && reduction < 2.5f, "Quiet mix compression inactive or excessive");
    oxygen::AssistantContext target;
    target.genre = oxygen::AssistantGenre::Pop;
    target.targetLufs = -23.0f;
    const auto quiet = engine.predict(source, 48000.0, target);
    target.targetLufs = -17.0f;
    const auto loud = engine.predict(source, 48000.0, target);
    require(quiet.previewLufs && loud.previewLufs && std::abs(*quiet.previewLufs + 23.0f) <= 0.5f
            && std::abs(*loud.previewLufs + 17.0f) <= 0.5f, "Post-limiter preview missed a reachable target");
    const auto netDrive = [](const oxygen::MasteringParameters& settings)
    {
        return juce::Decibels::gainToDecibels(settings.outputGain) - settings.maximizerThreshold;
    };
    require(std::abs(netDrive(loud) - netDrive(quiet) - 6.0f) < 0.05f, "Custom LUFS targets lost their gain spacing");
    auto output = source;
    std::array<std::unique_ptr<juce::AudioProcessor>, 6> rack {
        std::make_unique<oxygen::EqualizerModule>(), std::make_unique<oxygen::DynamicEqModule>(),
        std::make_unique<oxygen::MultibandCompressorModule>(), std::make_unique<oxygen::StereoImagerModule>(),
        std::make_unique<oxygen::GainModule>(), std::make_unique<oxygen::MaximizerModule>()
    };
    for (auto& module : rack)
    {
        oxygen::applyParametersToModule(module.get(), suggestion);
        output = render(*module, output, 48000.0, true);
    }
    const float lift = rmsDb(output) - rmsDb(source);
    const float peak = truePeakDb(output);
    const float crest = peak - rmsDb(output);
    std::cout << "Assistant quiet-source lift: " << lift << " dB; true peak: " << peak << " dBTP; crest: " << crest << " dB\n";
    require(lift > 8.0f, "Master remains too quiet");
    require(peak <= -0.65f, "Master exceeded true-peak headroom tolerance");
    require(crest > 6.0f, "Master flattened transients");
    require(rmsDb(output) > -20.0f, "Calibrated master misses a useful output level");

    juce::AudioBuffer<float> silence(2, 48000);
    silence.clear();
    require(!engine.predict(silence, 48000.0).usedAnalysis, "Silence accepted");
    require(!engine.matchReference(source, 48000.0, silence, 48000.0).usedAnalysis, "Silent reference accepted");
    silence.setSample(0, 0, std::numeric_limits<float>::quiet_NaN());
    require(!engine.predict(silence, 48000.0).usedAnalysis, "NaN accepted");
    auto mono = signal(48000.0, 1, 1.0);
    require(engine.predict(mono, 48000.0).usedAnalysis, "Mono analysis failed");
    std::cout << "PASS assistant/reference renders, level independence, invalid input and mono\n";
}
void benchmarkMinimum()
{
    constexpr size_t window = 961, count = 300000;
    std::vector<float> input(count), ring(window, 1.0f);
    std::mt19937 random(42);
    for (auto& value : input) value = (float) (random() % 10000) / 10000.0f;
    const auto start = std::chrono::steady_clock::now();
    double naiveChecksum = 0.0;
    for (size_t n = 0; n < count; ++n)
    {
        ring[n % window] = input[n];
        naiveChecksum += *std::min_element(ring.begin(), ring.end());
    }
    const auto middle = std::chrono::steady_clock::now();
    oxygen::dsp::SlidingMinimum minimum;
    minimum.prepare(window);
    double fastChecksum = 0.0;
    for (float value : input) fastChecksum += minimum.push(value);
    const auto end = std::chrono::steady_clock::now();
    require(naiveChecksum == fastChecksum, "Benchmark checksums differ");
    std::cout << "Lookahead detector only, 300000 samples, 961-sample window: scan "
              << std::chrono::duration<double, std::milli>(middle - start).count() << " ms; queue "
              << std::chrono::duration<double, std::milli>(end - middle).count() << " ms\n";
}

}
int main(int argc, char** argv)
{
    const bool workflow = argc > 1 && std::string(argv[1]) == "--workflow";
   #if JUCE_LINUX
    if (workflow && juce::SystemStats::getEnvironmentVariable("DISPLAY", {}).isEmpty())
    {
        std::cout << "GUI workflow tests require an X11 display (e.g. xvfb-run).\n";
        return 77;
    }
   #endif
    juce::ScopedJuceInitialiser_GUI init;
    juce::ScopedNoDenormals noDenormals;
    try
    {
        if ((argc == 5 || (argc == 6 && std::string(argv[5]) == "--auto"))
            && std::string(argv[1]) == "--render-assistants")
        {
            const auto current = juce::File::getCurrentWorkingDirectory();
            measureAssistantRenders(current.getChildFile(argv[2]), current.getChildFile(argv[3]), current.getChildFile(argv[4]), argc == 6);
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--export-module-states")
        {
            exportOptionalModuleStates(juce::File::getCurrentWorkingDirectory().getChildFile(argv[2]));
            return 0;
        }
        if (argc == 2 && std::string(argv[1]) == "--optional")
        {
            runOptionalRackTests();
            runRestorationModuleTests();
            runSpectralModuleTests();
            runVintageModuleTests();
            runExciterTests();
            runMasterRebalanceTests();
            return 0;
        }
        if (argc == 2 && std::string(argv[1]) == "--module-qa")
        {
            runModuleQATests();
            return 0;
        }
        if (argc == 2 && std::string(argv[1]) == "--mastering-audit")
        {
            runCaptureAndReferenceTests();
            runMasteringAuditTests();
            return 0;
        }
        if (workflow) { runAssistantWorkflowTests(); return 0; }
        if (argc > 1 && std::string(argv[1]) == "--benchmark") { benchmarkMinimum(); return 0; }
        if (argc > 1 && std::string(argv[1]) == "--benchmark-dynamics") { runDynamicsBenchmark(); return 0; }
        runRackParameterTests();
        testRackWorkerRestart();
        testLegacyRackState();
        testMinimum();
        testCrossovers();
        testBlockSizes();
        testAutomationTiming();
        testProgramLoudness();
        testLimiterSafety();
        runDynamicEqReferenceTests();
        runDynamicsReferenceTests();
        runMaximizerReferenceTests();
        testAssistant();
        runAssistantCancellationTests();
    }
    catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
    return 0;
}
