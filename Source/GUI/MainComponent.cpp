#include "MainComponent.h"
#include "Theme.h"
#include "../PluginProcessor.h"
#include <BinaryData.h>
#include <memory>

using namespace oxygen;

namespace
{
    constexpr int defaultGuiWidth = 1100;
    constexpr int defaultGuiHeight = 1240;
    constexpr int headerHeight = 96;
    constexpr int meterTextHeight = 30;
    constexpr int headerButtonWidth = 172;
    constexpr int headerButtonGap = 8;
    constexpr int dialogTextWidth = 360;
    constexpr int dialogTextHeight = 88;

    class DialogMessageComponent final : public juce::Component
    {
    public:
        explicit DialogMessageComponent(juce::String messageText)
            : text(std::move(messageText))
        {
            setInterceptsMouseClicks(false, false);
            setSize(dialogTextWidth, dialogTextHeight);
        }

        void setText(juce::String messageText)
        {
            text = std::move(messageText);
            repaint();
        }

        void paint(juce::Graphics& g) override
        {
            juce::AttributedString attributedText;
            attributedText.append(text,
                                  oxygen::Theme::Fonts::getBody().withHeight(14.0f),
                                  oxygen::Theme::Colors::OnSurface);
            attributedText.setJustification(juce::Justification::centred);
            attributedText.setWordWrap(juce::AttributedString::WordWrap::byWord);

            juce::TextLayout layout;
            const auto contentBounds = getLocalBounds().reduced(8, 8);
            layout.createLayout(attributedText, (float) contentBounds.getWidth());

            const auto layoutHeight = (int) std::ceil(layout.getHeight());
            const auto y = contentBounds.getY()
                         + juce::jmax(0, (contentBounds.getHeight() - layoutHeight) / 2);
            layout.draw(g, juce::Rectangle<float>((float) contentBounds.getX(),
                                                  (float) y,
                                                  (float) contentBounds.getWidth(),
                                                  (float) layoutHeight));
        }

    private:
        juce::String text;
    };

    juce::String shortenForDialog(const juce::String& text, int maxLength)
    {
        if (text.length() <= maxLength)
            return text;

        const auto headLength = juce::jmax(8, maxLength / 2 - 2);
        const auto tailLength = juce::jmax(8, maxLength - headLength - 3);
        return text.substring(0, headLength) + "..." + text.substring(text.length() - tailLength);
    }

    class AssistantDialog final : public juce::AlertWindow
    {
    public:
        AssistantDialog(juce::Component* owner, const juce::String& title, const juce::String& text,
                        juce::MessageBoxIconType icon)
            : juce::AlertWindow(title, {}, icon, owner), message(text)
        {
            addCustomComponent(&message);
        }

        ~AssistantDialog() override { removeCustomComponent(0); }

        DialogMessageComponent message;
        // The modal may outlive the editor until its dismissal callback runs.
        double progress = 0.0;
    };

}

