#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "GUI/MainComponent.h"

class OxygenAudioProcessorEditor  : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    OxygenAudioProcessorEditor (OxygenAudioProcessor&);
    ~OxygenAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    OxygenAudioProcessor& audioProcessor;
    MainComponent mainComponent;
    juce::ComboBox scaleMenu;
    juce::Component canvas;
    juce::Viewport viewport;
    int preferredWidth, preferredHeight;
    void timerCallback() override;
    void applyScale(int percent);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (OxygenAudioProcessorEditor)
};
