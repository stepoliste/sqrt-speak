// Headless check of the SQRT speak plugin: programs, MIDI, state round trip, editor PNG.
//   plugin_check [speech.wav]   (writes editor.png in the current directory)
#include "../plugin/PluginProcessor.h"
#include "../plugin/PluginEditor.h"
#include "wav_io.h"
#include <cmath>
#include <cstdio>

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

static int failures = 0;
static void check (bool ok, const juce::String& what)
{
    std::printf ("%s  %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8());
    if (! ok) ++failures;
}

static std::vector<float> vowel (double sr, double seconds, double f0)
{
    std::vector<float> out ((size_t) (sr * seconds));
    double ph = 0, y1 = 0, y2 = 0, z1 = 0, z2 = 0, lp = 0;
    const double r1 = std::exp (-M_PI * 80 / sr), r2 = std::exp (-M_PI * 100 / sr);
    const double a1 = 2 * r1 * std::cos (2 * M_PI * 700 / sr), b1 = 2 * r2 * std::cos (2 * M_PI * 1220 / sr);
    for (auto& s : out)
    {
        ph += f0 / sr;
        double src = 0;
        if (ph >= 1) { ph -= 1; src = 1; }
        lp += 0.3 * (src - lp);
        const double y = (1 - r1) * lp + a1 * y1 - r1 * r1 * y2;
        y2 = y1; y1 = y;
        const double z = (1 - r2) * lp + b1 * z1 - r2 * r2 * z2;
        z2 = z1; z1 = z;
        s = (float) ((y + 0.6 * z) * 3.0);
    }
    return out;
}

static double renderRms (juce::AudioProcessor& p, const std::vector<float>& in, bool midiNote, bool& finite)
{
    const int block = 512;
    juce::AudioBuffer<float> buf (2, block);
    double sum = 0;
    size_t count = 0;
    finite = true;
    for (size_t pos = 0; pos + block <= in.size(); pos += block)
    {
        for (int ch = 0; ch < 2; ++ch) buf.copyFrom (ch, 0, &in[pos], block);
        juce::MidiBuffer m;
        if (midiNote && pos == 0) m.addEvent (juce::MidiMessage::noteOn (1, 57, (juce::uint8) 100), 17);
        p.processBlock (buf, m);
        if (pos > in.size() / 4)
            for (int i = 0; i < block; ++i)
            {
                const float v = buf.getSample (0, i);
                if (! std::isfinite (v) || v != buf.getSample (1, i)) finite = false;
                sum += (double) v * v;
                ++count;
            }
    }
    return std::sqrt (sum / std::max<size_t> (1, count));
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    std::unique_ptr<juce::AudioProcessor> proc (createPluginFilter());
    auto* sp = dynamic_cast<SqrtSpeakProcessor*> (proc.get());
    const double sr = 48000.0;
    proc->setPlayConfigDetails (2, 2, sr, 512);
    proc->prepareToPlay (sr, 512);
    std::printf ("latency %d samples, %d parameters, %d programs\n", proc->getLatencySamples(),
                 (int) proc->getParameters().size(), proc->getNumPrograms());
    check (proc->getLatencySamples() > 0 && proc->getLatencySamples() < 400, "latency reported");

    auto in = vowel (sr, 1.5, 140);

    // every program renders; MIDI programs get a note
    for (int i = 0; i < proc->getNumPrograms(); ++i)
    {
        proc->setCurrentProgram (i);
        proc->prepareToPlay (sr, 512);
        const bool midi = sp->paramValue ("source") > 0.5f;
        bool finite = true;
        const double r = renderRms (*proc, in, midi, finite);
        check (finite && r > 0.005 && r < 1.0, "program " + proc->getProgramName (i) + ": rms "
                                                    + juce::String (juce::Decibels::gainToDecibels (r), 1) + " dB");
    }

    // state round trip
    {
        proc->setCurrentProgram (4);
        sp->apvts.getParameter ("pitch")->setValueNotifyingHost (sp->apvts.getParameter ("pitch")->convertTo0to1 (5.0f));
        juce::MemoryBlock mb;
        proc->getStateInformation (mb);
        std::unique_ptr<juce::AudioProcessor> other (createPluginFilter());
        other->setStateInformation (mb.getData(), (int) mb.getSize());
        auto* o = dynamic_cast<SqrtSpeakProcessor*> (other.get());
        check (std::abs (o->paramValue ("pitch") - 5.0f) < 0.01f && o->paramValue ("source") > 0.5f && o->getCurrentProgram() == 4,
               "state round trip (pitch " + juce::String (o->paramValue ("pitch")) + ", program " + juce::String (o->getCurrentProgram()) + ")");
    }

    // editor with live audio, then a PNG
    {
        proc->setCurrentProgram (0);
        sp->apvts.getParameter ("freeze")->setValueNotifyingHost (0.0f);
        proc->prepareToPlay (sr, 512);
        std::vector<float> speech;
        double fileRate = sr;
        if (argc > 1 && wav::read (argv[1], speech, fileRate) && std::abs (fileRate - sr) > 1)
        {
            proc->prepareToPlay (fileRate, 512);
        }
        if (speech.empty()) { speech = vowel (sr, 3.0, 120); fileRate = sr; }

        std::unique_ptr<juce::AudioProcessorEditor> ed (proc->createEditor());
        ed->setVisible (true);
        const int block = 512;
        juce::AudioBuffer<float> buf (2, block);
        const size_t limit = std::min (speech.size(), (size_t) (fileRate * 7.0));
        int frozenAt = (int) (limit * 0.75);
        for (size_t pos = 0; pos + block <= limit; pos += block)
        {
            if ((int) pos >= frozenAt && frozenAt > 0)
            {
                sp->apvts.getParameter ("flen")->setValueNotifyingHost (sp->apvts.getParameter ("flen")->convertTo0to1 (3.0f));
                sp->apvts.getParameter ("freeze")->setValueNotifyingHost (1.0f);
                frozenAt = -1;
            }
            for (int ch = 0; ch < 2; ++ch) buf.copyFrom (ch, 0, &speech[pos], block);
            juce::MidiBuffer m;
            proc->processBlock (buf, m);
            juce::MessageManager::getInstance()->runDispatchLoopUntil ((int) (1000.0 * block / fileRate));
        }
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
        juce::File out = juce::File::getCurrentWorkingDirectory().getChildFile ("editor.png");
        out.deleteFile();
        juce::FileOutputStream os (out);
        juce::PNGImageFormat().writeImageToStream (img, os);
        std::printf ("editor %dx%d -> %s\n", ed->getWidth(), ed->getHeight(), out.getFullPathName().toRawUTF8());
        speak::Display d;
        const bool got = sp->readDisplay (d);
        check (got && d.frameCount > 50 && d.frozen, "display: " + juce::String ((int) d.frameCount) + " frames, frozen at the end");
        ed.reset();
    }

    std::printf ("\n%d failure(s)\n", failures);
    return failures;
}