MainComponent::MainComponent(OxygenAudioProcessor& p)
    : audioProcessor(p),
      spectrumAnalyzer(p.getInputAudioBufferQueue(),
                       p.getOutputAudioBufferQueue(),
                       [&p] { return p.getSampleRate(); })
{
    // Rack
    moduleRack = std::make_unique<ModuleRack>(p);
    addAndMakeVisible(moduleRack.get());
    moduleRack->updateModuleList(); // Fix: Populate the rack on startup
    audioProcessor.setGraphChangedCallback([this]
    {
        if (moduleRack)
            moduleRack->updateModuleList();
    });
    
    // Spectrum Analyzer (Visualizer)
    addAndMakeVisible(spectrumAnalyzer);
    
    // Meters
    addAndMakeVisible(inputMeterL);
    addAndMakeVisible(inputMeterR);
    addAndMakeVisible(outputMeterL);
    addAndMakeVisible(outputMeterR);

    if (auto iconXml = juce::parseXML(juce::String::fromUTF8(BinaryData::oxygen_icon_svg,
                                                             BinaryData::oxygen_icon_svgSize)))
    {
        iconDrawable = juce::Drawable::createFromSVG(*iconXml);
    }

    if (auto referenceIconXml = juce::parseXML(juce::String::fromUTF8(BinaryData::reference_icon_svg,
                                                                      BinaryData::reference_icon_svgSize)))
    {
        referenceIconDrawable = juce::Drawable::createFromSVG(*referenceIconXml);
    }

    referenceButton = std::make_unique<juce::DrawableButton>("Reference", juce::DrawableButton::ImageAboveTextLabel);
    if (referenceIconDrawable)
        referenceButton->setImages(referenceIconDrawable.get());
    referenceButton->setButtonText("REFERENCE");
    referenceButton->onClick = [this]
    {
        startReferenceWorkflow();
    };
    addAndMakeVisible(referenceButton.get());

    // Assistant Button
    masterAssistButton = std::make_unique<juce::DrawableButton>("Master Assist", juce::DrawableButton::ImageAboveTextLabel);
    if (iconDrawable)
    {
        masterAssistButton->setImages(iconDrawable.get());
    }
    masterAssistButton->setButtonText("MASTER ASSIST");
    masterAssistButton->setColour(juce::TextButton::textColourOnId, juce::Colours::cyan);
    masterAssistButton->onClick = [this]
    {
        startAssistantListening();
    };
    addAndMakeVisible(masterAssistButton.get());
    
    // Keep the full mastering chain visible without forcing viewport scroll.
    setSize(defaultGuiWidth, defaultGuiHeight);
    startTimerHz(60);   // Smoother 60fps update
}

MainComponent::~MainComponent()
{
    cancelAssistantListening();
    stopTimer();
    audioProcessor.setGraphChangedCallback({});
}

void MainComponent::timerCallback()
{
    inputMeterL.setLevel(audioProcessor.getInputLevel(0));
    inputMeterR.setLevel(audioProcessor.getInputLevel(1));
    outputMeterL.setLevel(audioProcessor.getOutputLevel(0));
    outputMeterR.setLevel(audioProcessor.getOutputLevel(1));

    if (assistantUiState == AssistantUiState::listeningMasterAssistant
        || assistantUiState == AssistantUiState::listeningReference)
    {
        const double captured = audioProcessor.getAssistantCaptureSeconds();
        assistantListenProgress = juce::jlimit(0.0, 1.0, captured / OxygenAudioProcessor::assistantAnalysisWindowSeconds);

        if (auto* window = dynamic_cast<AssistantDialog*>(assistantListenWindow.getComponent()))
        {
            window->progress = assistantListenProgress;
            if (auto* analyse = window->getButton("Analyze now"))
                analyse->setEnabled(captured >= 0.4);
            window->repaint();
        }

        if (assistantListenProgress >= 1.0)
            completeAssistantListening();
    }
}

void MainComponent::resized()
{
    auto area = getLocalBounds();

    // Header
    auto headerArea = area.removeFromTop(headerHeight);
    
    auto buttonGroupArea = headerArea.removeFromRight((headerButtonWidth * 2) + headerButtonGap + 12).reduced(6, 10);
    buttonGroupArea.removeFromLeft(4);

    if (referenceButton.get() != nullptr)
    {
        auto referenceArea = buttonGroupArea.removeFromLeft(headerButtonWidth);
        referenceButton->setBounds(referenceArea);
    }

    buttonGroupArea.removeFromLeft(headerButtonGap);

    if (masterAssistButton.get() != nullptr)
    {
        auto masterArea = buttonGroupArea.removeFromLeft(headerButtonWidth);
        masterAssistButton->setBounds(masterArea);
    }
    
    // Spectrum Analyzer (Top 120px - Slightly more compact)
    auto visualizerArea = area.removeFromTop(120).reduced(10, 5);
    spectrumAnalyzer.setBounds(visualizerArea);
    
    // Meters Sidebar (Left/Right) - Adjusted to fit new layout
    auto leftSidebar = area.removeFromLeft(70);
    auto rightSidebar = area.removeFromRight(70);
    
    // Segmented Meters (Left)
    auto leftMetersArea = leftSidebar.removeFromTop(leftSidebar.getHeight() - meterTextHeight);
    inputMeterL.setBounds(leftMetersArea.removeFromLeft(35).reduced(2, 0));
    inputMeterR.setBounds(leftMetersArea.reduced(2, 0));
    
    // Segmented Meters (Right)
    auto rightMetersArea = rightSidebar.removeFromTop(rightSidebar.getHeight() - meterTextHeight);
    outputMeterL.setBounds(rightMetersArea.removeFromLeft(35).reduced(2, 0));
    outputMeterR.setBounds(rightMetersArea.reduced(2, 0));
    
    // Module Rack (Remaining center area)
    moduleRack->setBounds(area.reduced(5));
}

