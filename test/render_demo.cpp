// Renders the demo WAVs from a speech recording:  render_demo <speech.wav> <out dir>
#include "lpc_engine.h"
#include "wav_io.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

using namespace speak;

struct Demo
{
    std::string name;
    Params p;
    double bpm;
    // called at the start of every 256-sample block with the time in seconds
    std::function<void (Engine&, double, Params&)> automate;
};

static std::vector<float> render (const std::vector<float>& in, double sr, const Demo& d)
{
    Engine e;
    e.prepare (sr, 256);
    Params p = d.p;
    e.setParams (p);
    std::vector<float> out (in.size());
    HostTime t;
    t.valid = t.playing = true;
    t.bpm = d.bpm;
    for (size_t pos = 0; pos < in.size(); pos += 256)
    {
        const double sec = pos / sr;
        t.ppq = sec * d.bpm / 60.0;
        if (d.automate)
        {
            d.automate (e, sec, p);
            e.setParams (p);
        }
        e.process (&in[pos], &out[pos], (int) std::min<size_t> (256, in.size() - pos), t);
    }
    // normalise to -1 dBFS so the demos compare by timbre, not level
    float peak = 1e-6f;
    for (float v : out) peak = std::max (peak, std::abs (v));
    for (float& v : out) v *= 0.89f / peak;
    return out;
}

int main (int argc, char** argv)
{
    if (argc < 3)
    {
        std::fprintf (stderr, "usage: render_demo <speech.wav> <out dir>\n");
        return 1;
    }
    std::vector<float> speech;
    double sr = 44100;
    if (! wav::read (argv[1], speech, sr))
    {
        std::fprintf (stderr, "cannot read %s\n", argv[1]);
        return 1;
    }
    const std::string dir = argv[2];
    const double half = speech.size() / sr / 2.0;

    std::vector<Demo> demos;
    demos.push_back ({ "02_speak_spell", {}, 120, nullptr });   // TMC0281 chip, chirp ROM, tracking 1, 40 frames/s
    {
        Demo d { "03_robot_monotone", {}, 120, nullptr };
        d.p.tracking = 0.0f;
        d.p.pitch = -3.0f;
        demos.push_back (d);
    }
    {
        Demo d { "04_whisper_lpc10", {}, 120, nullptr };
        d.p.model = Model::LPC10;
        d.p.wave = Wave::Pulse;
        d.p.noise = 1.0f;
        demos.push_back (d);
    }
    {
        // Hi-Fi vocoder played by MIDI chords, one per bar at 100 bpm: Am F C G
        Demo d { "05_vocoder_chords", {}, 100, nullptr };
        d.p.model = Model::HiFi;
        d.p.wave = Wave::Saw;
        d.p.pitchMode = PitchMode::Midi;
        d.p.tracking = 0.0f;
        d.p.detune = 14.0f;
        d.p.noise = 0.15f;
        d.p.rate = 150.0f;
        d.automate = [last = -1] (Engine& e, double sec, Params&) mutable {
            static const int chords[4][4] = { { 45, 57, 60, 64 }, { 41, 57, 60, 65 }, { 48, 55, 60, 64 }, { 43, 55, 59, 62 } };
            const int bar = (int) (sec / 2.4) % 4;
            if (bar != last)
            {
                e.allNotesOff();
                for (int n : chords[bar]) e.noteOn (n, 1.0f);
                last = bar;
            }
        };
        demos.push_back (d);
    }
    {
        // rate synced to 1/16, a one-beat freeze loop switched on halfway
        Demo d { "06_freeze_loop", {}, 120, nullptr };
        d.p.sync = 5;
        d.p.freezeLen = 3;
        d.automate = [half] (Engine&, double sec, Params& p) { p.freeze = sec >= half; };
        demos.push_back (d);
    }
    {
        // sample & hold: 1/8 synced frames, no interpolation, LPC-10 pulse an octave up
        Demo d { "07_sample_hold", {}, 120, nullptr };
        d.p.model = Model::LPC10;
        d.p.wave = Wave::Pulse;
        d.p.sync = 4;
        d.p.smooth = 0.0f;
        d.p.pitch = 12.0f;
        d.p.tracking = 0.5f;
        demos.push_back (d);
    }
    {
        // ambient: low MIDI drone, buzzy consonants, detuned, two-bar freeze loop in the second half
        Demo d { "08_drone_talk", {}, 80, nullptr };
        d.p.model = Model::HiFi;
        d.p.wave = Wave::Pulse;
        d.p.pitchMode = PitchMode::Midi;
        d.p.tracking = 0.3f;
        d.p.detune = 40.0f;
        d.p.noise = -0.6f;
        d.p.rate = 20.0f;
        d.p.freezeLen = 6;
        d.automate = [started = false, half] (Engine& e, double sec, Params& p) mutable {
            if (! started)
            {
                e.noteOn (33, 1.0f);
                e.noteOn (40, 1.0f);
                e.noteOn (52, 1.0f);
                started = true;
            }
            p.freeze = sec >= half;
        };
        demos.push_back (d);
    }
    {
        // speaking toy: an octave up, slower frames
        Demo d { "09_toy_high", {}, 120, nullptr };
        d.p.pitch = 12.0f;
        d.p.rate = 25.0f;
        demos.push_back (d);
    }

    wav::write (dir + "/01_input.wav", speech, 1, sr);
    for (auto& d : demos)
    {
        auto out = render (speech, sr, d);
        wav::write (dir + "/" + d.name + ".wav", out, 1, sr);
        std::printf ("wrote %s.wav\n", d.name.c_str());
    }
    return 0;
}
