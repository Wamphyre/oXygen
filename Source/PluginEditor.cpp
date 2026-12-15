#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
    juce::Rectangle<int> getInitialEditorBounds(juce::Component& editor, int preferredWidth, int preferredHeight)
    {
        if (auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(editor.getScreenBounds()))
        {
            const auto availableArea = display->userArea.reduced(40, 40);
            return { juce::jmax(1, juce::jmin(preferredWidth, availableArea.getWidth())),
                     juce::jmax(1, juce::jmin(preferredHeight, availableArea.getHeight())) };
        }

        return { preferredWidth, preferredHeight };
    }
}

//==============================================================================
OxygenAudioProcessorEditor::OxygenAudioProcessorEditor (OxygenAudioProcessor& p)
    : AudioProcessorEditor (&p), audioProcessor (p), mainComponent(p),
      preferredWidth(mainComponent.getWidth()), preferredHeight(mainComponent.getHeight())
{
    addAndMakeVisible(viewport);
    viewport.setViewedComponent(&canvas, false);
    canvas.addAndMakeVisible(mainComponent);
    mainComponent.addAndMakeVisible(scaleMenu);
    scaleMenu.setComponentID("uiScale");
    scaleMenu.setTooltip("Interface scale");
    for (int percent = 100; percent <= 200; percent += 25)
        scaleMenu.addItem("UI " + juce::String(percent) + "%", percent);
    scaleMenu.onChange = [this]
    {
        const int percent = scaleMenu.getSelectedId();
        audioProcessor.uiScalePercent.store(percent);
        applyScale(percent);
        audioProcessor.updateHostDisplay(juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged(true));
    };

    setResizable(true, false);
    const auto minimum = getInitialEditorBounds(*this, 900, 600);
    setResizeLimits(minimum.getWidth(), minimum.getHeight(), preferredWidth * 2, preferredHeight * 2);
    applyScale(audioProcessor.uiScalePercent.load());
    startTimerHz(5);
}

OxygenAudioProcessorEditor::~OxygenAudioProcessorEditor()
{
    stopTimer();
    viewport.setViewedComponent(nullptr, false);
}

void OxygenAudioProcessorEditor::timerCallback()
{
    // A host can recall state on a worker while the editor is open.
    const auto percent = audioProcessor.uiScalePercent.load();
    if (percent != scaleMenu.getSelectedId())
        applyScale(percent);
}

void OxygenAudioProcessorEditor::applyScale(int percent)
{
    scaleMenu.setSelectedId(percent, juce::dontSendNotification);
    const auto bounds = getInitialEditorBounds(*this, preferredWidth * percent / 100,
                                               preferredHeight * percent / 100);
    setSize(bounds.getWidth(), bounds.getHeight());
    resized();
    viewport.setViewPosition(0, 0);
}

void OxygenAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(getLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId));
}

void OxygenAudioProcessorEditor::resized()
{
    viewport.setBounds(getLocalBounds());
    const float scale = juce::jmax(1.0f, (float) scaleMenu.getSelectedId() / 100.0f);
    // Keep controls usable when the host refuses the requested window size.
    // The rack already scrolls vertically, so let its height adapt first.
    const int minWidth = juce::roundToInt(900.0f * scale);
    const int minHeight = juce::roundToInt(480.0f * scale);
    const int bar = viewport.getScrollBarThickness();
    bool horizontal = getWidth() < minWidth;
    const bool vertical = getHeight() - (horizontal ? bar : 0) < minHeight;
    const int width = juce::jmax(minWidth, getWidth() - (vertical ? bar : 0));
    horizontal = width > getWidth() - (vertical ? bar : 0);
    const int height = juce::jmax(minHeight, getHeight() - (horizontal ? bar : 0));
    canvas.setSize(width, height);
    mainComponent.setTransform(juce::AffineTransform::scale(scale));
    mainComponent.setSize((int) std::ceil((float) width / scale), (int) std::ceil((float) height / scale));
    scaleMenu.setBounds(mainComponent.getWidth() - 506, 32, 126, 32);
}