void MainComponent::paint(juce::Graphics& g)
{
    // Modern Dark Gradient Background
    g.fillAll(oxygen::Theme::Colors::Background);
    
    // Subtle header separator or glow
    g.setColour(oxygen::Theme::Colors::OnSurfaceVariant.withAlpha(0.1f));
    g.drawHorizontalLine(headerHeight, 0.0f, (float) getWidth());

    drawBranding(g, getLocalBounds().removeFromTop(headerHeight).reduced(10, 5).toFloat());
    
    // Draw Grid for Visualizer (Background)
    auto visBounds = spectrumAnalyzer.getBounds().toFloat();
    if (!visBounds.isEmpty())
    {
        g.setColour(oxygen::Theme::Colors::OnSurfaceVariant.withAlpha(0.1f));
        g.drawRect(visBounds);
        
        // Frequency Lines (Logarithmic approx)
        float freqs[] = { 100.0f, 1000.0f, 10000.0f };
        for (float f : freqs)
        {
            float normX = std::log10(f / 20.0f) / std::log10(20000.0f / 20.0f);
            if (normX >= 0.0f && normX <= 1.0f)
                g.drawVerticalLine((int)(visBounds.getX() + normX * visBounds.getWidth()), visBounds.getY(), visBounds.getBottom());
        }
        
        // dB Lines
        float dbs[] = { -6.0f, -12.0f, -24.0f };
        for (float db : dbs)
        {
            // Assuming simplified linear mapping for now or map to analyzer range
             float normY = std::abs(db) / 60.0f; // Approx range 0 to -60
             if (normY <= 1.0f)
                 g.drawHorizontalLine((int)(visBounds.getY() + normY * visBounds.getHeight()), visBounds.getX(), visBounds.getRight());
        }
    }

    // Draw Meter Text Values
    drawStereoMeterValue(g,
                         audioProcessor.getInputLevel(0),
                         audioProcessor.getInputLevel(1),
                         { inputMeterL.getX(),
                           inputMeterL.getBottom() + 4,
                           inputMeterR.getRight() - inputMeterL.getX(),
                           meterTextHeight - 4 });
    drawStereoMeterValue(g,
                         audioProcessor.getOutputLevel(0),
                         audioProcessor.getOutputLevel(1),
                         { outputMeterL.getX(),
                           outputMeterL.getBottom() + 4,
                           outputMeterR.getRight() - outputMeterL.getX(),
                           meterTextHeight - 4 });
}

void MainComponent::drawStereoMeterValue(juce::Graphics& g,
                                         float leftLevel,
                                         float rightLevel,
                                         juce::Rectangle<int> bounds)
{
    g.setColour(oxygen::Theme::Colors::OnSurfaceVariant);
    g.setFont(oxygen::Theme::Fonts::getBody().withHeight(10.0f));

    auto topLine = bounds.removeFromTop(bounds.getHeight() / 2);
    g.drawText("L " + formatLevelText(leftLevel), topLine, juce::Justification::centred, false);
    g.drawText("R " + formatLevelText(rightLevel), bounds, juce::Justification::centred, false);
}

