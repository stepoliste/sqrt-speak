#include "lpc_engine.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace speak
{

// ---------------------------------------------------------------------------------------------
// tables
// ---------------------------------------------------------------------------------------------

static const char* const syncNames[kNumSyncDivs] = { "Off", "1 bar", "1/2", "1/4", "1/8", "1/16", "1/32", "1/64",
                                                      "1/4T", "1/8T", "1/16T", "1/32T" };
static const double syncBeats[kNumSyncDivs] = { 0.0, 4.0, 2.0, 1.0, 0.5, 0.25, 0.125, 0.0625,
                                                2.0 / 3.0, 1.0 / 3.0, 1.0 / 6.0, 1.0 / 12.0 };
static const char* const freezeNames[kNumFreezeLens] = { "Hold", "1/16", "1/8", "1/4", "1/2", "1 bar", "2 bars" };
static const double freezeBeatsTable[kNumFreezeLens] = { 0.0, 0.25, 0.5, 1.0, 2.0, 4.0, 8.0 };

const char* syncDivName (int i) { return syncNames[std::clamp (i, 0, kNumSyncDivs - 1)]; }
double syncDivBeats (int i) { return syncBeats[std::clamp (i, 0, kNumSyncDivs - 1)]; }
const char* freezeLenName (int i) { return freezeNames[std::clamp (i, 0, kNumFreezeLens - 1)]; }
double freezeLenBeats (int i) { return freezeBeatsTable[std::clamp (i, 0, kNumFreezeLens - 1)]; }

namespace
{
inline float dbToLin (float db) { return std::pow (10.0f, db / 20.0f); }
inline float noteToHz (float n) { return 440.0f * std::exp2 ((n - 69.0f) / 12.0f); }

inline float polyBlep (double t, double dt)
{
    if (t < dt) { t /= dt; return (float) (t + t - t * t - 1.0); }
    if (t > 1.0 - dt) { t = (t - 1.0) / dt; return (float) (t * t + t + t + 1.0); }
    return 0.0f;
}

constexpr int shapeOS = 32;     // oversampling of the excitation shape tables
constexpr int excSize = 1024;   // excitation accumulator (codec samples)
constexpr int ringSize = 8192;
constexpr int pitchRingSize = 2048;
constexpr int historySize = 4096;
constexpr int maxSlots = 512;
constexpr int drySize = 8192;
} // namespace

// ---------------------------------------------------------------------------------------------

Engine::Engine()
{
    ring.assign (ringSize, 0.0f);
    pitchRing.assign (pitchRingSize, 0.0f);
    scratch.assign (ringSize, 0.0f);
    pitchScratch.assign (pitchRingSize, 0.0f);
    history.assign (historySize, History {});
    slots.assign (maxSlots, History {});
    excBuf.assign (excSize, 0.0f);
    dryDelay.assign (drySize, 0.0f);
}

void Engine::buildConfig (Config& cf, double r, int order)
{
    cf.rate = r;
    cf.order = order;
    cf.window = (int) std::lround (0.030 * r);
    cf.decim = r > 12000.0 ? 3 : 1;
    // the 8 kHz codec keeps the band up to ~3.6 kHz like the chip's recordings; steeper filter for it
    if (r < 12000.0) cf.down.prepare (hostRate, r, 0.9, 12);
    else cf.down.prepare (hostRate, r, 0.85, 8);
    cf.up.prepare (r, hostRate, 0.85, 8);
    cf.lpc.prepare (cf.window, order, r);
    cf.pitch.prepare (r / cf.decim, 50.0, 1000.0, 0.025);
    // measured on vowels: the chirp puts much of its energy outside the formants, the saw is bright at 22 kHz
    if (r < 12000.0) { cf.waveGain[0] = 2.6f; cf.waveGain[1] = 0.8f; cf.waveGain[2] = 0.9f; }
    else { cf.waveGain[0] = 1.45f; cf.waveGain[1] = 0.8f; cf.waveGain[2] = 0.5f; }

    // chirp: a 5 ms decaying sweep from 3.2 kHz to 400 Hz, in the spirit of the TI chip's chirp ROM
    {
        const double tc = 0.005;
        cf.chirpLen = (int) std::ceil (tc * r) + 1;
        cf.chirp.assign ((size_t) (cf.chirpLen * shapeOS + 2), 0.0f);
        const double f0 = 3200.0, ratio = 400.0 / 3200.0, lr = std::log (ratio);
        double mean = 0.0;
        for (int i = 0; i <= cf.chirpLen * shapeOS; ++i)
        {
            const double t = (double) i / shapeOS / r;
            if (t > tc) break;
            const double env = (1.0 - std::exp (-t / 0.0002)) * std::exp (-t / 0.0012);
            const double ph = 2.0 * M_PI * f0 * tc / lr * (std::pow (ratio, t / tc) - 1.0);
            cf.chirp[(size_t) i] = (float) (env * std::sin (ph));
            mean += cf.chirp[(size_t) i];
        }
        // remove DC with the same envelope shape, then unit energy at integer positions
        double envSum = 0.0;
        for (int i = 0; i <= cf.chirpLen * shapeOS; ++i)
        {
            const double t = (double) i / shapeOS / r;
            if (t > tc) break;
            envSum += (1.0 - std::exp (-t / 0.0002)) * std::exp (-t / 0.0012);
        }
        for (int i = 0; i <= cf.chirpLen * shapeOS; ++i)
        {
            const double t = (double) i / shapeOS / r;
            if (t > tc) break;
            cf.chirp[(size_t) i] -= (float) (mean / envSum * (1.0 - std::exp (-t / 0.0002)) * std::exp (-t / 0.0012));
        }
        double e = 0.0;
        for (int i = 0; i < cf.chirpLen; ++i) e += (double) cf.chirp[(size_t) (i * shapeOS)] * cf.chirp[(size_t) (i * shapeOS)];
        const float g = (float) (1.0 / std::sqrt (std::max (e, 1e-12)));
        for (auto& v : cf.chirp) v *= g;
    }
    // pulse: band-limited impulse (windowed sinc), flat spectrum like the LPC-10 excitation
    {
        const int d = 6;
        cf.pulseDelay = d;
        cf.pulseLen = 2 * d + 1;
        cf.pulse.assign ((size_t) (cf.pulseLen * shapeOS + 2), 0.0f);
        for (int i = 0; i <= cf.pulseLen * shapeOS; ++i)
        {
            const double x = (double) i / shapeOS - d;
            if (std::abs (x) >= d) continue;
            const double s = x == 0.0 ? 1.0 : std::sin (M_PI * 0.9 * x) / (M_PI * 0.9 * x);
            const double w = 0.5 + 0.5 * std::cos (M_PI * x / d);
            cf.pulse[(size_t) i] = (float) (s * w);
        }
        double e = 0.0;
        for (int i = 0; i < cf.pulseLen; ++i) e += (double) cf.pulse[(size_t) (i * shapeOS)] * cf.pulse[(size_t) (i * shapeOS)];
        const float g = (float) (1.0 / std::sqrt (e));
        for (auto& v : cf.pulse) v *= g;
    }
}

void Engine::prepare (double hr, int)
{
    hostRate = hr;
    buildConfig (cfg[0], 8000.0, 10);
    buildConfig (cfg[1], 22050.0, kMaxOrder);
    chipLpc.prepare (400, 10, 8000.0);
    // both configurations report the same latency so the host never sees it change
    double maxLat = 0.0;
    for (auto& cf : cfg)
    {
        const double step = hostRate / cf.rate;
        const double codecDelay = cf.down.halfWidth() / step + cf.up.halfWidth() + 2.0;
        maxLat = std::max (maxLat, codecDelay * step);
    }
    latency = (int) std::ceil (maxLat) + 1;
    for (auto& cf : cfg)
    {
        const double step = hostRate / cf.rate;
        cf.upDelay = latency / step;
        cf.latency = latency;
    }
    activeModel = prm.model;
    applyModel();
}

void Engine::applyModel()
{
    activeModel = prm.model;
    c = &cfg[activeModel == Model::HiFi ? 1 : 0];
    rate = c->rate;
    codecStep = hostRate / rate;
    reset();
}

void Engine::reset()
{
    if (c == nullptr) return;
    c->down.reset();
    c->up.reset();
    hostIn = hostOut = 0;
    nextCodecTime = 0.0;
    std::fill (ring.begin(), ring.end(), 0.0f);
    std::fill (pitchRing.begin(), pitchRing.end(), 0.0f);
    ringPos = pitchPos = 0;
    decimCount = 0;
    std::fill (std::begin (lpState), std::end (lpState), 0.0f);

    // pitch pre-filter: 2nd order Butterworth low-pass at 900 Hz (RBJ), plus a 60 Hz DC/rumble high-pass
    {
        const double w0 = 2.0 * M_PI * 900.0 / rate, cw = std::cos (w0), alpha = std::sin (w0) / (2.0 * 0.7071);
        const double a0 = 1.0 + alpha;
        lpCoef[0] = (float) ((1.0 - cw) / 2.0 / a0);
        lpCoef[1] = (float) ((1.0 - cw) / a0);
        lpCoef[2] = lpCoef[0];
        lpCoef[3] = (float) (-2.0 * cw / a0);
        lpCoef[4] = (float) ((1.0 - alpha) / a0);
    }

    framePhase = 1.0;
    lastDivIndex = -1;
    framePeriod = rate / std::max (1.0f, prm.rate);
    lastNote = noteAvg = 48.0f;
    pitchHistN = 0;
    wasVoiced = false;
    chip.reset();
    chipFrameAcc = 0.0;
    chipPeak = 0.0f;
    lastVoicedPeriod = 80;
    ghostCount = 0;
    dcIn = dcOut = 0.0f;
    inputHz = inputLevel = 0.0f;
    cur = Frame {};
    cur.note = 48.0f;
    start = target = cur;
    interpCount = interpLen = 1;
    interpSteps = 0;
    historyPos = historyCount = 0;
    frozenActive = false;
    numSlots = 0;
    for (auto& v : voices) v = Voice {};
    std::fill (excBuf.begin(), excBuf.end(), 0.0f);
    excPos = 0;
    std::fill (std::begin (lattice), std::end (lattice), 0.0f);
    deemph = 0.0f;
    zohLp = zohLp2 = 0.0f;
    zohCoef = (float) (1.0 - std::exp (-2.0 * M_PI * 12000.0 / hostRate));
    std::fill (dryDelay.begin(), dryDelay.end(), 0.0f);
    dryPos = 0;
    mixS = prm.mix;
    outS = dbToLin (prm.outputDb);
}

void Engine::setParams (const Params& p)
{
    const bool modeChanged = p.pitchMode != prm.pitchMode;
    prm = p;
    prm.rate = std::clamp (prm.rate, 1.0f, 250.0f);
    prm.tracking = std::clamp (prm.tracking, 0.0f, 1.0f);
    prm.noise = std::clamp (prm.noise, -1.0f, 1.0f);
    prm.smooth = std::clamp (prm.smooth, 0.0f, 1.0f);
    prm.mix = std::clamp (prm.mix, 0.0f, 1.0f);
    if (modeChanged) allNotesOff();
}

// ---------------------------------------------------------------------------------------------
// MIDI
// ---------------------------------------------------------------------------------------------

void Engine::noteOn (int note, float)
{
    Voice* v = nullptr;
    for (auto& vc : voices)
        if (vc.note == note) { v = &vc; break; }
    if (v == nullptr)
        for (auto& vc : voices)
            if (! vc.held && vc.amp <= 0.0f) { v = &vc; break; }
    if (v == nullptr)
    {
        v = &voices[0];
        for (auto& vc : voices)
            if (vc.age < v->age) v = &vc;
    }
    v->note = note;
    v->held = true;
    v->age = ++ageCounter;
}

void Engine::noteOff (int note)
{
    for (auto& v : voices)
        if (v.note == note) v.held = false;
}

void Engine::allNotesOff()
{
    for (auto& v : voices) v.held = false;
}

void Engine::pitchBend (float n) { bend = std::clamp (n, -1.0f, 1.0f); }

// ---------------------------------------------------------------------------------------------
// audio
// ---------------------------------------------------------------------------------------------

void Engine::process (const float* in, float* out, int n, const HostTime& t)
{
    if (c == nullptr) prepare (hostRate, n);
    if (prm.model != activeModel) applyModel();

    bpm = (t.valid && t.bpm > 1.0) ? t.bpm : 120.0;
    if (t.valid && t.playing) beat = t.ppq;

    const float mixT = prm.mix, outT = dbToLin (prm.outputDb);
    const float smoothK = 0.002f;
    const bool zoh = activeModel == Model::SpeakSpell;

    for (int i = 0; i < n; ++i)
    {
        const float x = in[i];
        dryDelay[(size_t) dryPos] = x;
        const float dry = dryDelay[(size_t) ((dryPos - latency) & (drySize - 1))];
        dryPos = (dryPos + 1) & (drySize - 1);

        c->down.push (x);
        ++hostIn;
        while (nextCodecTime + c->down.halfWidth() <= (double) (hostIn - 1))
        {
            const float xs = c->down.read (nextCodecTime);
            nextCodecTime += codecStep;
            c->up.push (codecSample (xs));
        }

        const double tc = (double) hostOut / codecStep - c->upDelay;
        ++hostOut;
        float wet;
        if (zoh)
        {
            // the chip's 8 kHz DAC: a staircase, images included; one gentle pole only tames the very top
            const float held = c->up.raw ((int64_t) std::floor (tc));
            zohLp += zohCoef * (held - zohLp);
            wet = zohLp;
        }
        else
        {
            wet = c->up.read (tc);
        }

        mixS += smoothK * (mixT - mixS);
        outS += smoothK * (outT - outS);
        out[i] = (dry * (1.0f - mixS) + wet * mixS) * outS;
    }
}

float Engine::noiseSample()
{
    if (activeModel == Model::SpeakSpell)
    {
        // 17-bit LFSR, +-1 like the chip's noise generator
        const uint32_t bit = (lfsr ^ (lfsr >> 3)) & 1u;
        lfsr = (lfsr >> 1) | (bit << 16);
        return (lfsr & 1u) ? 1.0f : -1.0f;
    }
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return ((float) (rng >> 8) * (1.0f / 8388608.0f) - 1.0f) * 1.7320508f;
}

void Engine::addShape (const std::vector<float>& shape, int len, double frac, float amp)
{
    for (int m = 0; m < len; ++m)
    {
        const double pos = (m + frac) * shapeOS;
        const int i = (int) pos;
        if (i + 1 >= (int) shape.size()) break;
        const float f = (float) (pos - i);
        const float v = shape[(size_t) i] + f * (shape[(size_t) i + 1] - shape[(size_t) i]);
        excBuf[(size_t) ((excPos + m) & (excSize - 1))] += amp * v;
    }
}

void Engine::renderVoices (float& oscOut)
{
    const bool track = prm.pitchMode == PitchMode::Track;
    const float atk = 1.0f - std::exp (-1.0f / (0.003f * (float) rate));
    const float rel = 1.0f - std::exp (-1.0f / (0.040f * (float) rate));
    const bool twin = prm.detune > 0.5f;
    const float detuneRatio = std::exp2 (prm.detune * 0.5f / 1200.0f);
    const float bendSemis = bend * prm.bendRange;
    const float maxHz = (float) rate * 0.45f;

    if (track)
    {
        voices[0].held = true;
        for (int v = 1; v < kMaxVoices; ++v) voices[v].held = false;
    }

    float power = 0.0f;
    for (auto& v : voices)
    {
        const float target = v.held ? 1.0f : 0.0f;
        v.amp += (target - v.amp) * (target > v.amp ? atk : rel);
        if (! v.held && v.amp < 1e-4f) v.amp = 0.0f;
        power += v.amp * v.amp;
    }
    const float norm = 1.0f / std::sqrt (std::max (1.0f, power));
    const float twinGain = twin ? 0.70710678f : 1.0f;

    float direct = 0.0f;
    for (int vi = 0; vi < kMaxVoices; ++vi)
    {
        auto& v = voices[vi];
        if (v.amp <= 0.0f) continue;
        float note;
        if (track)
            note = 48.0f + (cur.note - 48.0f) * prm.tracking + prm.pitch;
        else
            note = (float) v.note + bendSemis + prm.pitch + (cur.note - noteAvg) * prm.tracking;
        const float hz = std::clamp (noteToHz (note), 20.0f, maxHz);
        if (vi == 0) lastNoteHz = hz;
        const float amp = v.amp * norm * twinGain * c->waveGain[(int) prm.wave];

        for (int o = 0; o < (twin ? 2 : 1); ++o)
        {
            auto& os = v.osc[o];
            const float f = twin ? (o == 0 ? hz / detuneRatio : hz * detuneRatio) : hz;
            if (prm.wave == Wave::Saw)
            {
                const double inc = f / rate;
                os.phase += inc;
                if (os.phase >= 1.0) os.phase -= 1.0;
                const float s = (float) (2.0 * os.phase - 1.0) - polyBlep (os.phase, inc);
                direct += amp * s * 1.7320508f;
                continue;
            }
            const auto& shape = prm.wave == Wave::Chirp ? c->chirp : c->pulse;
            const int len = prm.wave == Wave::Chirp ? c->chirpLen : c->pulseLen;
            {
                const double inc = f / rate;
                os.phase += inc;
                if (os.phase >= 1.0)
                {
                    os.phase -= 1.0;
                    const double frac = os.phase / inc;   // samples since the pulse, 0..1
                    addShape (shape, len, frac, amp * (float) std::sqrt (1.0 / inc));
                }
            }
        }
    }

    const float fromBuf = excBuf[(size_t) excPos];
    excBuf[(size_t) excPos] = 0.0f;
    excPos = (excPos + 1) & (excSize - 1);
    oscOut = fromBuf + direct;
}

float Engine::codecSample (float x)
{
    if (activeModel == Model::SpeakSpell) return chipSample (x);

    // analysis buffers
    ring[(size_t) (ringPos & (ringSize - 1))] = x;
    ++ringPos;
    {
        const float y = lpCoef[0] * x + lpState[0];
        lpState[0] = lpCoef[1] * x - lpCoef[3] * y + lpState[1];
        lpState[1] = lpCoef[2] * x - lpCoef[4] * y;
        if (++decimCount >= c->decim)
        {
            decimCount = 0;
            pitchRing[(size_t) (pitchPos & (pitchRingSize - 1))] = y;
            ++pitchPos;
        }
    }

    // frame clock
    beat += bpm / (60.0 * rate);
    bool due = false;
    if (prm.sync > 0)
    {
        const double div = syncDivBeats (prm.sync);
        const int64_t idx = (int64_t) std::floor (beat / div);
        framePeriod = std::max (div * 60.0 / bpm * rate, 0.002 * rate);
        if (idx != lastDivIndex)
        {
            due = true;
            lastDivIndex = idx;
        }
    }
    else
    {
        lastDivIndex = -1;
        framePeriod = rate / prm.rate;
        framePhase += prm.rate / rate;
        if (framePhase >= 1.0)
        {
            framePhase -= std::floor (framePhase);
            due = true;
        }
    }
    if (due) analyzeFrame();

    // parameter interpolation between frames
    if (interpCount < interpLen)
    {
        ++interpCount;
        float a = (float) interpCount / (float) interpLen;
        if (interpSteps > 0) a = std::floor (a * interpSteps + 1e-4f) / interpSteps;
        for (int i = 1; i <= c->order; ++i) cur.k[i] = start.k[i] + a * (target.k[i] - start.k[i]);
        cur.gain = start.gain + a * (target.gain - start.gain);
        cur.note = start.note + a * (target.note - start.note);
        cur.voiced = start.voiced + a * (target.voiced - start.voiced);
    }

    // excitation
    float osc = 0.0f;
    renderVoices (osc);
    const float vm = cur.voiced;
    float a = prm.noise >= 0.0f ? vm * (1.0f - prm.noise) : vm + (1.0f - vm) * (-prm.noise);
    a = std::clamp (a, 0.0f, 1.0f);
    const float e = std::sqrt (a) * osc + std::sqrt (1.0f - a) * noiseSample();

    // all-pole lattice
    float f = e * cur.gain;
    for (int i = c->order; i >= 1; --i)
    {
        f -= cur.k[i] * lattice[i - 1];
        lattice[i] = lattice[i - 1] + cur.k[i] * f;
    }
    if (std::abs (f) < 1e-20f) f = 0.0f;
    lattice[0] = f;

    float y = f + 0.9375f * deemph;
    if (std::abs (y) < 1e-20f) y = 0.0f;
    deemph = y;

    // soft limit
    const float ay = std::abs (y);
    if (ay > 0.7f) y = std::copysign (0.7f + 0.3f * std::tanh ((ay - 0.7f) / 0.3f), y);
    return y;
}

bool Engine::analyzeVoice (LpcResult& res, float& f0Out)
{
    const int w = c->window;
    for (int i = 0; i < w; ++i)
        scratch[(size_t) i] = ring[(size_t) ((ringPos - w + i) & (ringSize - 1))];
    c->lpc.analyze (scratch.data(), res);

    const int pw = c->pitch.needed();
    for (int i = 0; i < pw; ++i)
        pitchScratch[(size_t) i] = pitchRing[(size_t) ((pitchPos - pw + i) & (pitchRingSize - 1))];
    PitchResult pr;
    c->pitch.analyze (pitchScratch.data(), pr);

    const bool loud = res.rms > dbToLin (prm.gateDb);
    lastAperiodicity = pr.f0 > 0.0f ? pr.aperiodicity : 1.0f;
    const bool periodic = pr.f0 > 0.0f && pr.aperiodicity < (wasVoiced ? 0.35f : 0.25f);
    const bool voiced = loud && periodic && res.lowRatio > 0.2f;
    wasVoiced = voiced;
    inputLevel = res.rms;
    const double periodSec = framePeriod / rate;

    f0Out = 0.0f;
    if (voiced)
    {
        pitchHist[pitchHistN % 3] = pr.f0;
        ++pitchHistN;
        float f0 = pr.f0;
        if (pitchHistN >= 3)
        {
            float a = pitchHist[0], b = pitchHist[1], cc = pitchHist[2];
            f0 = std::max (std::min (a, b), std::min (std::max (a, b), cc));   // median of 3
        }
        inputHz = f0;
        f0Out = f0;
        lastNote = 69.0f + 12.0f * std::log2 (f0 / 440.0f);
        noteAvg += (lastNote - noteAvg) * (float) std::min (1.0, periodSec / 0.5);
    }
    else
    {
        inputHz = 0.0f;
        pitchHistN = 0;
    }
    return voiced;
}

void Engine::applyFreeze (float* k, int* chipKIdx, float& voiced)
{
    // history for the freeze loop
    {
        auto& h = history[(size_t) historyPos];
        std::memcpy (h.k, k, sizeof (h.k));
        std::memcpy (h.chipK, chipKIdx, sizeof (h.chipK));
        h.voiced = voiced;
        h.beat = beat;
        historyPos = (historyPos + 1) % historySize;
        historyCount = std::min (historyCount + 1, historySize);
    }

    if (prm.freeze)
    {
        if (! frozenActive || freezeLenBeats (prm.freezeLen) != freezeBeats) beginFreeze();
    }
    else
    {
        frozenActive = false;
    }
    if (frozenActive && numSlots > 0)
    {
        int s = 0;
        if (numSlots > 1 && freezeBeats > 0.0)
        {
            double ph = std::fmod (beat, freezeBeats);
            if (ph < 0.0) ph += freezeBeats;
            s = std::clamp ((int) (ph / freezeBeats * numSlots), 0, numSlots - 1);
        }
        freezeSlot = s;
        std::memcpy (k, slots[(size_t) s].k, sizeof (float) * (kMaxOrder + 1));
        std::memcpy (chipKIdx, slots[(size_t) s].chipK, sizeof (int) * 10);
        voiced = slots[(size_t) s].voiced;
    }
}

void Engine::writeDisplay (const float* k, float gain, bool voiced)
{
    dispSeq.fetch_add (1, std::memory_order_acq_rel);
    std::memcpy (disp.k, k, sizeof (disp.k));
    disp.order = c->order;
    disp.gain = gain;
    disp.level = inputLevel;
    disp.pitchHz = lastNoteHz;
    disp.inputHz = inputHz;
    disp.voiced = voiced;
    disp.frozen = frozenActive;
    disp.freezeSlot = freezeSlot;
    disp.freezeSlots = frozenActive ? numSlots : 0;
    ++disp.frameCount;
    dispSeq.fetch_add (1, std::memory_order_release);
}

void Engine::analyzeFrame()
{
    LpcResult res;
    float f0 = 0.0f;
    const bool voiced = analyzeVoice (res, f0);
    const bool loud = res.rms > dbToLin (prm.gateDb);

    Frame fr {};
    for (int i = 1; i <= c->order; ++i) fr.k[i] = res.k[i];
    fr.gain = loud ? std::sqrt (std::max (res.residual, 0.0f)) : 0.0f;
    fr.note = lastNote;
    fr.voiced = voiced ? 1.0f : 0.0f;
    int dummy[10] {};
    applyFreeze (fr.k, dummy, fr.voiced);

    start = cur;
    target = fr;
    interpCount = 0;
    interpLen = std::max (1, (int) std::lround (prm.smooth * framePeriod));
    interpSteps = 0;
    writeDisplay (fr.k, fr.gain, fr.voiced > 0.5f);
}

// ---------------------------------------------------------------------------------------------
// Speak & Spell: real-time encoder feeding the TMC0281 emulation
// ---------------------------------------------------------------------------------------------

namespace
{
int nearestIndex (const int* table, int count, float value)
{
    int best = 0;
    float bd = 1e30f;
    for (int i = 0; i < count; ++i)
    {
        const float d = std::abs ((float) table[i] - value);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}
} // namespace

void Engine::encodeChipFrame()
{
    const auto& T = chip.tables();

    // length of the frame that starts now: 200 samples = 25 ms at 40 frames/s, or up to the next beat division
    if (prm.sync > 0)
    {
        const double div = syncDivBeats (prm.sync);
        const double samplesPerBeat = 60.0 / bpm * rate;
        double next = (std::floor (beat / div + 1e-9) + 1.0) * div;
        double len = (next - beat) * samplesPerBeat;
        if (len < 0.25 * div * samplesPerBeat) len += div * samplesPerBeat;   // too close: skip to the one after
        framePeriod = std::max (8.0, len);
    }
    else
    {
        chipFrameAcc += rate / prm.rate;
        const double len = std::floor (chipFrameAcc);
        chipFrameAcc -= len;
        framePeriod = std::max (8.0, len);
    }
    chip.setFrameLength ((int) framePeriod);

    LpcResult live;
    float f0 = 0.0f;
    analyzeVoice (live, f0);   // pitch tracking, level, display state

    // coefficients from a 50 ms pre-emphasised Hamming window, as the usual TI-format encoders do
    LpcResult res;
    for (int i = 0; i < 400; ++i)
        scratch[(size_t) i] = ring[(size_t) ((ringPos - 400 + i) & (ringSize - 1))];
    chipLpc.analyze (scratch.data(), res);
    const bool loud = live.rms > dbToLin (prm.gateDb);
    // voicing as in those encoders: unvoiced when k1 >= 0.3 (hiss dominates), plus clearly aperiodic frames
    bool voiced = loud && res.k[1] < 0.3f && lastAperiodicity < 0.45f;
    if (prm.noise >= 0.999f) voiced = false;   // full NOISE: whisper, exactly as the chip does unvoiced frames

    // coefficients: nearest value of each ROM table (k1..k4 always, k5..k10 only matter when voiced)
    int kIdx[10];
    for (int i = 0; i < 10; ++i)
        kIdx[i] = nearestIndex (T.k[i], 1 << T.kBits[i], res.k[i + 1] * 512.0f);
    float kf[kMaxOrder + 1] {};
    float vflag = voiced ? 1.0f : 0.0f;
    applyFreeze (kf, kIdx, vflag);   // kf unused by the chip, kept for the history layout
    voiced = vflag > 0.5f;

    // energy: residual RMS in 16-bit units ~ 60 x energy table value (the chirp's level through the
    // chip's scaling), normalised so the loudest recent frames land near the top of the table,
    // the way TI's recordings were mastered
    ChipFrame f {};
    const float resid = std::sqrt (std::max (res.residual, 0.0f));
    const double periodSec = framePeriod / rate;
    if (loud && resid > 0.0f)
    {
        // floor: quiet input is not pushed up to full level (about -50 dBFS of residual)
        chipPeak = std::max ({ resid, chipPeak * (float) std::exp (-periodSec / 3.0), 0.003f });
        const float norm = resid / std::max (chipPeak, 1e-6f);   // 0..1
        const float target = norm * 86.0f * 1.12f;            // peak a little above E=86: index 14, sometimes clipping
        int best = 0;
        float bd = 1e30f;
        for (int e = 2; e <= 14; ++e)
        {
            const float d = std::abs (std::log ((float) T.energy[e]) - std::log (std::max (target, 0.01f)));
            if (d < bd) { bd = d; best = e; }
        }
        f.energy = target < 0.5f * T.energy[2] ? 0 : best;
    }
    else
    {
        f.energy = 0;
    }

    // pitch: tracked (or fixed) note, transposed; snapped to the ROM pitch table when it is in range
    float note = 48.0f + (lastNote - 48.0f) * prm.tracking + prm.pitch;
    float hz = noteToHz (note);
    int period = (int) std::lround (rate / std::max (hz, 16.0f));
    if (period >= T.pitch[1] && period <= T.pitch[31])
        period = T.pitch[nearestIndex (T.pitch + 1, 31, (float) period) + 1];
    period = std::clamp (period, 4, 511);
    if (voiced) lastVoicedPeriod = period;
    f.pitch = voiced ? period : 0;
    std::memcpy (f.k, kIdx, sizeof (kIdx));
    chipFrame = f;
    chip.loadFrame (f, prm.smooth < 0.5f);

    // display: the coefficients the chip is heading for
    float dk[kMaxOrder + 1] {};
    for (int i = 0; i < 10; ++i) dk[i + 1] = (float) T.k[i][kIdx[i]] / 512.0f;
    writeDisplay (dk, f.energy > 0 ? (float) T.energy[f.energy] / 86.0f * 0.25f : 0.0f, voiced);
}

int Engine::chipExcitation()
{
    const bool track = prm.pitchMode == PitchMode::Track;
    const auto& T = chip.tables();
    const bool twin = prm.detune > 0.5f;
    const float detuneRatio = std::exp2 (prm.detune * 0.5f / 1200.0f);

    auto shape = [&] (int count, int period) -> float
    {
        if (prm.wave == Wave::Chirp) return (float) chip.chirp (count);
        if (prm.wave == Wave::Pulse) return count == 0 ? 245.0f : 0.0f;   // same energy per period as the chirp
        const float p = (float) std::max (period, 1);
        return std::sqrt (3.0f * 60000.0f / p) * (1.0f - 2.0f * (float) count / p);
    };
    auto step = [&] (Osc& o, int period)
    {
        ++o.counter;
        if (o.counter >= period || chip.pitchZero()) o.counter = 0;
        o.counter &= 0x1FF;
    };

    // voiced part
    float voicedExc = 0.0f;
    bool exact = false;
    int exactValue = 0;
    if (track)
    {
        const int p = chip.currentPitch();
        if (! twin && prm.wave == Wave::Chirp)
        {
            exact = true;   // the chip's own pitch counter: bit-exact path
            exactValue = chip.chirp (chip.pitchCount());
        }
        else if (! twin)
        {
            voicedExc = shape (chip.pitchCount(), p);
        }
        else
        {
            auto& v = voices[0];
            const int pa = std::max (1, (int) std::lround (p * detuneRatio));
            const int pb = std::max (1, (int) std::lround (p / detuneRatio));
            voicedExc = 0.70710678f * (shape (v.osc[0].counter, pa) + shape (v.osc[1].counter, pb));
            step (v.osc[0], pa);
            step (v.osc[1], pb);
        }
    }
    else
    {
        const float atk = 1.0f - std::exp (-1.0f / (0.003f * (float) rate));
        const float rel = 1.0f - std::exp (-1.0f / (0.040f * (float) rate));
        float power = 0.0f;
        for (auto& v : voices)
        {
            const float target = v.held ? 1.0f : 0.0f;
            v.amp += (target - v.amp) * (target > v.amp ? atk : rel);
            if (! v.held && v.amp < 1e-4f) v.amp = 0.0f;
            power += v.amp * v.amp;
        }
        const float norm = 1.0f / std::sqrt (std::max (1.0f, power));
        const float bendSemis = bend * prm.bendRange;
        int vi = 0;
        for (auto& v : voices)
        {
            if (v.amp <= 0.0f) { ++vi; continue; }
            const float note = (float) v.note + bendSemis + prm.pitch + (lastNote - noteAvg) * prm.tracking;
            const float hz = std::clamp (noteToHz (note), 16.0f, (float) rate * 0.45f);
            if (vi == 0 || lastNoteHz <= 0.0f) lastNoteHz = hz;
            const float amp = v.amp * norm * (twin ? 0.70710678f : 1.0f);
            for (int o = 0; o < (twin ? 2 : 1); ++o)
            {
                const float f = twin ? (o == 0 ? hz / detuneRatio : hz * detuneRatio) : hz;
                const int period = std::clamp ((int) std::lround (rate / f), 2, 511);   // whole samples, like the chip
                voicedExc += amp * shape (v.osc[o].counter, period);
                step (v.osc[o], period);
            }
            ++vi;
        }
    }
    if (track) lastNoteHz = chip.currentPitch() > 0 ? (float) rate / (float) chip.currentPitch() : lastNoteHz;

    // unvoiced frames buzz too when NOISE < 0 (with the last voiced pitch)
    if (! chip.voiced())
    {
        const float noiseV = (float) chip.noise();
        if (prm.noise < 0.0f)
        {
            const float a = -prm.noise;
            float buzz = track ? shape (ghostCount, lastVoicedPeriod) : voicedExc;
            if (track)
            {
                ++ghostCount;
                if (ghostCount >= lastVoicedPeriod) ghostCount = 0;
            }
            return (int) std::lround (std::sqrt (1.0f - a) * noiseV + std::sqrt (a) * buzz);
        }
        return chip.noise();
    }
    const float v = exact ? (float) exactValue : voicedExc;
    if (prm.noise > 0.0f)
    {
        const float a = prm.noise;
        return (int) std::lround (std::sqrt (1.0f - a) * v + std::sqrt (a) * (float) chip.noise());
    }
    return exact ? exactValue : (int) std::lround (v);
    (void) T;
}

float Engine::chipSample (float x)
{
    ring[(size_t) (ringPos & (ringSize - 1))] = x;
    ++ringPos;
    {
        const float y = lpCoef[0] * x + lpState[0];
        lpState[0] = lpCoef[1] * x - lpCoef[3] * y + lpState[1];
        lpState[1] = lpCoef[2] * x - lpCoef[4] * y;
        pitchRing[(size_t) (pitchPos & (pitchRingSize - 1))] = y;
        ++pitchPos;
    }
    beat += bpm / (60.0 * rate);

    if (chip.wantsFrame()) encodeChipFrame();
    chip.beginSample();
    const int exc = std::clamp (chipExcitation(), -512, 511);
    const int out = chip.endSample (exc);

    // the speaker is AC coupled: remove the DC of the chirp/lattice
    const float y = (float) out / 5800.0f;   // chip full scale at -9 dBFS: the chip output is normalised, this sits near usual levels
    dcOut = y - dcIn + 0.9985f * dcOut;
    dcIn = y;
    return dcOut;
}

void Engine::beginFreeze()
{
    frozenActive = true;
    freezeBeats = freezeLenBeats (prm.freezeLen);
    const int newest = (historyPos - 1 + historySize) % historySize;
    if (historyCount == 0)
    {
        numSlots = 0;
        frozenActive = false;
        return;
    }
    if (freezeBeats <= 0.0)
    {
        numSlots = 1;
        slots[0] = history[(size_t) newest];
        return;
    }
    const double frameBeats = framePeriod / rate * bpm / 60.0;
    numSlots = std::clamp ((int) std::lround (freezeBeats / std::max (frameBeats, 1e-6)), 1, maxSlots);
    for (int s = 0; s < numSlots; ++s) slots[(size_t) s].voiced = -1.0f;

    const double now = history[(size_t) newest].beat;
    for (int i = 0; i < historyCount; ++i)
    {
        const auto& h = history[(size_t) ((newest - i + historySize) % historySize)];
        const double age = now - h.beat;
        if (age >= freezeBeats || age < 0.0) break;
        double ph = std::fmod (h.beat, freezeBeats);
        if (ph < 0.0) ph += freezeBeats;
        const int s = std::clamp ((int) (ph / freezeBeats * numSlots), 0, numSlots - 1);
        if (slots[(size_t) s].voiced < 0.0f) slots[(size_t) s] = h;
    }
    // fill gaps with the previous filled slot (cyclically)
    int firstFilled = -1;
    for (int s = 0; s < numSlots; ++s)
        if (slots[(size_t) s].voiced >= 0.0f) { firstFilled = s; break; }
    if (firstFilled < 0)
    {
        numSlots = 1;
        slots[0] = history[(size_t) newest];
        return;
    }
    for (int j = 1; j < numSlots; ++j)
    {
        const int s = (firstFilled + j) % numSlots;
        const int p = (s - 1 + numSlots) % numSlots;
        if (slots[(size_t) s].voiced < 0.0f) slots[(size_t) s] = slots[(size_t) p];
    }
}

bool Engine::readDisplay (Display& d) const
{
    const uint32_t s0 = dispSeq.load (std::memory_order_acquire);
    if (s0 & 1u) return false;
    d = disp;
    std::atomic_thread_fence (std::memory_order_acquire);
    return dispSeq.load (std::memory_order_relaxed) == s0;
}

} // namespace speak
