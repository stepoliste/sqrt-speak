#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "lpc_engine.h"
#include <vector>

// SQRT speak: audio effect with MIDI input. Stereo or mono in, the codec runs in mono and the
// result goes to every output channel.
class SqrtSpeakProcessor : public juce::AudioProcessor
{
public:
    SqrtSpeakProcessor();

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "SQRT speak"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override;
    int getCurrentProgram() override { return program; }
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void* data, int size) override;

    bool readDisplay (speak::Display& d) const { return engine.readDisplay (d); }
    double codecRate() const { return engine.codecRate(); }
    float paramValue (const char* id) const { return apvts.getRawParameterValue (id)->load(); }
    bool midiNotesHeld() const { return notesHeld.load() > 0; }

    static juce::StringArray programNames();
    juce::AudioProcessorValueTreeState apvts;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    speak::Params readParams() const;

    speak::Engine engine;
    std::vector<float> mono;
    int program = 0;
    std::atomic<int> notesHeld { 0 };
    bool heldNotes[128] {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SqrtSpeakProcessor)
};