juce::String MainComponent::formatLevelText(float level) const
{
    const float db = juce::Decibels::gainToDecibels(level);
    return (db < -60.0f) ? "-inf" : juce::String(db, 1) + " dB";
}

void MainComponent::startAssistantListening()
{
    if (assistantUiState != AssistantUiState::idle)
        return;

    beginListeningSession(AssistantUiState::listeningMasterAssistant,
                          "LISTENING...",
                          "Master Assistant Listening",
                          "Play a representative section of your mix. Analyze now uses the audio captured so far.");
}

void MainComponent::startReferenceWorkflow()
{
    if (assistantUiState != AssistantUiState::idle)
        return;

    assistantUiState = AssistantUiState::choosingReference;
    setAssistantButtonsEnabled(false);
    const auto generation = ++assistantUiGeneration;
    referenceFileChooser = std::make_unique<juce::FileChooser>("Choose a reference audio file",
                                                               juce::File(), "*.wav;*.flac");
    juce::Component::SafePointer<MainComponent> safe(this);
    referenceFileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe, generation](const juce::FileChooser& chooser)
        {
            if (safe == nullptr || safe->assistantUiGeneration != generation) return;
            const auto file = chooser.getResult();
            safe->referenceFileChooser.reset();
            safe->assistantUiState = AssistantUiState::idle;
            safe->setAssistantButtonsEnabled(true);
            if (file != juce::File()) safe->startReferenceListening(file);
        });
}

void MainComponent::startReferenceListening(const juce::File& file)
{
    if (assistantUiState != AssistantUiState::idle) return;
    const auto generation = ++assistantUiGeneration;
    assistantUiState = AssistantUiState::loadingReference;
    setAssistantButtonsEnabled(false);
    referenceButton->setButtonText("LOADING...");
    auto* window = new AssistantDialog(this, "Reference Match", "Finding a representative excerpt in the reference...",
                                       juce::AlertWindow::NoIcon);
    window->progress = -1.0;
    window->addProgressBarComponent(window->progress);
    showProgressWindow(window, 234);
    juce::Component::SafePointer<MainComponent> safe(this);
    audioProcessor.loadReferenceAudioFileAsync(file, [safe, generation](bool success, juce::String error)
    {
        if (safe == nullptr || safe->assistantUiGeneration != generation) return;
        if (!success)
        {
            safe->cancelAssistantListening();
            juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::WarningIcon, "Reference Match", error);
            return;
        }
        safe->beginListeningSession(AssistantUiState::listeningReference, "LISTENING...", "Reference Listening",
            "Play a representative section of your mix. Analyze now uses the audio captured so far.");
    });
}

void MainComponent::cancelAssistantListening()
{
    ++assistantUiGeneration;
    audioProcessor.cancelAssistantAnalysis();
    if (auto* window = assistantApplyWindow.getComponent())
        window->exitModalState(0);
    assistantApplyWindow = nullptr;
    assistantUiState = AssistantUiState::idle;
    assistantListenProgress = 0.0;
    setAssistantButtonsEnabled(true);
    if (masterAssistButton != nullptr)
        masterAssistButton->setButtonText("MASTER ASSIST");
    if (referenceButton != nullptr)
        referenceButton->setButtonText("REFERENCE");
    pendingAssistantParameters.reset();
    pendingAssistantWindowTitle.clear();
    audioProcessor.clearLoadedReferenceAudio();

    closeAssistantListenWindow();
}

