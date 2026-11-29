#include "MasterRebalanceModule.h"
#include "../GUI/Theme.h"
#include <algorithm>
#include <cmath>

namespace oxygen
{
    namespace
    {
        const juce::StringArray sources { "Vocal", "Bass", "Drums" };

        class RebalanceEditor final : public juce::AudioProcessorEditor
        {
        public:
            explicit RebalanceEditor(MasterRebalanceModule& module)
                : juce::AudioProcessorEditor(module),
                  sourceAttachment(*module.apvts.getParameter("Source"),
                                   [this](float value) { displaySource(juce::roundToInt(value)); }),
                  gainAttachment(module.apvts, "Gain", gain)
            {
                for (int i = 0; i < sources.size(); ++i)
                {
                    auto& button = sourceButtons[(size_t) i];
                    button.setButtonText(sources[i]);
                    button.setTitle("Rebalance " + sources[i]);
                    button.setClickingTogglesState(true);
                    button.setRadioGroupId(1);
                    button.setColour(juce::TextButton::buttonColourId, Theme::Colors::ButtonFill);
                    button.setColour(juce::TextButton::buttonOnColourId, Theme::Colors::Primary);
                    button.setColour(juce::TextButton::textColourOnId, Theme::Colors::Background);
                    button.setColour(juce::TextButton::textColourOffId, Theme::Colors::OnSurface);
                    button.onClick = [this, i] { sourceAttachment.setValueAsCompleteGesture((float) i); };
                    addAndMakeVisible(button);
                }
                gain.setTitle("Selected source gain");
                gain.setSliderStyle(juce::Slider::LinearHorizontal);
                gain.setTextBoxStyle(juce::Slider::TextBoxRight, false, 80, 26);
                gain.setTextValueSuffix(" dB");
                gain.setNumDecimalPlacesToDisplay(1);
                gain.setDoubleClickReturnValue(true, 0.0);
                gain.setColour(juce::Slider::thumbColourId, Theme::Colors::Primary);
                gain.setColour(juce::Slider::trackColourId, Theme::Colors::Primary.darker(0.4f));
                addAndMakeVisible(gain);
                sourceAttachment.sendInitialUpdate();
                setSize(560, 96);
            }

            void paint(juce::Graphics& g) override
            {
                g.setColour(Theme::Colors::OnSurfaceVariant);
                g.setFont(Theme::Fonts::getBody().withHeight(13.0f));
                g.drawText("Source", sourceLabel, juce::Justification::centredLeft);
                g.drawText("Source gain", gainLabel, juce::Justification::centredLeft);
            }

            void resized() override
            {
                auto area = getLocalBounds().reduced(16, 10);
                const int sourceWidth = juce::jmin(260, area.getWidth() / 2);
                auto targets = area.removeFromLeft(sourceWidth);
                area.removeFromLeft(18);
                sourceLabel = targets.removeFromTop(26);
                gainLabel = area.removeFromTop(26);
                targets.removeFromTop(3);
                auto buttons = targets.removeFromTop(32);
                const int width = buttons.getWidth() / 3;
                for (auto& button : sourceButtons)
                    button.setBounds(buttons.removeFromLeft(width).reduced(1, 0));
                area.removeFromTop(3);
                gain.setBounds(area.removeFromTop(32));
            }

        private:
            void displaySource(int index)
            {
                for (size_t i = 0; i < sourceButtons.size(); ++i)
                    sourceButtons[i].setToggleState((int) i == index, juce::dontSendNotification);
            }

            std::array<juce::TextButton, 3> sourceButtons;
            juce::Slider gain;
            juce::Rectangle<int> sourceLabel, gainLabel;
            juce::ParameterAttachment sourceAttachment;
            juce::AudioProcessorValueTreeState::SliderAttachment gainAttachment;
        };
    }

    struct MasterRebalanceModule::VocalAnalysis
    {
        struct Partial { size_t bin, left, right; float weight; };
        struct Note { float pitch, normalization; std::array<Partial, 14> partials; };
        struct Band { float hz, body, harmonic, widthInverse; };

