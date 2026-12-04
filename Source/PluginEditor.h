#pragma once
#include "PluginProcessor.h"
#include "../Common/WollerLook.h"

class TileStrip : public juce::Component
{
public:
    std::function<void (uint64_t)> onSelect;
    void setData (const std::vector<woller::ModuleView>& m, uint64_t sel) { mods = m; selected = sel; repaint(); }
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
private:
    std::vector<woller::ModuleView> mods;
    uint64_t selected = 0;
    std::vector<juce::Rectangle<float>> rects;
    void layout();
};

// Bars across, auto sections on top, red spots below. Drag a boundary to move it;
// right-click a section to rename, split, merge or lock it.
class ArrangementStrip : public juce::Component, public juce::SettableTooltipClient
{
public:
    std::function<void (int)> onRename, onMerge, onLock;
    std::function<void (int, int)> onSplit, onMove;
    void setData (const woller::UiState& u) { ui = u; repaint(); }
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    int selectedSection = -1;
private:
    woller::UiState ui;
    int dragIdx = -1, dragBar = -1;
    juce::Rectangle<float> barsArea() const;
    int nBars() const { return (int) ui.barStatus.size(); }
    float xOfBar (float bar) const;
    int barAt (float x) const;
    int sectionAt (int bar) const;
};

class SpectralGraph : public juce::Component
{
public:
    void setData (const woller::UiState& u, uint64_t sel, int view) { ui = u; selected = sel; viewMode = view; repaint(); }
    void paint (juce::Graphics&) override;
    juce::Rectangle<float> plotArea() const;
private:
    woller::UiState ui;
    uint64_t selected = 0;
    int viewMode = 1;
};

class FixList : public juce::Component, public juce::SettableTooltipClient
{
public:
    std::function<void (int, bool)> onToggle;
    void setItems (const std::vector<woller::FixItem>& it, const juce::String& emptyText);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    int preferredHeight() const { return std::max (1, (int) items.size()) * rowH + 4; }
private:
    std::vector<woller::FixItem> items;
    juce::String empty;
    static constexpr int rowH = 40;
};

class ScoreDisplay : public juce::Component, public juce::SettableTooltipClient
{
public:
    void setScore (const woller::UiState& u);
    void paint (juce::Graphics&) override;
private:
    float score = 100; bool signal = false;
};

class MixCommandEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit MixCommandEditor (MixCommandProcessor&);
    ~MixCommandEditor() override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void refreshTargetControls();

    MixCommandProcessor& proc;
    woller::Look look;
    juce::TooltipWindow tooltips { this, 400 };
    juce::ComboBox targetBox, levelsBox, barsBox;
    juce::TextButton loadRefButton { "LOAD REFERENCE" }, abButton { "A/B REF" }, monoButton { "MONO" };
    juce::Label refLabel, levelsLabel, selectedLabel, infoLabel;
    ScoreDisplay scoreDisplay;
    TileStrip tiles;
    ArrangementStrip strip;
    juce::TextButton learnButton { "LEARN TRACK" }, captureButton { "CAPTURE" };
    SpectralGraph graph;
    juce::TextButton viewPre { "PRE" }, viewPost { "POST" }, viewBoth { "BOTH" };
    juce::TextButton applySelButton { "APPLY SELECTED" }, applyBusButton { "APPLY BUS" }, undoButton { "UNDO" },
                     keepLoudButton { "KEEP LOUDNESS" }, autoButton { "AUTO BALANCE" };
    juce::Viewport fixView;
    FixList fixList;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> abAtt, monoAtt;
    std::unique_ptr<juce::FileChooser> chooser;

    woller::UiState ui;
    uint64_t selectedId = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MixCommandEditor)
};
