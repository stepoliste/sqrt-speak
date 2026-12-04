#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cmath>

namespace
{
using APF = juce::AudioParameterFloat;
using APC = juce::AudioParameterChoice;
using APB = juce::AudioParameterBool;

juce::AudioParameterFloatAttributes fmt (int decimals, const char* suffix = "")
{
    const juce::String sfx (suffix);
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction ([decimals, sfx] (float v, int) { return juce::String (v, decimals) + sfx; })
        .withValueFromStringFunction ([] (const juce::String& t) { return t.retainCharacters ("-0123456789.").getFloatValue(); });
}

juce::StringArray names (const char* (*fn) (int), int count)
{
    juce::StringArray s;
    for (int i = 0; i < count; ++i) s.add (fn (i));
    return s;
}

// factory programs: id -> value, everything not listed goes back to its default
struct Program
{
    const char* name;
    std::vector<std::pair<const char*, float>> values;
};

const std::vector<Program>& programs()
{
    static const std::vector<Program> list {
        { "Speak & Spell", {} },
        { "Robot monotone", { { "tracking", 0.0f }, { "pitch", -3.0f } } },
        { "Speaking toy", { { "pitch", 12.0f }, { "rate", 25.0f } } },
        { "Whisper", { { "model", 1.0f }, { "wave", 1.0f }, { "noise", 100.0f } } },
        { "Vocoder (MIDI)", { { "model", 2.0f }, { "wave", 2.0f }, { "source", 1.0f }, { "tracking", 0.0f },
                              { "detune", 14.0f }, { "noise", 15.0f }, { "rate", 150.0f } } },
        { "Talkbox (MIDI)", { { "model", 2.0f }, { "wave", 2.0f }, { "source", 1.0f }, { "tracking", 25.0f },
                              { "noise", -40.0f }, { "rate", 200.0f } } },
        { "Chip choir (MIDI)", { { "source", 1.0f }, { "tracking", 0.0f }, { "detune", 35.0f } } },
        { "Freeze loop 1/16", { { "sync", 5.0f }, { "flen", 3.0f } } },
        { "Sample & hold 1/8", { { "model", 1.0f }, { "wave", 1.0f }, { "sync", 4.0f }, { "smooth", 0.0f },
                                 { "pitch", 12.0f }, { "tracking", 50.0f } } },
        { "Drone talk (MIDI)", { { "model", 2.0f }, { "wave", 1.0f }, { "source", 1.0f }, { "tracking", 30.0f },
                                 { "detune", 40.0f }, { "noise", -60.0f }, { "rate", 20.0f }, { "flen", 6.0f } } },
    };
    return list;
}
} // namespace

juce::AudioProcessorValueTreeState::ParameterLayout SqrtSpeakProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout l;
    auto id = [] (const char* s) { return juce::ParameterID { s, 1 }; };

    l.add (std::make_unique<APC> (id ("model"), "Model", juce::StringArray { "Speak&Spell", "LPC-10", "Hi-Fi" }, 0));
    l.add (std::make_unique<APC> (id ("wave"), "Wave", juce::StringArray { "Chirp", "Pulse", "Saw" }, 0));
    l.add (std::make_unique<APF> (id ("noise"), "Noise", juce::NormalisableRange<float> (-100.0f, 100.0f, 0.1f), 0.0f, fmt (0, "%")));

    l.add (std::make_unique<APC> (id ("source"), "Pitch source", juce::StringArray { "Track", "MIDI" }, 0));
    l.add (std::make_unique<APF> (id ("pitch"), "Pitch", juce::NormalisableRange<float> (-24.0f, 24.0f, 0.01f), 0.0f, fmt (2, " st")));
    l.add (std::make_unique<APF> (id ("tracking"), "Tracking", juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 100.0f, fmt (0, "%")));
    l.add (std::make_unique<APF> (id ("detune"), "Detune", juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 0.0f, fmt (1, " ct")));
    l.add (std::make_unique<APF> (id ("bend"), "Bend range", juce::NormalisableRange<float> (0.0f, 24.0f, 1.0f), 2.0f, fmt (0, " st")));

    juce::NormalisableRange<float> rateRange (1.0f, 250.0f, 0.01f);
    rateRange.setSkewForCentre (30.0f);
    l.add (std::make_unique<APF> (id ("rate"), "Rate", rateRange, 40.0f, fmt (1, " Hz")));
    l.add (std::make_unique<APC> (id ("sync"), "Sync", names (speak::syncDivName, speak::kNumSyncDivs), 0));
    l.add (std::make_unique<APF> (id ("smooth"), "Smooth", juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 100.0f, fmt (0, "%")));
    l.add (std::make_unique<APF> (id ("gate"), "Gate", juce::NormalisableRange<float> (-90.0f, -20.0f, 0.1f), -60.0f, fmt (0, " dB")));

    l.add (std::make_unique<APB> (id ("freeze"), "Freeze", false));
    l.add (std::make_unique<APC> (id ("flen"), "Freeze length", names (speak::freezeLenName, speak::kNumFreezeLens), 0));

    l.add (std::make_unique<APF> (id ("mix"), "Mix", juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 100.0f, fmt (0, "%")));
    l.add (std::make_unique<APF> (id ("out"), "Output", juce::NormalisableRange<float> (-24.0f, 12.0f, 0.1f), 0.0f, fmt (1, " dB")));
    return l;
}

SqrtSpeakProcessor::SqrtSpeakProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "SQRTSPEAK", createLayout())
{
}

bool SqrtSpeakProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    return in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo();
}

void SqrtSpeakProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    engine.setParams (readParams());
    engine.prepare (sampleRate, samplesPerBlock);
    setLatencySamples (engine.latencySamples());
    mono.assign ((size_t) juce::jmax (1, samplesPerBlock), 0.0f);
}

speak::Params SqrtSpeakProcessor::readParams() const
{
    speak::Params p;
    p.model = (speak::Model) (int) paramValue ("model");
    p.wave = (speak::Wave) (int) paramValue ("wave");
    p.noise = paramValue ("noise") * 0.01f;
    p.pitchMode = paramValue ("source") > 0.5f ? speak::PitchMode::Midi : speak::PitchMode::Track;
    p.pitch = paramValue ("pitch");
    p.tracking = paramValue ("tracking") * 0.01f;
    p.detune = paramValue ("detune");
    p.bendRange = paramValue ("bend");
    p.rate = paramValue ("rate");
    p.sync = (int) paramValue ("sync");
    p.smooth = paramValue ("smooth") * 0.01f;
    p.gateDb = paramValue ("gate");
    p.freeze = paramValue ("freeze") > 0.5f;
    p.freezeLen = (int) paramValue ("flen");
    p.mix = paramValue ("mix") * 0.01f;
    p.outputDb = paramValue ("out");
    return p;
}

void SqrtSpeakProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    const int ins = getTotalNumInputChannels(), outs = getTotalNumOutputChannels();
    if ((int) mono.size() < n) mono.resize ((size_t) n);   // only if the host lied about the block size

    engine.setParams (readParams());

    speak::HostTime t;
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            if (auto bpm = pos->getBpm()) { t.bpm = *bpm; t.valid = true; }
            if (auto ppq = pos->getPpqPosition()) t.ppq = *ppq;
            t.playing = pos->getIsPlaying() && pos->getPpqPosition().hasValue();
        }

    // mono sum
    for (int i = 0; i < n; ++i) mono[(size_t) i] = 0.0f;
    for (int ch = 0; ch < ins; ++ch)
    {
        const float* src = buffer.getReadPointer (ch);
        for (int i = 0; i < n; ++i) mono[(size_t) i] += src[i];
    }
    if (ins > 1)
        for (int i = 0; i < n; ++i) mono[(size_t) i] *= 1.0f / (float) ins;

    const double sr = getSampleRate() > 0 ? getSampleRate() : 44100.0;
    auto runTo = [&] (int from, int to)
    {
        if (to <= from) return;
        speak::HostTime tt = t;
        tt.ppq = t.ppq + from / sr * t.bpm / 60.0;
        engine.process (mono.data() + from, mono.data() + from, to - from, tt);
    };

    int pos = 0;
    for (const auto meta : midi)
    {
        const int s = juce::jlimit (0, n, meta.samplePosition);
        runTo (pos, s);
        pos = juce::jmax (pos, s);
        const auto m = meta.getMessage();
        if (m.isNoteOn())
        {
            engine.noteOn (m.getNoteNumber(), m.getFloatVelocity());
            heldNotes[m.getNoteNumber()] = true;
        }
        else if (m.isNoteOff())
        {
            engine.noteOff (m.getNoteNumber());
            heldNotes[m.getNoteNumber()] = false;
        }
        else if (m.isAllNotesOff() || m.isAllSoundOff())
        {
            engine.allNotesOff();
            std::fill (std::begin (heldNotes), std::end (heldNotes), false);
        }
        else if (m.isPitchWheel())
        {
            engine.pitchBend ((float) (m.getPitchWheelValue() - 8192) / 8192.0f);
        }
    }
    runTo (pos, n);

    int held = 0;
    for (bool h : heldNotes) held += h ? 1 : 0;
    notesHeld.store (held);

    for (int ch = 0; ch < outs; ++ch)
        buffer.copyFrom (ch, 0, mono.data(), n);
}

// ---- programs ---------------------------------------------------------------------

juce::StringArray SqrtSpeakProcessor::programNames()
{
    juce::StringArray s;
    for (auto& p : programs()) s.add (p.name);
    return s;
}

int SqrtSpeakProcessor::getNumPrograms() { return (int) programs().size(); }

const juce::String SqrtSpeakProcessor::getProgramName (int index)
{
    return juce::isPositiveAndBelow (index, getNumPrograms()) ? juce::String (programs()[(size_t) index].name) : juce::String();
}

void SqrtSpeakProcessor::setCurrentProgram (int index)
{
    if (! juce::isPositiveAndBelow (index, getNumPrograms())) return;
    program = index;
    const auto& prog = programs()[(size_t) index];
    for (auto* p : getParameters())
    {
        auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p);
        if (rp == nullptr) continue;
        float norm = rp->getDefaultValue();
        for (auto& kv : prog.values)
            if (rp->getParameterID() == kv.first) norm = rp->convertTo0to1 (kv.second);
        rp->setValueNotifyingHost (norm);
    }
}

// ---- state ---------------------------------------------------------------------------

void SqrtSpeakProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = apvts.copyState();
    state.setProperty ("program", program, nullptr);
    if (auto xml = state.createXml()) copyXmlToBinary (*xml, dest);
}

void SqrtSpeakProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (apvts.state.getType()))
        {
            auto tree = juce::ValueTree::fromXml (*xml);
            program = tree.getProperty ("program", 0);
            apvts.replaceState (tree);
        }
}

juce::AudioProcessorEditor* SqrtSpeakProcessor::createEditor() { return new SqrtSpeakEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SqrtSpeakProcessor(); }
