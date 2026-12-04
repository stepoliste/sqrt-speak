#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "RetroWidgets.h"
#include <memory>
#include <vector>

// The "TALK" display: a scrolling 1-bit dithered spectrogram of the LPC envelopes the codec
// plays (left) and the current envelope as a profile on the same frequency axis (right).
class FormantView : public juce::Component
{
public:
    explicit FormantView (SqrtSpeakProcessor& p) : proc (p) { setOpaque (true); }
    void paint (juce::Graphics&) override;
    void resized() override;
    void tick();   // ~30 times a second, from the editor's timer

    static constexpr int infoHeight = 16;

private:
    void pushColumn (const speak::Display& d);
    juce::Rectangle<int> specArea() const;
    juce::Rectangle<int> profileArea() const;

    SqrtSpeakProcessor& proc;
    juce::Image spec;
    speak::Display last {};
    bool haveFrame = false;
    double shownRate = 0.0;
    float peakDb = -40.0f;
    std::vector<float> profile;   // 0..1 per row, bottom row = 0 Hz
    juce::String info;
};

class SqrtSpeakEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit SqrtSpeakEditor (SqrtSpeakProcessor&);
    ~SqrtSpeakEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int designWidth = 960;
    static constexpr int designHeight = 488;

private:
    struct Content : public juce::Component
    {
        explicit Content (SqrtSpeakEditor& e) : owner (e) {}
        void paint (juce::Graphics&) override;
        SqrtSpeakEditor& owner;
    };
    struct Item
    {
        juce::Component* comp = nullptr;
        float units = 1.0f;
        bool choice = false;
    };
    struct PanelRow
    {
        Panel* panel;
        std::vector<Item> items;
    };

    void timerCallback() override;
    void layoutRow (std::vector<PanelRow>& row, int y, int height);

    template <typename T, typename... Args>
    T& make (Args&&... args);
    ValueBox& knob (const char* id, const char* label);
    ChoiceBox& choice (const char* id, const char* label);
    juce::RangedAudioParameter& param (const char* id);

    SqrtSpeakProcessor& proc;
    retro::LookAndFeel lookAndFeel;
    Content content { *this };
    std::vector<std::unique_ptr<juce::Component>> owned;
    std::unique_ptr<juce::TooltipWindow> tooltips;

    Panel* talkPanel = nullptr;
    Panel* freezePanel = nullptr;
    FormantView* view = nullptr;
    ChoiceBox* programBox = nullptr;
    ValueBox* rateBox = nullptr;
    ValueBox* bendBox = nullptr;
    std::vector<PanelRow> row1, row2;
    juce::String status;
    int shownProgram = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SqrtSpeakEditor)
};