        void prepare(double rate, size_t frameSize, const std::vector<float>& frequencies)
        {
            const float binHz = (float) (rate / (double) frameSize);
            panStep = (float) -std::expm1(-0.25 * (double) frameSize / (1.06 * rate));
            const auto bin = [&](float hz)
            {
                return std::min(frequencies.size() - 1, (size_t) juce::roundToInt(hz / binHz));
            };
            notes.clear();
            for (float pitch = 92.0f; pitch <= 430.0f; pitch *= 1.02930224f)
            {
                Note note { pitch, 0.0f, {} };
                float totalWeight = 0.0f;
                for (size_t j = 0; j < note.partials.size(); ++j)
                {
                    const float h = (float) (j + 1);
                    const float hz = h * pitch;
                    const float weight = juce::jlimit(0.0f, 1.0f, (hz - 150.0f) / 150.0f)
                                       * juce::jlimit(0.0f, 1.0f, (4500.0f - hz) / 1500.0f);
                    note.partials[j] = { bin(hz), bin(hz - 0.5f * pitch), bin(hz + 0.5f * pitch), weight };
                    totalWeight += weight / (1.0f + 0.035f * h);
                }
                note.normalization = std::pow(totalWeight, -0.3f);
                notes.push_back(note);
            }
            bands.resize(frequencies.size());
            weights.resize(frequencies.size());
            for (size_t k = 0; k < bands.size(); ++k)
            {
                const float hz = std::max(1.0f, frequencies[k]);
                bands[k] = { frequencies[k],
                    (float) (0.73 / ((1.0 + std::pow(230.0 / hz, 4)) * (1.0 + std::pow(hz / 1000.0, 2.5)))),
                    (float) (1.0 / ((1.0 + std::pow(115.0 / hz, 6)) * (1.0 + std::pow(hz / 6200.0, 6)))),
                    1.0f / (1.65f * binHz + 0.018f * frequencies[k]) };
            }
            bassBegin = bin(25); bassEnd = bin(180);
            presenceBegin = bin(200); presenceEnd = bin(3400);
        }

        const Note* findPitch(const std::vector<float>& mid) const
        {
            // Formant-rich vowels may have a weak fundamental. Rank candidates
            // by resolved harmonics compared with their inter-harmonic floor.
            float bestScore = 0.0f;
            const Note* best = nullptr;
            for (const auto& note : notes)
            {
                std::array<float, 14> strengths {};
                float strongest = 0.0f, score = 0.0f, support = 0.0f;
                for (size_t j = 0; j < strengths.size(); ++j)
                {
                    const auto& part = note.partials[j];
                    strengths[j] = std::max(0.0f, mid[part.bin] - 0.5f * (mid[part.left] + mid[part.right]));
                    strongest = std::max(strongest, strengths[j]);
                    const float weight = part.weight / (1.0f + 0.035f * (float) (j + 1));
                    score += weight * std::sqrt(strengths[j]);
                }
                if (strongest < 1.0e-6f)
                    continue;
                for (size_t j = 0; j < strengths.size(); ++j)
                    if (strengths[j] > 0.03f * strongest)
                        support += note.partials[j].weight;
                score *= juce::jlimit(0.0f, 1.0f, (support - 2.0f) / 3.0f) * note.normalization;
                if (score > bestScore)
                {
                    bestScore = score;
                    best = &note;
                }
            }
            return best;
        }

        void reset() { panEnergy = panMoment = 0.0f; }

        static float midSideProduct(size_t k, const std::vector<float>& l, const std::vector<float>& r)
        {
            const size_t n = 2 * k;
            return 0.25f * (l[n] * l[n] - r[n] * r[n] + l[n+1] * l[n+1] - r[n+1] * r[n+1]);
        }