void MainComponent::completeAssistantListening()
{
    if (assistantUiState != AssistantUiState::listeningMasterAssistant
        && assistantUiState != AssistantUiState::listeningReference)
        return;

    const auto completedState = assistantUiState;
    if (!audioProcessor.hasAssistantCapturedSignal())
    {
        cancelAssistantListening();
        juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::WarningIcon,
                                               completedState == AssistantUiState::listeningReference
                                                   ? "Reference Match"
                                                   : "Master Assistant",
                                               "No audio signal was detected.\n"
                                               "Play the loudest section of your mix and try again.");
        if (completedState == AssistantUiState::listeningReference)
            audioProcessor.clearLoadedReferenceAudio();
        return;
    }

    oxygen::AssistantContext context;
    if (auto* window = assistantListenWindow.getComponent())
    {
        if (auto* target = window->getComboBoxComponent("targetLufs"))
        {
            if (target->getSelectedItemIndex() > 0)
                context.targetLufs = target->getText().getFloatValue();
            target->setEnabled(false);
        }
        if (auto* amount = window->getComboBoxComponent("intensity"))
        {
            context.intensity = amount->getText().getFloatValue() * 0.01f;
            amount->setEnabled(false);
        }
        if (auto* colour = window->getComboBoxComponent("suggestInsert"))
        {
            context.suggestInsert = colour->getSelectedId() == 1;
            colour->setEnabled(false);
        }
        if (auto* style = window->getComboBoxComponent("masterStyle"))
        {
            // The first entry maps to Balanced, which enables auto detection.
            context.direction = static_cast<oxygen::ArtisticDirection>(style->getSelectedItemIndex());
            style->setEnabled(false);
        }
        if (auto* amount = window->getComboBoxComponent("referenceEqAmount"))
        {
            context.referenceEqAmount = 0.01f * amount->getText().getFloatValue();
            amount->setEnabled(false);
        }
        if (auto* smoothing = window->getComboBoxComponent("referenceSmoothing"))
        {
            context.referenceSmoothingOctaves = smoothing->getText().getFloatValue();
            smoothing->setEnabled(false);
        }
    }
    assistantUiState = AssistantUiState::analysing;
    assistantListenProgress = -1.0; // Indeterminate while the captured audio is analysed.
    if (auto* window = dynamic_cast<AssistantDialog*>(assistantListenWindow.getComponent()))
    {
        if (auto* analyse = window->getButton("Analyze now"))
            analyse->setEnabled(false);
        window->progress = assistantListenProgress;
        window->message.setText("Listening complete.\nAnalyzing audio and preparing your master...\nPlease wait for the Apply confirmation.");
        window->repaint();
    }
    setAssistantButtonsEnabled(false);
    if (masterAssistButton != nullptr)
        masterAssistButton->setButtonText(completedState == AssistantUiState::listeningMasterAssistant
                                             ? "ANALYSING..." : "MASTER ASSIST");
    if (referenceButton != nullptr)
        referenceButton->setButtonText(completedState == AssistantUiState::listeningReference
                                          ? "ANALYSING..." : "REFERENCE");
    const bool reference = completedState == AssistantUiState::listeningReference;
    const auto referenceName = audioProcessor.getLoadedReferenceName();
    juce::Component::SafePointer<MainComponent> safeThis(this);
    const auto generation = assistantUiGeneration;
    audioProcessor.createAssistantSuggestionAsync(reference,
        [safeThis, reference, referenceName, generation](bool success, oxygen::MasteringParameters suggestion, juce::String error)
        {
            if (safeThis == nullptr || safeThis->assistantUiGeneration != generation
                || safeThis->assistantUiState != AssistantUiState::analysing)
                return;
            safeThis->closeAssistantListenWindow();
            safeThis->assistantUiState = AssistantUiState::awaitingConfirmation;
            if (safeThis->masterAssistButton != nullptr)
                safeThis->masterAssistButton->setButtonText("MASTER ASSIST");
            if (safeThis->referenceButton != nullptr)
                safeThis->referenceButton->setButtonText("REFERENCE");
            const juce::String title = reference ? "Reference Match" : "Master Assistant";
            if (!success)
            {
                safeThis->assistantUiState = AssistantUiState::idle;
                safeThis->setAssistantButtonsEnabled(true);
                juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::WarningIcon, title,
                    error.isNotEmpty() ? error : "Unable to build the mastering suggestion.\nTry listening again with a stronger signal.");
                if (reference) safeThis->audioProcessor.clearLoadedReferenceAudio();
                return;
            }
            safeThis->pendingAssistantParameters = suggestion;
            safeThis->pendingAssistantWindowTitle = title;
            juce::String message = reference ? "Apply matched settings from \"" + shortenForDialog(referenceName, 28) + "\"?"
                                             : "Apply the recommended mastering settings?";
            if (suggestion.profile.isNotEmpty())
                message += "\nProfile " + suggestion.profile;
            if (suggestion.insertName.isNotEmpty())
                message += "  +  " + suggestion.insertName;
            if (suggestion.previewLufs)
                message += "\nTarget " + juce::String(suggestion.targetLufs, 1) + " LUFS. Rack preview "
                        + juce::String(*suggestion.previewLufs, 1) + " LUFS.";
            if (suggestion.previewTruePeakDb)
                message += " Peak " + juce::String(*suggestion.previewTruePeakDb, 1) + " dBTP.";
            safeThis->showAssistantApplyConfirmation(title, message);
        }, context);
}

