#include "ModuleRack.h"
#include "../PluginProcessor.h"
#include "../MasteringModule.h"
#include "../Modules/OptionalModule.h"
#include "ModuleWrapper.h"

using namespace oxygen;

ModuleRack::ModuleRack(OxygenAudioProcessor& p) : audioProcessor(p)
{
    contentComponent = std::make_unique<juce::Component>();
    setViewedComponent(contentComponent.get(), false);

    // Show the vertical scrollbar only when the rack is taller than the viewport.
    setScrollBarsShown(true, false);
    addModule.setComponentID("optionalModuleMenu");
    addModule.setTextWhenNothingSelected("Add processor...");
    addModule.setTooltip("Insert a mastering processor before the output stages");
    addModule.onChange = [this]
    {
        if (addModule.getSelectedId() != 0 && audioProcessor.insertModule(addModule.getText()))
            insertedName = addModule.getText();
    };
}

ModuleRack::~ModuleRack()
{
}

void ModuleRack::updateModuleList()
{
    moduleWrappers.clear();
    contentComponent->removeAllChildren();
    
    addModule.clear(juce::dontSendNotification);
    const auto available = audioProcessor.getAvailableModules();
    addModule.addItemList(available, 1);
    addModule.setEnabled(!available.isEmpty());
    contentComponent->addAndMakeVisible(addModule);

    oxygen::ModuleWrapper* inserted = nullptr;
    const auto& nodes = audioProcessor.getModuleNodes();
    
    for (int i = 0; i < (int)nodes.size(); ++i)
    {
        auto* node = nodes[i].get();
        if (auto* processor = node->getProcessor())
        {
            auto name = processor->getName();
            juce::RangedAudioParameter* bypassParam = nullptr;
            
            if (auto* mm = dynamic_cast<oxygen::MasteringModule*>(processor))
                bypassParam = mm->getBypassParameter();
            
            if (processor->hasEditor())
            {
                auto* wrapper = new oxygen::ModuleWrapper(name,
                                                          std::unique_ptr<juce::AudioProcessorEditor>(processor->createEditor()),
                                                          bypassParam,
                                                          processor);
                if (name == insertedName)
                    inserted = wrapper;
                moduleWrappers.add(wrapper);
                contentComponent->addAndMakeVisible(wrapper);
                
                wrapper->onHeightChanged = [this] { resized(); };
                
                // Use a copy of i to avoid scope issues in lambda
                if (dynamic_cast<OptionalModule*>(processor) != nullptr)
                    wrapper->onRemove = [this, name] { audioProcessor.removeModule(name); };
                wrapper->onMoveUp   = [this, i] { audioProcessor.moveModuleUp(i); };
                wrapper->onMoveDown = [this, i] { audioProcessor.moveModuleDown(i); };
            }
        }
    }
    
    resized();
    if (inserted != nullptr)
        setViewPosition(0, inserted->getY());
    insertedName.clear();
}

void ModuleRack::resized()
{
    juce::Viewport::resized();

    constexpr int selectorHeight = 32;
    int contentHeight = selectorHeight + 5;
    for (auto* wrapper : moduleWrappers)
        contentHeight += wrapper->getHeight() + 5;

    const bool needsVerticalScroll = contentHeight > getMaximumVisibleHeight();
    const int contentWidth = juce::jmax(1, getWidth() - (needsVerticalScroll ? getScrollBarThickness() : 0));
    addModule.setBounds(0, 0, juce::jmin(260, contentWidth), selectorHeight);
    int y = selectorHeight + 5;
    for (auto* wrapper : moduleWrappers)
    {
        wrapper->setBounds(0, y, contentWidth, wrapper->getHeight());
        y += wrapper->getHeight() + 5;
    }
    contentComponent->setSize(contentWidth, juce::jmax(getMaximumVisibleHeight(), y));
}
