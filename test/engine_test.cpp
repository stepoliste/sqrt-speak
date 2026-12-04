// Offline checks of the SQRT speak engine. Prints PASS/FAIL per check, exit code = failures.
#include "lpc_engine.h"
#include "mame_tms5110_ref.h"
#include "tms_chip.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace speak;

static int failures = 0;
static void check (bool ok, const std::string& what)
{
    std::printf ("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (! ok) ++failures;
}

// ---- test signals ---------------------------------------------------------------------------

struct Resonator
{
    double a1 = 0, a2 = 0, g = 1, y1 = 0, y2 = 0;
    void set (double f, double bw, double sr)
    {
        const double r = std::exp (-M_PI * bw / sr);
        a1 = 2.0 * r * std::cos (2.0 * M_PI * f / sr);
        a2 = -r * r;
        g = 1.0 - r;
    }
    double tick (double x)
    {
        const double y = g * x + a1 * y1 + a2 * y2;
        y2 = y1;
        y1 = y;
        return y;
    }
};

struct Vowel { double f1, f2, f3; };
static const Vowel vowelA { 700, 1220, 2600 };
static const Vowel vowelI { 300, 2300, 3000 };

// glottal pulse train through three formant resonators, with a little vibrato option
static std::vector<float> makeVowel (double sr, double seconds, double f0, Vowel v, double level = 0.3,
                                     double vibrato = 0.0)
{
    std::vector<float> out ((size_t) (sr * seconds));
    Resonator r1, r2, r3;
    r1.set (v.f1, 80, sr);
    r2.set (v.f2, 100, sr);
    r3.set (v.f3, 140, sr);
    double phase = 0.0, lp = 0.0;
    for (size_t i = 0; i < out.size(); ++i)
    {
        const double f = f0 * (1.0 + vibrato * std::sin (2.0 * M_PI * 5.0 * i / sr));
        phase += f / sr;
        double src = 0.0;
        if (phase >= 1.0) { phase -= 1.0; src = 1.0; }
        lp += 0.3 * (src - lp);   // soften the pulse (glottal tilt)
        const double y = r1.tick (lp) * 1.0 + r2.tick (lp) * 0.6 + r3.tick (lp) * 0.3;
        out[i] = (float) y;
    }
    double peak = 1e-9;
    for (float s : out) peak = std::max (peak, (double) std::abs (s));
    for (float& s : out) s = (float) (s / peak * level);
    return out;
}

static double rms (const std::vector<float>& x, size_t from = 0, size_t to = 0)
{
    if (to == 0 || to > x.size()) to = x.size();
    double s = 0;
    for (size_t i = from; i < to; ++i) s += (double) x[i] * x[i];
    return std::sqrt (s / std::max<size_t> (1, to - from));
}

static double db (double x) { return 20.0 * std::log10 (std::max (x, 1e-12)); }

// envelope peaks (Hz) of the all-pole filter given reflection coefficients
static std::vector<double> formantPeaks (const float* k, int order, double sr)
{
    double a[kMaxOrder + 1] {}, tmp[kMaxOrder + 1] {};
    a[0] = 1.0;
    for (int i = 1; i <= order; ++i)
    {
        for (int j = 1; j < i; ++j) tmp[j] = a[j] + k[i] * a[i - j];
        for (int j = 1; j < i; ++j) a[j] = tmp[j];
        a[i] = k[i];
    }
    const int bins = 800;
    std::vector<double> mag (bins);
    for (int b = 0; b < bins; ++b)
    {
        const double w = M_PI * b / bins;
        double re = 0, im = 0;
        for (int j = 0; j <= order; ++j) { re += a[j] * std::cos (w * j); im -= a[j] * std::sin (w * j); }
        mag[(size_t) b] = 1.0 / std::sqrt (re * re + im * im);
    }
    std::vector<double> peaks;
    for (int b = 1; b < bins - 1; ++b)
        if (mag[(size_t) b] > mag[(size_t) b - 1] && mag[(size_t) b] >= mag[(size_t) b + 1]) peaks.push_back (sr * 0.5 * b / bins);
    return peaks;
}

static bool hasPeakNear (const std::vector<double>& peaks, double f, double tol)
{
    for (double p : peaks)
        if (std::abs (p - f) <= tol * f) return true;
    return false;
}

static double measurePitch (const std::vector<float>& x, double sr, size_t from)
{
    PitchTracker pt;
    pt.prepare (sr, 50.0, 1000.0, 0.03);
    std::vector<double> est;
    for (size_t pos = from; pos + (size_t) pt.needed() < x.size(); pos += (size_t) (sr * 0.05))
    {
        PitchResult r;
        pt.analyze (&x[pos], r);
        if (r.aperiodicity < 0.3) est.push_back (r.f0);
    }
    if (est.empty()) return 0.0;
    std::sort (est.begin(), est.end());
    return est[est.size() / 2];
}

static std::vector<float> run (Engine& e, const std::vector<float>& in, HostTime t = {}, int block = 256,
                               std::vector<Display>* frames = nullptr)
{
    std::vector<float> out (in.size());
    uint32_t lastFrame = 0;
    for (size_t pos = 0; pos < in.size(); pos += (size_t) block)
    {
        const int n = (int) std::min<size_t> ((size_t) block, in.size() - pos);
        e.process (&in[pos], &out[pos], n, t);
        if (t.playing) t.ppq += n * t.bpm / 60.0 / 44100.0;   // runs that play the transport use 44.1 kHz
        Display d;
        if (frames && e.readDisplay (d) && d.frameCount != lastFrame)
        {
            lastFrame = d.frameCount;
            frames->push_back (d);
        }
    }
    return out;
}

static bool allFinite (const std::vector<float>& x)
{
    for (float v : x)
        if (! std::isfinite (v)) return false;
    return true;
}

// ---------------------------------------------------------------------------------------------

int main()
{
    // 0. the Speak & Spell chip emulation against MAME's TMS5110 sample loop: bit-exact
    {
        std::mt19937 g (11);
        std::uniform_int_distribution<int> ud (0, 1 << 20);
        const auto& T = chip0281A();
        std::vector<MameTms5110Ref::Frame> frames;
        for (int f = 0; f < 600; ++f)
        {
            MameTms5110Ref::Frame fr {};
            const int r = ud (g) % 10;
            fr.energyIdx = r == 0 ? 0 : 1 + ud (g) % 14;             // some silence
            fr.pitchIdx = (r == 1 || r == 2) ? 0 : 1 + ud (g) % 31;  // some unvoiced
            if (f % 40 > 30) fr.pitchIdx = 3;                        // runs of steady voiced frames
            for (int i = 0; i < 10; ++i) fr.kIdx[i] = ud (g) % (1 << T.kBits[i]);
            if (ud (g) % 3 == 0) { fr.kIdx[0] = 2; fr.kIdx[1] = 28; } // resonant, loud: exercise wrap/clip
            frames.push_back (fr);
        }
        size_t refPos = 0, chipPos = 0;
        MameTms5110Ref ref;
        ref.nextFrame = [&] { return frames[std::min (refPos++, frames.size() - 1)]; };
        TmsChip chip;
        long mismatches = 0, clipped = 0, firstBad = -1;
        const long n = 600L * 200;
        for (long i = 0; i < n; ++i)
        {
            if (chip.wantsFrame())
            {
                const auto& fr = frames[std::min (chipPos++, frames.size() - 1)];
                ChipFrame cf;
                cf.energy = fr.energyIdx;
                cf.pitch = T.pitch[fr.pitchIdx];
                for (int k = 0; k < 10; ++k) cf.k[k] = fr.kIdx[k];
                chip.loadFrame (cf);
            }
            chip.beginSample();
            const int exc = chip.voiced() ? chip.chirp (chip.pitchCount()) : chip.noise();
            const int v = chip.endSample (exc);
            const int mine = (int16_t) ((v << 4) | ((v & 0x7F0) >> 3) | ((v & 0x400) >> 10));
            const int theirs = ref.sample();
            if (mine != theirs) { ++mismatches; if (firstBad < 0) firstBad = i; }
            if (v >= 2032 || v <= -2048) ++clipped;
        }
        check (mismatches == 0, "TMC0281 emulation vs MAME TMS5110 core: " + std::to_string (n) + " samples, "
                                    + std::to_string (mismatches) + " different (first at " + std::to_string (firstBad)
                                    + "), " + std::to_string (clipped) + " clipped");
    }

    // 1. Levinson on an AR(2) process: x = 1.6 x[n-1] - 0.8 x[n-2] + e
    {
        std::mt19937 g (1);
        std::normal_distribution<double> nd;
        std::vector<double> x (200000);
        double x1 = 0, x2 = 0;
        for (auto& v : x) { v = 1.6 * x1 - 0.8 * x2 + nd (g); x2 = x1; x1 = v; }
        double r[3] {};
        for (int l = 0; l < 3; ++l)
        {
            for (size_t i = (size_t) l; i < x.size(); ++i) r[l] += x[i] * x[i - (size_t) l];
            r[l] /= (double) x.size();
        }
        float k[kMaxOrder + 1];
        const float err = levinson (r, 2, k);
        check (std::abs (k[1] - (-1.6 / 1.8)) < 0.01 && std::abs (k[2] - 0.8) < 0.01,
               "levinson AR(2): k1=" + std::to_string (k[1]) + " (-0.889) k2=" + std::to_string (k[2]) + " (0.8)");
        check (std::abs (err - 1.0) < 0.05, "levinson residual power " + std::to_string (err) + " (1.0)");
    }

    // 2. YIN pitch on synthetic vowels at 8 kHz
    for (double f0 : { 90.0, 150.0, 220.0, 400.0 })
    {
        auto v = makeVowel (8000, 0.3, f0, vowelA);
        PitchTracker pt;
        pt.prepare (8000, 50, 1000, 0.025);
        PitchResult r;
        pt.analyze (&v[1000], r);
        check (std::abs (r.f0 - f0) / f0 < 0.02 && r.aperiodicity < 0.2,
               "pitch " + std::to_string ((int) f0) + " Hz -> " + std::to_string (r.f0) + " ap " + std::to_string (r.aperiodicity));
    }

    // 3. formants of /a/ and /i/ from the LPC analysis (10 poles, 8 kHz)
    for (int which = 0; which < 2; ++which)
    {
        const Vowel vw = which == 0 ? vowelA : vowelI;
        auto v = makeVowel (8000, 0.3, 120, vw);
        LpcAnalyzer an;
        an.prepare (240, 10, 8000);
        LpcResult res;
        an.analyze (&v[1000], res);
        auto peaks = formantPeaks (res.k, 10, 8000);
        std::string list;
        for (double p : peaks) list += std::to_string ((int) p) + " ";
        check (hasPeakNear (peaks, vw.f1, 0.2) && hasPeakNear (peaks, vw.f2, 0.12),
               std::string ("formants of /") + (which == 0 ? "a" : "i") + "/: " + list);
    }

    const double sr = 44100.0;

    // 4. Speak & Spell model, tracking: output pitch follows a 150 Hz input, level is sane
    {
        Engine e;
        e.prepare (sr, 256);
        Params p;
        e.setParams (p);
        auto in = makeVowel (sr, 2.0, 150, vowelA, 0.3);
        auto out = run (e, in);
        const double f = measurePitch (out, sr, (size_t) (sr * 0.5));
        check (std::abs (f - 150.0) / 150.0 < 0.03, "Speak&Spell tracking: out pitch " + std::to_string (f) + " Hz (150)");
        const double outDb = db (rms (out, (size_t) sr / 2));
        check (outDb > -30.0 && outDb < -6.0, "Speak&Spell output level (chip is normalised) " + std::to_string (outDb) + " dBFS");
        check (allFinite (out), "Speak&Spell output finite");
        std::printf ("      latency %d samples (%.2f ms)\n", e.latencySamples(), 1000.0 * e.latencySamples() / sr);
    }

    // 5. tracking 0 + pitch +7: monotone at G3 whatever the input does
    {
        Engine e;
        e.prepare (sr, 256);
        Params p;
        p.model = Model::LPC10;
        p.wave = Wave::Pulse;
        p.tracking = 0.0f;
        p.pitch = 7.0f;
        e.setParams (p);
        auto in = makeVowel (sr, 2.0, 220, vowelA, 0.3, 0.05);
        auto out = run (e, in);
        const double f = measurePitch (out, sr, (size_t) (sr * 0.5));
        check (std::abs (f - 196.0) / 196.0 < 0.015, "tracking 0, pitch +7: " + std::to_string (f) + " Hz (196)");
    }

    // 6. MIDI: A3 sets the pitch, nothing held = voiced part silent
    {
        Engine e;
        e.prepare (sr, 256);
        Params p;
        p.model = Model::HiFi;
        p.wave = Wave::Saw;
        p.pitchMode = PitchMode::Midi;
        p.tracking = 0.0f;
        e.setParams (p);
        auto in = makeVowel (sr, 2.0, 150, vowelA, 0.3);
        auto silentOut = run (e, in);
        e.reset();
        e.noteOn (57, 1.0f);
        auto out = run (e, in);
        const double f = measurePitch (out, sr, (size_t) (sr * 0.5));
        check (std::abs (f - 220.0) / 220.0 < 0.015, "MIDI A3: " + std::to_string (f) + " Hz (220)");
        const double diff = db (rms (out, (size_t) sr / 2)) - db (rms (silentOut, (size_t) sr / 2));
        check (diff > 20.0, "MIDI no notes held: vowel muted by " + std::to_string (diff) + " dB");
        // chord: three notes, louder than silence and finite
        e.noteOn (60, 1.0f);
        e.noteOn (64, 1.0f);
        auto chord = run (e, in);
        check (allFinite (chord) && rms (chord, (size_t) sr / 2) > 0.01, "MIDI chord renders");
    }

    // 7. silence in = silence out, for every model
    for (int m = 0; m < kNumModels; ++m)
    {
        Engine e;
        e.prepare (sr, 256);
        Params p;
        p.model = (Model) m;
        e.setParams (p);
        std::vector<float> in ((size_t) sr, 0.0f);
        auto out = run (e, in);
        check (rms (out) < 1e-6 && allFinite (out), "silence stays silent, model " + std::to_string (m));
    }

    // 8. white noise is classified unvoiced, a vowel voiced
    {
        Engine e;
        e.prepare (sr, 256);
        e.setParams (Params {});
        std::mt19937 g (3);
        std::uniform_real_distribution<float> ud (-0.3f, 0.3f);
        std::vector<float> noise ((size_t) sr);
        for (auto& v : noise) v = ud (g);
        std::vector<Display> frames;
        run (e, noise, {}, 128, &frames);
        int voiced = 0;
        for (auto& d : frames) voiced += d.voiced ? 1 : 0;
        check (frames.size() > 30 && voiced <= (int) frames.size() / 10,
               "noise unvoiced: " + std::to_string (voiced) + "/" + std::to_string (frames.size()) + " voiced");
        frames.clear();
        auto vowel = makeVowel (sr, 1.0, 130, vowelA);
        run (e, vowel, {}, 128, &frames);
        voiced = 0;
        for (auto& d : frames) voiced += d.voiced ? 1 : 0;
        check (voiced >= (int) frames.size() * 8 / 10,
               "vowel voiced: " + std::to_string (voiced) + "/" + std::to_string (frames.size()));
    }

    // 9. frame clock: free 40 Hz, and synced to 1/16 at 120 bpm (8 per second)
    {
        Engine e;
        e.prepare (sr, 256);
        Params p;
        p.rate = 40.0f;
        e.setParams (p);
        auto in = makeVowel (sr, 2.0, 130, vowelA);
        Display d0, d1;
        run (e, std::vector<float> (in.begin(), in.begin() + (long) sr));
        e.readDisplay (d0);
        run (e, std::vector<float> (in.begin() + (long) sr, in.end()));
        e.readDisplay (d1);
        const int n = (int) (d1.frameCount - d0.frameCount);
        check (std::abs (n - 40) <= 1, "free rate 40 Hz: " + std::to_string (n) + " frames in 1 s");

        p.sync = 5;   // 1/16
        e.setParams (p);
        HostTime t;
        t.valid = t.playing = true;
        t.bpm = 120.0;
        t.ppq = 0.0;
        e.readDisplay (d0);
        run (e, std::vector<float> (in.begin(), in.begin() + (long) sr), t);
        e.readDisplay (d1);
        const int m = (int) (d1.frameCount - d0.frameCount);
        check (std::abs (m - 8) <= 1, "sync 1/16 at 120 bpm: " + std::to_string (m) + " frames in 1 s");
    }

    // 10. freeze (hold): the formants of /a/ survive when the input changes to /i/
    {
        auto a = makeVowel (sr, 1.0, 130, vowelA);
        auto i = makeVowel (sr, 1.0, 130, vowelI);
        for (int frozen = 0; frozen < 2; ++frozen)
        {
            Engine e;
            e.prepare (sr, 256);
            Params p;
            p.model = Model::LPC10;
            e.setParams (p);
            run (e, a);
            p.freeze = frozen == 1;
            e.setParams (p);
            run (e, i);
            Display d;
            e.readDisplay (d);
            auto peaks = formantPeaks (d.k, d.order, 8000);
            std::string list;
            for (double pk : peaks) list += std::to_string ((int) pk) + " ";
            if (frozen)
                check (d.frozen && hasPeakNear (peaks, vowelA.f2, 0.15) && ! hasPeakNear (peaks, vowelI.f2, 0.1),
                       "freeze hold keeps /a/: " + list);
            else
                check (hasPeakNear (peaks, vowelI.f2, 0.12), "no freeze follows /i/: " + list);
        }
    }

    // 11. freeze loop locked to the beat: 1 beat of formants repeats exactly every beat
    {
        Engine e;
        e.prepare (sr, 256);
        Params p;
        p.model = Model::LPC10;
        p.sync = 5;   // 1/16: 4 frames per beat
        e.setParams (p);
        HostTime t;
        t.valid = t.playing = true;
        t.bpm = 120.0;
        // alternate /a/ and /i/ every 1/8 note (0.25 s at 120 bpm)
        std::vector<float> in;
        for (int s = 0; s < 8; ++s)
        {
            auto v = makeVowel (sr, 0.25, 130, s % 2 ? vowelI : vowelA);
            in.insert (in.end(), v.begin(), v.end());
        }
        run (e, in, t);
        t.ppq = in.size() / sr * 2.0;
        p.freeze = true;
        p.freezeLen = 3;   // 1/4 = one beat
        e.setParams (p);
        std::vector<Display> frames;
        auto steady = makeVowel (sr, 2.0, 130, vowelA);   // input no longer alternates
        run (e, steady, t, 64, &frames);
        bool repeats = frames.size() >= 12;
        int distinct = 0;
        for (size_t f = 0; f + 4 < frames.size(); ++f)
        {
            if (std::abs (frames[f].k[2] - frames[f + 4].k[2]) > 1e-6f) repeats = false;
            if (f > 0 && std::abs (frames[f].k[2] - frames[f - 1].k[2]) > 0.05f) ++distinct;
        }
        check (repeats && distinct > 2 && frames.back().freezeSlots == 4,
               "freeze loop 1/4 repeats every beat (" + std::to_string (frames.size()) + " frames, "
                   + std::to_string (frames.empty() ? 0 : frames.back().freezeSlots) + " slots, "
                   + std::to_string (distinct) + " vowel changes)");
    }

    // 12. every model x wave x sample rate: finite, sane level, same latency per rate
    for (double rate : { 44100.0, 48000.0, 96000.0 })
    {
        int lat = -1;
        bool sameLat = true, ok = true;
        std::string worst;
        for (int m = 0; m < kNumModels; ++m)
            for (int w = 0; w < kNumWaves; ++w)
            {
                Engine e;
                e.prepare (rate, 512);
                Params p;
                p.model = (Model) m;
                p.wave = (Wave) w;
                p.detune = 20.0f;
                e.setParams (p);
                if (lat < 0) lat = e.latencySamples();
                sameLat = sameLat && lat == e.latencySamples();
                auto in = makeVowel (rate, 1.0, 140, vowelA);
                auto out = run (e, in, {}, 512);
                const double g = db (rms (out, (size_t) rate / 4)) - db (rms (in, (size_t) rate / 4));
                if (rate == 44100.0) std::printf ("INFO  model %d wave %d gain %.1f dB\n", m, w, g);
                const bool levelOk = m == 0 ? (db (rms (out, (size_t) rate / 4)) > -30.0 && db (rms (out, (size_t) rate / 4)) < -3.0)
                                            : (g > -15.0 && g < 8.0);
                if (! allFinite (out) || ! levelOk)
                {
                    ok = false;
                    worst += " m" + std::to_string (m) + "w" + std::to_string (w) + ":" + std::to_string ((int) g) + "dB";
                }
            }
        check (ok && sameLat, "all models/waves at " + std::to_string ((int) rate) + " Hz, latency "
                                  + std::to_string (lat) + worst);
    }

    // 13. fuzz: random parameters every block, random input, model switches
    {
        Engine e;
        e.prepare (sr, 256);
        std::mt19937 g (7);
        std::uniform_real_distribution<float> u (0.0f, 1.0f);
        std::vector<float> in (256), out (256);
        bool ok = true;
        float peak = 0.0f;
        HostTime t;
        t.valid = true;
        t.playing = true;
        for (int b = 0; b < 3000; ++b)
        {
            if (b % 50 == 0)
            {
                Params p;
                p.model = (Model) (int) (u (g) * 2.99f);
                p.wave = (Wave) (int) (u (g) * 2.99f);
                p.pitchMode = u (g) < 0.5f ? PitchMode::Track : PitchMode::Midi;
                p.pitch = u (g) * 48.0f - 24.0f;
                p.tracking = u (g);
                p.detune = u (g) * 100.0f;
                p.noise = u (g) * 2.0f - 1.0f;
                p.rate = 1.0f + u (g) * 249.0f;
                p.sync = (int) (u (g) * (kNumSyncDivs - 0.01f));
                p.smooth = u (g);
                p.freeze = u (g) < 0.3f;
                p.freezeLen = (int) (u (g) * (kNumFreezeLens - 0.01f));
                p.mix = u (g);
                e.setParams (p);
                if (u (g) < 0.5f) e.noteOn (36 + (int) (u (g) * 60), 1.0f);
                if (u (g) < 0.3f) e.allNotesOff();
                e.pitchBend (u (g) * 2.0f - 1.0f);
            }
            const float level = u (g) < 0.1f ? 1.0f : 0.3f;
            for (auto& v : in) v = (u (g) * 2.0f - 1.0f) * level;
            t.ppq += 256.0 / sr * 2.0;
            e.process (in.data(), out.data(), 256, t);
            for (float v : out)
            {
                if (! std::isfinite (v)) ok = false;
                peak = std::max (peak, std::abs (v));
            }
        }
        check (ok && peak < 2.5f, "fuzz 3000 blocks: finite, peak " + std::to_string (peak));
    }

    // 14. CPU: Hi-Fi, 8 MIDI voices with detune, rate 250 Hz, 48 kHz
    {
        Engine e;
        e.prepare (48000.0, 256);
        Params p;
        p.model = Model::HiFi;
        p.wave = Wave::Pulse;
        p.pitchMode = PitchMode::Midi;
        p.detune = 30.0f;
        p.rate = 250.0f;
        e.setParams (p);
        for (int nn = 0; nn < 8; ++nn) e.noteOn (48 + nn * 3, 1.0f);
        auto in = makeVowel (48000.0, 10.0, 140, vowelA);
        std::vector<float> out (in.size());
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t pos = 0; pos < in.size(); pos += 256)
            e.process (&in[pos], &out[pos], (int) std::min<size_t> (256, in.size() - pos), {});
        const double secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        std::printf ("INFO  CPU Hi-Fi 8 voices: %.2f%% of one core\n", 100.0 * secs / 10.0);
        Engine e2;
        e2.prepare (48000.0, 256);
        e2.setParams (Params {});
        const auto t1 = std::chrono::steady_clock::now();
        for (size_t pos = 0; pos < in.size(); pos += 256)
            e2.process (&in[pos], &out[pos], (int) std::min<size_t> (256, in.size() - pos), {});
        const double secs2 = std::chrono::duration<double> (std::chrono::steady_clock::now() - t1).count();
        std::printf ("INFO  CPU Speak&Spell default: %.2f%% of one core\n", 100.0 * secs2 / 10.0);
    }

    std::printf ("\n%d failure(s)\n", failures);
    return failures;
}