void MainComponent::showAssistantApplyConfirmation(const juce::String& windowTitle,
                                                   const juce::String& messageText)
{
    if (!pendingAssistantParameters.has_value())
        return;

    auto* confirmationWindow = new AssistantDialog(this, windowTitle, messageText, juce::AlertWindow::QuestionIcon);
    confirmationWindow->addButton("Apply", 1);
    confirmationWindow->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    confirmationWindow->setAlwaysOnTop(true);
    confirmationWindow->centreAroundComponent(this, 450, 220);

    juce::Component::SafePointer<MainComponent> safeThis(this);
    assistantApplyWindow = confirmationWindow;
    const auto generation = assistantUiGeneration;
    confirmationWindow->enterModalState(true,
                                        juce::ModalCallbackFunction::create([safeThis, generation](int result)
                                        {
                                            if (safeThis == nullptr || safeThis->assistantUiGeneration != generation)
                                                return;

                                            safeThis->assistantApplyWindow = nullptr;
                                            safeThis->assistantUiState = AssistantUiState::idle;
                                            safeThis->setAssistantButtonsEnabled(true);

                                            if (result == 1 && safeThis->pendingAssistantParameters.has_value())
                                            {
                                                if (!safeThis->audioProcessor.applyMasterAssistantSuggestion(*safeThis->pendingAssistantParameters))
                                                {
                                                    juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::WarningIcon,
                                                                                           safeThis->pendingAssistantWindowTitle,
                                                                                           "The rack changed after this preview.\n"
                                                                                           "Run the analysis again to update the suggestion.");
                                                }
                                            }

                                            safeThis->audioProcessor.clearLoadedReferenceAudio();
                                            safeThis->pendingAssistantParameters.reset();
                                            safeThis->pendingAssistantWindowTitle.clear();
                                        }),
                                        true);
}

void MainComponent::setAssistantButtonsEnabled(bool shouldEnable)
{
    if (masterAssistButton != nullptr)
        masterAssistButton->setEnabled(shouldEnable);

    if (referenceButton != nullptr)
        referenceButton->setEnabled(shouldEnable);
}

