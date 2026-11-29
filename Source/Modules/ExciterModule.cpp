#include "ExciterModule.h"
#include "../DSP/ExciterCurves.h"
#include "../DSP/ExciterOversampling.h"
#include "../DSP/FourBandCrossover.h"
#include "../DSP/SmoothedBiquad.h"
#include "../GUI/ExciterEditor.h"
#include <algorithm>
#include <cmath>

namespace oxygen
{
    namespace
    {
        using Ramp = juce::LinearSmoothedValue<float>;
        using Param = std::atomic<float>*;
        constexpr std::array<const char*, 3> crossoverIds { "LowCrossover", "MidCrossover", "HighCrossover" };
        constexpr int numCharacters = 7, triode = 5, dualTriode = 6;

        OptionalModule::Layout layout()
        {
            OptionalModule::Layout result;
            auto addFloat = [&](const juce::String& id, const juce::String& name, float lo, float hi,
                                float step, float initial, const char* unit, float skew = 1.0f)
            {
                result.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name,
                    juce::NormalisableRange<float>(lo, hi, step, skew), initial,
                    juce::AudioParameterFloatAttributes().withLabel(unit)));
            };
            result.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID("Bands", 1),
                "Band Layout", juce::StringArray { "Full band", "Four bands" }, 0));
            addFloat(crossoverIds[0], "Low Crossover", 40, 800, 1, 200, "Hz", 0.5f);
            addFloat(crossoverIds[1], "Mid Crossover", 850, 4500, 1, 2000, "Hz", 0.7f);
            addFloat(crossoverIds[2], "High Crossover", 4600, 18000, 1, 6000, "Hz", 0.7f);
            for (int i = 1; i <= 4; ++i)
            {
                const auto id = "Band" + juce::String(i);
                const auto name = "Band " + juce::String(i) + " ";
                result.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID(id + "Mode", 1),
                    name + "Mode", ExciterModule::modeNames(), triode));
                addFloat(id + "Amount", name + "Amount", 0, 15, 0.01f, 0, "");
                addFloat(id + "Mix", name + "Mix", 0, 100, 0.1f, 100, "%");
            }
            addFloat("ShelfFreq", "Post Shelf Frequency", 1000, 20000, 1, 5000, "Hz", 0.35f);
            addFloat("ShelfGain", "Post Shelf Gain", -18, 0, 0.1f, 0, "dB");
            return result;
        }

        // Expand sparse measured transfer knots to uniform lookup tables outside
        // processBlock. Shape-preserving cubic interpolation avoids overshoot
        // between neighbouring points and derivative steps at the knots.
        struct TransferBank
        {
            static constexpr int steps = 4096;
            static constexpr float scale = steps / 4.0f;
            using Table = std::array<float, steps + 1>;
            std::array<std::array<Table, 3>, numCharacters> curves {};

            TransferBank()
            {
                const auto& x = exciter::inputKnots;
                for (size_t mode = 0; mode < curves.size(); ++mode)
                    for (size_t drive = 0; drive < curves[mode].size(); ++drive)
                    {
                        const auto& y = exciter::measuredCurves[mode][drive];
                        exciter::Knots slopes {};
                        const auto secant = [&](size_t i) { return (y[i + 1] - y[i]) / (x[i + 1] - x[i]); };
                        slopes.front() = secant(0);
                        slopes.back() = secant(x.size() - 2);
                        for (size_t i = 1; i + 1 < x.size(); ++i)
                        {
                            const float l = secant(i - 1), r = secant(i);
                            slopes[i] = l * r > 0.0f ? 2.0f * l * r / (l + r) : 0.0f;
                        }
                        for (int sample = 0; sample <= steps; ++sample)
                        {
                            const float u = static_cast<float>(sample) / scale - 2.0f;
                            float value;
                            if (u <= x.front() || u >= x.back())
                            {
                                const size_t edge = u < 0.0f ? 0 : x.size() - 1;
                                const float dx = u - x[edge];
                                value = y[edge] + slopes[edge] * dx / (1.0f + std::abs(dx));
                            }
                            else
                            {
                                const size_t i = (size_t) (std::upper_bound(x.begin(), x.end(), u) - x.begin() - 1);
                                const float width = x[i+1] - x[i], t = (u - x[i]) / width, s = 1.0f - t;
                                value = s*s*(1.0f + 2*t)*y[i] + t*t*(3.0f - 2*t)*y[i+1]
                                      + width*t*s*(s*slopes[i] - t*slopes[i+1]);
                            }
                            curves[mode][drive][(size_t) sample] = value;
                        }
                    }
            }

            static float read(const Table& tab, float x) noexcept
            {
                const float position = juce::jlimit(0.0f, (float) steps, (x + 2.0f) * scale);
                const int index = std::min((int) position, steps - 1);
                return juce::jmap(position - (float) index, tab[(size_t) index], tab[(size_t) index + 1]);
            }
            static void lookup(const Table& table, const float* input, float* out, int count)
            {
               #if OXYGEN_EXCITER_AVX2
                if (dsp::exciterWide::available())
                {
                    const int done = dsp::exciterWide::lookup(table.data(), steps, scale, input, out, count);
                    for (int i = done; i < count; ++i) out[i] = read(table, input[i]);
                    return;
                }
               #endif
                const auto range = juce::FloatVectorOperations::findMinAndMax(input, count);
                // No positions need clamping in the body of this common case.
                // The strict upper bound also leaves room for the next LUT point.
                if (range.getStart() >= -2.0f && range.getEnd() < 1.999f)
                {
                    for (int i = 0; i < count; ++i)
                    {
                        const float position = (input[i] + 2.0f) * scale;
                        const auto index = (size_t) (int) position;
                        out[i] = juce::jmap(position - (float) index, table[index], table[index + 1]);
                    }
                }
                else
                    for (int i = 0; i < count; ++i)
                        out[i] = read(table, input[i]);
            }
        };

        const TransferBank& transfers()
        {
            static const TransferBank bank;
            return bank;
        }

        // A level-dependent operating point accounts for the changing even
        // harmonic series of the two triode characters. The detector uses a
        // sine-peak-equivalent rectified mean with a 20 ms time constant.
        constexpr float biasAnchors[2][3][3] {
            { {0.245f,0.212f,0.175f}, {0.35f,0.314f,0.219f}, {0.490f,0.427f,0.273f} },
            { {-0.026f,-0.006f,-0.031f}, {-0.132f,-0.133f,-0.099f}, {-0.165f,-0.133f,-0.079f} }
        };
        struct ToneState
        {
            float dc = 0.0f, treble = 0.0f, level = 0.0f, bias = 0.0f, zero = 0.0f;
            int biasTick = 0;
        };
        struct Band
        {
            Param mode {}, amount {}, mix {};
            Ramp amountRamp, mixRamp;
            std::array<Ramp, numCharacters> modeRamp;
            std::array<float, numCharacters> weights {};
            int selected = triode, segment = 0;
            float blend = 0, wet = 0, smoothTreble = 0, dcStep = 0;
            bool morph = false;
            const TransferBank::Table* primary = nullptr;
            const TransferBank::Table* secondary = nullptr;
            std::array<float, 3> biasAtLevel {};
            float levelStep = 0.0f;
            std::array<ToneState, 2> splitState {}, fullState {};

            void update(bool initial, double rate)
            {
                const int next = juce::jlimit(0, numCharacters - 1, juce::roundToInt(mode->load()));
                const auto set = [&](Ramp& ramp, float target)
                {
                    if (initial)
                    {
                        ramp.reset(rate, 0.012);
                        ramp.setCurrentAndTargetValue(target);
                    }
                    else ramp.setTargetValue(target);
                };
                set(amountRamp, amount->load());
                set(mixRamp, 0.01f * mix->load());
                if (initial || next != selected)
                {
                    selected = next;
                    morph = !initial;
                    for (int i = 0; i < numCharacters; ++i)
                    {
                        set(modeRamp[(size_t) i], i == next ? 1.0f : 0.0f);
                        weights[(size_t) i] = modeRamp[(size_t) i].getCurrentValue();
                    }
                }
                if (initial)
                {
                    splitState = {}; fullState = {};
                    levelStep = (float) -std::expm1(-1.0 / (rate * 0.020));
                }
            }

            bool moving() const { return morph || amountRamp.isSmoothing() || mixRamp.isSmoothing(); }

            void advance(const TransferBank& bank, float dc15, float dc30, float dc33)
            {
                const float drive = amountRamp.getNextValue();
                wet = mixRamp.getNextValue() * juce::jmin(1.0f, drive * 4.0f);
                segment = drive < 4.0f ? 0 : (drive < 8.0f ? 1 : 2);
                blend = segment == 2 ? (drive - 8.0f) / 7.0f : (drive - 4.0f * (float) segment) * 0.25f;
                if (morph)
                {
                    for (size_t i = 0; i < weights.size(); ++i)
                        weights[i] = modeRamp[i].getNextValue();
                    morph = modeRamp[(size_t) selected].isSmoothing();
                }
                const auto& tables = bank.curves[(size_t) selected];
                primary = segment == 0 ? nullptr : &tables[(size_t)(segment - 1)];
                secondary = &tables[(size_t) segment];
                if (selected >= triode)
                {
                    const auto& anchors = biasAnchors[selected - triode];
                    for (size_t i = 0; i < biasAtLevel.size(); ++i)
                        biasAtLevel[i] = juce::jmap(blend, segment == 0 ? 0.0f : anchors[segment-1][i], anchors[segment][i]);
                }
                smoothTreble = weights[triode];
                dcStep = dc15 + (dc30 - dc15) * smoothTreble + (dc33 - dc15) * weights[dualTriode];
            }

            float shape(float x) const
            {
                const float lower = primary == nullptr ? x : TransferBank::read(*primary, x);
                if (blend <= 0.0f) return lower;
                return juce::jmap(blend, lower, TransferBank::read(*secondary, x));
            }

            float residual(const TransferBank& bank, float x, ToneState& history, float trebleStep) const
            {
                if (wet <= 0.0f) { history = {}; return 0.0f; }
                if (selected >= triode)
                {
                    history.level += levelStep * (std::abs(x) - history.level);
                    if (history.biasTick == 0)
                    {
                        const float level = juce::MathConstants<float>::halfPi * history.level;
                        if (level < 0.15f)
                            history.bias = juce::jmap(level / 0.15f, biasAtLevel[0], biasAtLevel[1]);
                        else if (level < 0.4f)
                            history.bias = juce::jmap((level - 0.15f) * 4.0f, biasAtLevel[1], biasAtLevel[2]);
                        else
                            history.bias = std::max(0.0f, (0.8f - level) * 2.5f) * biasAtLevel[2];
                        history.zero = shape(history.bias);
                    }
                    history.biasTick = (history.biasTick + 1) & 15;
                }
                else { history.bias = history.zero = 0.0f; }
                float y = 0.0f;
                if (morph)
                {
                    for (int i = 0; i < numCharacters; ++i)
                        if (weights[(size_t) i] > 0.0f)
                        {
                            const auto& anchor = bank.curves[(size_t) i];
                            const float input = x + history.bias;
                            const float low = segment == 0 ? input : TransferBank::read(anchor[(size_t)(segment - 1)], input);
                            y += weights[(size_t) i] * juce::jmap(blend, low, TransferBank::read(anchor[(size_t) segment], input));
                        }
                }
                else y = shape(x + history.bias);
                y -= history.zero;
                history.treble += trebleStep * (y - history.treble);
                y += smoothTreble * (history.treble - y);
                history.dc += dcStep * (y - history.dc);
                return wet * (y - history.dc - x);
            }

            void processStatic(const TransferBank& bank, float* samples, int count,
                               ToneState& history, float trebleStep, float* shaped) const
            {
                if (wet <= 0.0f)
                {
                    history = {};
                    juce::FloatVectorOperations::clear(samples, count);
                    return;
                }
                if (selected >= triode)
                {
                    for (int i = 0; i < count; ++i)
                        samples[i] = residual(bank, samples[i], history, trebleStep);
                    return;
                }

                // The non-triode shapes have no input-dependent bias. Keep
                // the table reads independent of the following IIR recurrences.
                if (primary != nullptr && blend <= 0.0f)
                    TransferBank::lookup(*primary, samples, shaped, count);
                else
                    for (int i = 0; i < count; ++i)
                        shaped[i] = shape(samples[i]);

                history.bias = history.zero = 0.0f;
               #if JUCE_USE_SIMD
                // The DC remover and the treble memory are independent first-
                // order sections. Advance them in two lanes of the same vector.
                // This keeps both histories exact even across mode automation.
                using Vector = juce::dsp::SIMDRegister<float>;
                Vector state(0.0f), steps(0.0f);
                state.set(0, history.dc);
                state.set(1, history.treble);
                steps.set(0, dcStep);
                steps.set(1, trebleStep);
                for (int i = 0; i < count; ++i)
                {
                    const float y = shaped[i];
                    state += steps * (Vector(y) - state);
                    samples[i] = wet * (y - state.get(0) - samples[i]);
                }
                history.dc = state.get(0);
                history.treble = state.get(1);
               #else
                float dc = history.dc, high = history.treble;
                for (int i = 0; i < count; ++i)
                {
                    const float y = shaped[i];
                    high += trebleStep * (y - high);
                    dc += dcStep * (y - dc);
                    samples[i] = wet * (y - dc - samples[i]);
                }
                history.dc = dc;
                history.treble = high;
               #endif
            }
        };
    }

    juce::StringArray ExciterModule::modeNames()
    {
        return { "Analog", "Retro", "Tape", "Tube", "Warm", "Triode", "Dual Triode" };
    }

    struct ExciterModule::Engine
    {
        explicit Engine(juce::AudioProcessorValueTreeState& state)
        {
            route = state.getRawParameterValue("Bands");
            shelfFrequency = state.getRawParameterValue("ShelfFreq");
            shelfGain = state.getRawParameterValue("ShelfGain");
            for (size_t i = 0; i < cuts.size(); ++i) cuts[i] = state.getRawParameterValue(crossoverIds[i]);
            for (size_t i = 0; i < bands.size(); ++i)
            {
                const auto id = "Band" + juce::String((int) i + 1);
                bands[i].mode = state.getRawParameterValue(id + "Mode");
                bands[i].amount = state.getRawParameterValue(id + "Amount");
                bands[i].mix = state.getRawParameterValue(id + "Mix");
            }
        }

        void prepare(double sampleRate, int maxBlockSize, int channels, bool bypassed)
        {
            rate = sampleRate;
            maxBlock = std::max(1, maxBlockSize);
            const auto count = (size_t) juce::jlimit(1, 2, channels);
            up = std::make_unique<dsp::ExciterOversampling>();
            up->prepare(rate, (int) count, maxBlock);
            highRate = rate * 4.0;
            latency = up->getLatencySamples();
            dryDelay.setSize((int) count, latency);
            delayed.setSize((int) count, maxBlock);
            bandScratch.setSize(4, 4 * maxBlock);
            shapeScratch.resize((size_t) maxBlock * 4);
            crossover.prepare({ highRate, (juce::uint32) (4 * maxBlock), (juce::uint32) count });
            const auto step = [&](double hz) { return (float) -std::expm1(-juce::MathConstants<double>::twoPi * hz / highRate); };
            dc15 = step(15); dc30 = step(30); dc33 = step(33);
            treble = step(14500);
            bank = &transfers();
            reset(bypassed);
        }

        void reset(bool bypassed)
        {
            if (!up) return;
            up->reset();
            dryDelay.clear();
            dryPos = tick = 0;
            crossover.reset();
            shelf.reset();
            wetRamp.reset(rate, 0.010);
            wetRamp.setCurrentAndTargetValue(bypassed ? 0.0f : 1.0f);
            split.reset(highRate, 0.018);
            split.setCurrentAndTargetValue(route->load());
            for (size_t i = 0; i < cuts.size(); ++i)
            {
                cutRamp[i].reset(highRate, 0.025);
                cutRamp[i].setCurrentAndTargetValue(cuts[i]->load());
            }
            for (auto& band : bands) band.update(true, highRate);
            shelfHasHistory = false;
            setShelf(true);
            dormant = bypassed;
        }

        void setShelf(bool initial)
        {
            const float hz = std::min(shelfFrequency->load(), (float) (rate * 0.45));
            const float gain = shelfGain->load();
            if (!initial && juce::exactlyEqual(hz, oldShelfHz) && juce::exactlyEqual(gain, oldShelfGain)) return;
            const auto c = juce::dsp::IIR::ArrayCoefficients<double>::makeHighShelf(
                rate, hz, std::sqrt(0.5), juce::Decibels::decibelsToGain((double) gain));
            shelf.setCoefficients({ c[0]/c[3], c[1]/c[3], c[2]/c[3], c[4]/c[3], c[5]/c[3] },
                                  initial ? 0 : juce::roundToInt(rate * 0.012));
            shelfHasHistory |= !juce::exactlyEqual(gain, 0.0f);
            oldShelfHz = hz; oldShelfGain = gain;
        }

        void process(juce::AudioBuffer<float>& audio, bool bypassed)
        {
            if (!up || audio.getNumChannels() == 0) return;
            const int channels = std::min(audio.getNumChannels(), delayed.getNumChannels());
            wetRamp.setTargetValue(bypassed ? 0.0f : 1.0f);
            if (dormant && !bypassed)
            {
                up->reset();
                crossover.reset();
                shelf.reset();
                tick = 0;
                for (auto& band : bands) band.update(true, highRate);
            }
            dormant = bypassed && !wetRamp.isSmoothing();
            const float layoutChoice = route->load();
            if (layoutChoice > 0.5f && split.getCurrentValue() <= 0.0f)
            {
                // The idle branch may still contain music from an earlier split.
                crossover.reset();
                for (auto& band : bands) band.splitState = {};
                tick = 0;
            }
            else if (layoutChoice < 0.5f && split.getCurrentValue() >= 1.0f)
            {
                bands[0].fullState = {};
            }
            split.setTargetValue(layoutChoice);
            for (size_t i = 0; i < cuts.size(); ++i) cutRamp[i].setTargetValue(cuts[i]->load());
            for (auto& band : bands) band.update(false, highRate);
            setShelf(false);
            for (int pos = 0; pos < audio.getNumSamples(); pos += maxBlock)
            {
                const int n = std::min(maxBlock, audio.getNumSamples() - pos);
                juce::AudioBuffer<float> chunk(audio.getArrayOfWritePointers(), channels, pos, n);
                // Copy the dry delay in contiguous spans, including callbacks
                // larger than the ring. One read/write position gives exactly
                // the reported integer number of samples.
                for (int i = 0; i < n;)
                {
                    const int span = std::min(n - i, latency - dryPos);
                    for (int ch = 0; ch < channels; ++ch)
                    {
                        delayed.copyFrom(ch, i, dryDelay, ch, dryPos, span);
                        dryDelay.copyFrom(ch, dryPos, chunk, ch, i, span);
                    }
                    dryPos += span;
                    if (dryPos == latency) dryPos = 0;
                    i += span;
                }
                if (dormant)
                {
                    for (int ch = 0; ch < channels; ++ch) chunk.copyFrom(ch, 0, delayed, ch, 0, n);
                    continue;
                }
                juce::dsp::AudioBlock<float> block(chunk);
                auto oversampled = up->processSamplesUp(block);
                if (!split.isSmoothing() && split.getCurrentValue() <= 0.0f && !bands[0].moving())
                {
                    auto& full = bands[0];
                    full.advance(*bank, dc15, dc30, dc33);
                    for (int ch = 0; ch < channels; ++ch)
                    {
                        auto* samples = oversampled.getChannelPointer((size_t) ch);
                        full.processStatic(*bank, samples, (int) oversampled.getNumSamples(),
                                           full.fullState[(size_t) ch], treble, shapeScratch.data());
                    }
                }
                else if (!split.isSmoothing() && split.getCurrentValue() >= 1.0f
                         && std::none_of(bands.begin(), bands.end(), [](const Band& band) { return band.moving(); })
                         && std::none_of(cutRamp.begin(), cutRamp.end(), [](const Ramp& ramp) { return ramp.isSmoothing(); }))
                {
                    // Split in chronological order, then process each band in
                    // a contiguous run so its transfer table stays hot.
                    std::array<float, 3> frequencies;
                    for (size_t i = 0; i < cuts.size(); ++i)
                        frequencies[i] = std::min(cutRamp[i].getCurrentValue(), (float) (rate * 0.45));
                    crossover.setCrossovers(frequencies[0], frequencies[1], frequencies[2]);
                    for (auto& band : bands)
                        band.advance(*bank, dc15, dc30, dc33);
                    const int frames = (int) oversampled.getNumSamples();
                    tick = (tick + frames) % 32;
                    for (int ch = 0; ch < channels; ++ch)
                    {
                        auto* samples = oversampled.getChannelPointer((size_t) ch);
                        for (int i = 0; i < frames; ++i)
                        {
                            std::array<float, 4> parts;
                            crossover.processSample(ch, samples[i], parts);
                            for (size_t b = 0; b < parts.size(); ++b)
                                bandScratch.setSample((int) b, i, parts[b]);
                        }
                        juce::FloatVectorOperations::clear(samples, frames);
                        for (size_t b = 0; b < bands.size(); ++b)
                        {
                            auto& band = bands[b];
                            auto& history = band.splitState[(size_t) ch];
                            if (band.wet <= 0.0f) { history = {}; continue; }
                            auto* data = bandScratch.getWritePointer((int) b);
                            band.processStatic(*bank, data, frames, history, treble, shapeScratch.data());
                            juce::FloatVectorOperations::add(samples, data, frames);
                        }
                    }
                }
                else
                {
                    for (size_t i = 0; i < oversampled.getNumSamples(); ++i)
                    {
                        const float multiband = split.getNextValue();
                        const bool needSplit = multiband > 0.0f;
                        if (tick == 0)
                        {
                            std::array<float, 3> frequencies;
                            for (size_t k = 0; k < cuts.size(); ++k)
                                frequencies[k] = std::min(cutRamp[k].skip(32), (float) (rate * 0.45));
                            crossover.setCrossovers(frequencies[0], frequencies[1], frequencies[2]);
                        }
                        tick = (tick + 1) % 32;
                        bands[0].advance(*bank, dc15, dc30, dc33);
                        if (needSplit)
                            for (size_t j = 1; j < bands.size(); ++j) bands[j].advance(*bank, dc15, dc30, dc33);
                        for (int ch = 0; ch < channels; ++ch)
                        {
                            const auto c = (size_t) ch;
                            const float x = oversampled.getSample((int) c, (int) i);
                            float delta = multiband < 1.0f
                                ? (1.0f - multiband) * bands[0].residual(*bank, x, bands[0].fullState[c], treble) : 0.0f;
                            if (needSplit)
                            {
                                std::array<float, 4> parts;
                                crossover.processSample(ch, x, parts);
                                for (size_t b = 0; b < parts.size(); ++b)
                                    delta += multiband * bands[b].residual(*bank, parts[b], bands[b].splitState[c], treble);
                            }
                            oversampled.setSample((int) c, (int) i, delta);
                        }
                    }
                }
                up->processSamplesDown(block);
                if (!shelfHasHistory && !wetRamp.isSmoothing() && juce::exactlyEqual(wetRamp.getCurrentValue(), 1.0f))
                {
                    for (int ch = 0; ch < channels; ++ch)
                        juce::FloatVectorOperations::add(chunk.getWritePointer(ch), delayed.getReadPointer(ch), n);
                    continue;
                }
                for (int i = 0; i < n; ++i)
                {
                    const float wet = wetRamp.getNextValue();
                    shelf.advance();
                    for (int ch = 0; ch < channels; ++ch)
                        chunk.setSample(ch, i, delayed.getSample(ch, i) + wet * (float) shelf.processSample(ch, chunk.getSample(ch, i)));
                }
            }
        }

        const TransferBank* bank = nullptr;
        std::array<Band, 4> bands;
        std::array<Param, 3> cuts {};
        Param route {}, shelfFrequency {}, shelfGain {};
        std::array<Ramp, 3> cutRamp;
        Ramp split, wetRamp;
        dsp::FourBandCrossover<float> crossover;
        dsp::SmoothedBiquad<double> shelf;
        std::unique_ptr<dsp::ExciterOversampling> up;
        juce::AudioBuffer<float> dryDelay, delayed, bandScratch;
        std::vector<float> shapeScratch;
        double rate = 48000, highRate = 192000;
        float dc15 {}, dc30 {}, dc33 {}, treble {}, oldShelfHz {}, oldShelfGain {};
        int latency = 0, maxBlock = 0, dryPos = 0, tick = 0;
        bool dormant = false, shelfHasHistory = false;
    };

    ExciterModule::ExciterModule() : OptionalModule("Exciter", layout()), engine(std::make_unique<Engine>(apvts)) {}
    ExciterModule::~ExciterModule() = default;

    void ExciterModule::prepareToPlay(double rate, int maxFrames)
    {
        engine->prepare(rate, maxFrames, getTotalNumInputChannels(), isBypassed());
        setLatencySamples(engine->latency);
    }

    void ExciterModule::reset() { engine->reset(isBypassed()); }
    void ExciterModule::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&) { engine->process(audio, isBypassed()); }
    juce::AudioProcessorEditor* ExciterModule::createEditor() { return new ExciterEditor(*this); }
}