        const float* analyse(const std::vector<float>& level, const std::vector<float>& mid,
                             const std::vector<float>& history, const std::vector<float>& l,
                             const std::vector<float>& r)
        {
            const Note* note = findPitch(mid);
            float coherentPartials = 0.0f, energySum = 0.0f, panSum = 0.0f;
            if (note != nullptr)
            {
                std::array<float, 10> prominence {};
                float peak = 0.0f;
                for (size_t j = 0; j < note->partials.size(); ++j)
                {
                    const auto& h = note->partials[j];
                    if (j < prominence.size())
                    {
                        prominence[j] = std::max(0.0f, mid[h.bin] - 0.5f * (mid[h.left] + mid[h.right]));
                        peak = std::max(peak, prominence[j]);
                    }
                    if (j > 0 && j < 12 && h.bin >= presenceBegin && h.bin < presenceEnd)
                    {
                        const float energy = mid[h.bin] * mid[h.bin];
                        energySum += energy;
                        panSum += juce::jlimit(-0.22f * energy, 0.22f * energy, midSideProduct(h.bin, l, r));
                    }
                }
                int pairs = 0;
                for (size_t j = 1; j < prominence.size(); ++j)
                    if (std::min(prominence[j-1], prominence[j]) > 0.20f * peak)
                        ++pairs;
                coherentPartials = juce::jlimit(0.0f, 1.0f, (float) (pairs - 1) / 3.0f);
            }
            // The lead often sits near, but not exactly at, centre. Follow the
            // slow energy-weighted pan of its partials, resisting individual hits.
            panMoment += panStep * (panSum - panMoment);
            panEnergy += panStep * (energySum - panEnergy);
            const float pan = panMoment / (panEnergy + 1.0e-9f);
            const float focus = std::copysign(juce::jlimit(0.0f, 0.18f, (std::abs(pan) - 0.04f) * 1.2f), pan);
            const auto energy = [&](size_t begin, size_t end)
            {
                float sum = 0.0f;
                for (size_t k = begin; k < end; ++k)
                    sum += mid[k] * mid[k];
                return sum;
            };
            const float presence = energy(presenceBegin, presenceEnd);
            const float low = energy(bassBegin, bassEnd);
            // Limit harmonic attribution when a strong bass note drives most of
            // the harmonic series. A quieter fundamental can still be a voice.
            const float confidence = juce::jlimit(0.25f, 1.0f, 1.20f * std::sqrt(presence / (low + presence + 1.0e-12f)));
            const float pitchConfidence = confidence + (1.0f - confidence) * coherentPartials;
            const size_t last = level.size() - 1;
            for (size_t k = 0; k <= last; ++k)
            {
                const auto& b = bands[k];
                const float inverseLevel = 1.0f / (level[k] + 1.0e-9f);
                const float nearby = 0.25f * (level[k >= 4 ? k - 4 : 0] + level[k >= 2 ? k - 2 : 0]
                                              + level[std::min(last, k + 2)] + level[std::min(last, k + 4)]);
                const float broadband = std::min(1.0f, nearby * inverseLevel);
                const float onset = juce::jlimit(0.0f, 1.0f, (level[k] - 1.35f * history[k]) * inverseLevel);
                const float transient = onset * (0.25f + 0.75f * broadband) + (1.0f - onset) * 0.10f * broadband;
                // Sloping formant prior covers centred vocal body during gaps
                // in the pitch track. Preserve lateral and percussive material.
                const float body = b.body * (0.45f + 0.55f * std::sqrt(1.0f - broadband));
                float harmonic = 0.0f;
                if (note != nullptr)
                {
                    const float distance = (b.hz - std::round(b.hz / note->pitch) * note->pitch) * b.widthInverse;
                    harmonic = pitchConfidence * b.harmonic * std::exp(-0.4f * distance * distance);
                }
                const float midPower = mid[k] * mid[k];
                // Squared magnitude of (side - focus * mid), using the cross term
                // so decorrelated and opposite-phase components remain excluded.
                const float outside = std::max(0.0f, level[k] * level[k] - midPower
                                      - 2.0f * focus * midSideProduct(k, l, r) + focus * focus * midPower);
                const float centre = midPower / (midPower + 145.0f * outside + 1.0e-12f);
                weights[k] = std::max(body, harmonic) * centre * (1.0f - 0.4f * transient);
            }
            return weights.data();
        }

        float panStep = 0.01f, panMoment = 0.0f, panEnergy = 0.0f;
        std::vector<Note> notes;
        std::vector<Band> bands;
        std::vector<float> weights;
        size_t bassBegin {}, bassEnd {}, presenceBegin {}, presenceEnd {};
    };

    MasterRebalanceModule::~MasterRebalanceModule() = default;

    void MasterRebalanceModule::prepareVocalAnalysis(double rate, size_t size, const std::vector<float>& frequencies)
    {
        vocals->prepare(rate, size, frequencies);
    }

    const float* MasterRebalanceModule::vocalWeightsForFrame(const std::vector<float>& level,
                                                             const std::vector<float>& mid,
                                                             const std::vector<float>& history,
                                                             const std::vector<float>& l, const std::vector<float>& r)
    {
        return previousSource == (int) vocal ? vocals->analyse(level, mid, history, l, r) : nullptr;
    }

    OptionalModule::Layout MasterRebalanceModule::makeLayout()
    {
        Layout layout;
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("Source", 1), "Source", sources, 0));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("Gain", 1), "Gain", juce::NormalisableRange<float>(-9.0f, 9.0f, 0.01f),
            0.0f, juce::AudioParameterFloatAttributes().withLabel("dB")));
        return layout;
    }

    MasterRebalanceModule::MasterRebalanceModule()
        : StemMixModule("Master Rebalance", makeLayout()),
          vocals(std::make_unique<VocalAnalysis>()),
          source(*apvts.getRawParameterValue("Source")),
          gainDb(*apvts.getRawParameterValue("Gain"))
    {
    }

    bool MasterRebalanceModule::updateStemGains(GainCurves& gains, const std::vector<float>&,
                                                 double, bool refreshAll)
    {
        const int selected = juce::jlimit((int) vocal, (int) drums, juce::roundToInt(source.load()));
        const float db = gainDb.load();
        if (refreshAll || previousSource != selected)
            vocals->reset();
        if (refreshAll || previousSource != selected || !juce::exactlyEqual(previousGainDb, db))
        {
            // Each WOLA frame holds a single gain per stem. Overlapping frames
            // crossfade source switches and gain automation at the output.
            for (size_t s = 0; s < gains.size(); ++s)
                if (refreshAll || (int) s == selected || (int) s == previousSource)
                    std::fill(gains[s].begin(), gains[s].end(),
                              (int) s == selected ? juce::Decibels::decibelsToGain(db) : 1.0f);
            previousSource = selected;
            previousGainDb = db;
        }
        return std::abs(db) > 1.0e-7f;
    }

    juce::AudioProcessorEditor* MasterRebalanceModule::createEditor()
    {
        return new RebalanceEditor(*this);
    }
}