void MainComponent::beginListeningSession(AssistantUiState state,
                                          const juce::String& activeButtonText,
                                          const juce::String& windowTitle,
                                          const juce::String& windowMessage)
{
    closeAssistantListenWindow();

    ++assistantUiGeneration;
    audioProcessor.resetAssistantAnalysisCapture();
    assistantUiState = state;
    assistantListenProgress = 0.0;

    if (masterAssistButton != nullptr)
        masterAssistButton->setButtonText(state == AssistantUiState::listeningMasterAssistant
                                              ? activeButtonText
                                              : "MASTER ASSIST");
    if (referenceButton != nullptr)
        referenceButton->setButtonText(state == AssistantUiState::listeningReference
                                           ? activeButtonText
                                           : "REFERENCE");
    setAssistantButtonsEnabled(false);

    auto* listenWindow = new AssistantDialog(this, windowTitle, windowMessage, juce::AlertWindow::NoIcon);
    if (state == AssistantUiState::listeningReference)
    {
        listenWindow->addComboBox("referenceEqAmount", { "0%", "25%", "50%", "75%", "100%" }, "Reference EQ amount");
        listenWindow->getComboBoxComponent("referenceEqAmount")->setSelectedId(5);
        listenWindow->addComboBox("referenceSmoothing", { "0", "0.5", "1", "2" }, "Additional EQ smoothing (octaves)");
    }
    else
    {
        listenWindow->addComboBox("targetLufs", { "Automatic", "-9", "-12", "-14", "-16", "-18", "-23" },
                                  "Target loudness (LUFS)");
        listenWindow->addComboBox("masterStyle", { "Automatic", "Transparent", "Warm", "Punchy", "Wide", "Aggressive" },
                                  "Mastering style");
        listenWindow->addComboBox("suggestInsert", { "Suggest a colour module", "Keep current chain" },
                                  "Factory rack");
    }
    listenWindow->addComboBox("intensity", { "0%", "25%", "50%", "75%", "100%", "125%", "150%" },
                              "Tone, dynamics and stereo intensity");
    listenWindow->getComboBoxComponent("intensity")->setSelectedId(5);
    listenWindow->addProgressBarComponent(listenWindow->progress);
    listenWindow->addButton("Analyze now", 2, juce::KeyPress(juce::KeyPress::returnKey));
    auto* analyse = listenWindow->getButton("Analyze now");
    analyse->setEnabled(false);
    analyse->onClick = [safe = juce::Component::SafePointer<MainComponent>(this)]
    {
        if (safe != nullptr) safe->completeAssistantListening();
    };
    showProgressWindow(listenWindow, state == AssistantUiState::listeningReference ? 420 : 475);
}

void MainComponent::showProgressWindow(juce::AlertWindow* listenWindow, int height)
{
    listenWindow->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    listenWindow->setAlwaysOnTop(true);
    listenWindow->centreAroundComponent(this, 460, height);

    juce::Component::SafePointer<MainComponent> safeThis(this);
    const auto generation = assistantUiGeneration;
    listenWindow->enterModalState(true,
                                  juce::ModalCallbackFunction::create([safeThis, generation](int result)
                                  {
                                      if (safeThis == nullptr || safeThis->assistantUiGeneration != generation)
                                          return;

                                      if (safeThis->assistantUiState != AssistantUiState::idle && result == 0)
                                          safeThis->cancelAssistantListening();
                                  }),
                                  true);
    assistantListenWindow = listenWindow;
}

void MainComponent::closeAssistantListenWindow()
{
    auto* listenWindow = assistantListenWindow.getComponent();
    assistantListenWindow = nullptr;

    if (listenWindow == nullptr)
        return;

    if (listenWindow->isCurrentlyModal())
        listenWindow->exitModalState(1); // Programmatic completion is not Cancel.
    else
        delete listenWindow;
}

void MainComponent::drawBranding(juce::Graphics& g, juce::Rectangle<float> area)
{
    auto iconArea = area.removeFromLeft(70.0f).reduced(4.0f);
    auto textArea = area.reduced(4.0f, 0.0f);

    // Neon X icon with soft glow
    const auto iconStroke = juce::jmax(4.0f, iconArea.getWidth() * 0.12f);
    const auto innerStroke = juce::jmax(1.5f, iconArea.getWidth() * 0.035f);
    const auto iconBounds = iconArea.reduced(6.0f);
    const auto x1 = iconBounds.getX();
    const auto y1 = iconBounds.getY();
    const auto x2 = iconBounds.getRight();
    const auto y2 = iconBounds.getBottom();

    g.setColour(juce::Colours::magenta.withAlpha(0.18f));
    g.drawLine(x1, y1, x2, y2, iconStroke + 8.0f);
    g.drawLine(x1, y2, x2, y1, iconStroke + 8.0f);
    g.setColour(juce::Colours::cyan.withAlpha(0.24f));
    g.drawLine(x1, y1, x2, y2, iconStroke + 4.0f);
    g.drawLine(x1, y2, x2, y1, iconStroke + 4.0f);

    juce::ColourGradient iconGradient(juce::Colours::cyan, x1, y1,
                                      juce::Colours::magenta, x2, y2, false);
    g.setGradientFill(iconGradient);
    g.drawLine(x1, y1, x2, y2, iconStroke);
    g.drawLine(x1, y2, x2, y1, iconStroke);

    g.setColour(juce::Colours::cyan.withAlpha(0.5f));
    g.drawLine(iconBounds.getCentreX(), iconBounds.getY(), iconBounds.getCentreX(), iconBounds.getY() + iconBounds.getHeight() * 0.24f, innerStroke);
    g.drawLine(iconBounds.getCentreX(), iconBounds.getBottom() - iconBounds.getHeight() * 0.24f, iconBounds.getCentreX(), iconBounds.getBottom(), innerStroke);
    g.drawLine(iconBounds.getX(), iconBounds.getCentreY(), iconBounds.getX() + iconBounds.getWidth() * 0.24f, iconBounds.getCentreY(), innerStroke);
    g.drawLine(iconBounds.getRight() - iconBounds.getWidth() * 0.24f, iconBounds.getCentreY(), iconBounds.getRight(), iconBounds.getCentreY(), innerStroke);

    // Main title as path so the glow survives JUCE rendering regardless of SVG support
    auto titleFont = oxygen::Theme::Fonts::getHeading().withHeight(area.getHeight() * 0.78f);
    auto titleBaseline = textArea.getY() + textArea.getHeight() * 0.72f;

    juce::GlyphArrangement titleGlyphs;
    titleGlyphs.addLineOfText(titleFont, "oXygen", textArea.getX(), titleBaseline);
    juce::Path titlePath;
    titleGlyphs.createPath(titlePath);

    g.setColour(juce::Colours::magenta.withAlpha(0.18f));
    g.strokePath(titlePath, juce::PathStrokeType(14.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour(juce::Colours::cyan.withAlpha(0.24f));
    g.strokePath(titlePath, juce::PathStrokeType(8.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour(juce::Colours::white.withAlpha(0.18f));
    g.strokePath(titlePath, juce::PathStrokeType(3.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    juce::ColourGradient titleGradient(juce::Colours::white, textArea.getX(), textArea.getY(),
                                       juce::Colours::cyan, textArea.getX() + textArea.getWidth() * 0.35f, titleBaseline, false);
    titleGradient.addColour(0.52, juce::Colours::magenta);
    titleGradient.addColour(1.0, juce::Colours::white);
    g.setGradientFill(titleGradient);
    g.fillPath(titlePath);

    auto subtitleFont = oxygen::Theme::Fonts::getBody().withHeight(area.getHeight() * 0.28f);
    auto subtitleBaseline = textArea.getBottom() - area.getHeight() * 0.02f;
    juce::GlyphArrangement subtitleGlyphs;
    subtitleGlyphs.addLineOfText(subtitleFont, "MASTERING SUITE", textArea.getX() + 4.0f, subtitleBaseline);
    juce::Path subtitlePath;
    subtitleGlyphs.createPath(subtitlePath);

    g.setColour(juce::Colours::cyan.withAlpha(0.16f));
    g.strokePath(subtitlePath, juce::PathStrokeType(6.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour(juce::Colours::white.withAlpha(0.86f));
    g.fillPath(subtitlePath);
}
