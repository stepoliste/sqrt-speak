#pragma once
// SQRT speak: real-time pitch-excited LPC codec effect.
//
//   input ─► resample to codec rate ─► frame analysis every 1/RATE s (or synced to the beat):
//            pitch (YIN), volume, voiced/unvoiced, reflection coefficients (formants)
//                                   │      (optional freeze: formants loop in sync with the beat)
//                                   ▼
//   pitch source (tracked input, or MIDI notes) ─► oscillator(s) ─┐
//   noise ────────────────────────────────────────────────────────┴─► lattice all-pole filter
//                                                                     ─► de-emphasis ─► resample up
//
// Three models: Speak & Spell (the frames are encoded in real time into the parameters of the
// TMC0281 chip and played by an integer emulation of it, see tms_chip.h), LPC-10 style (8 kHz,
// 10 poles, unquantised, float) and Hi-Fi (22.05 kHz, 24 poles, a clean vocoder).
// Plain C++17, no allocation after prepare().
#include "lpc_analysis.h"
#include "resampler.h"
#include "tms_chip.h"
#include <atomic>
#include <cstdint>
#include <vector>

namespace speak
{

enum class Model { SpeakSpell = 0, LPC10 = 1, HiFi = 2 };
enum class Wave { Chirp = 0, Pulse = 1, Saw = 2 };
enum class PitchMode { Track = 0, Midi = 1 };

constexpr int kNumModels = 3;
constexpr int kNumWaves = 3;
constexpr int kMaxVoices = 8;

// RATE sync divisions (index 0 = off, free rate in Hz)
constexpr int kNumSyncDivs = 12;
const char* syncDivName (int index);
double syncDivBeats (int index);

// Freeze loop lengths (index 0 = hold a single frame)
constexpr int kNumFreezeLens = 7;
const char* freezeLenName (int index);
double freezeLenBeats (int index);

struct Params
{
    Model model = Model::SpeakSpell;
    Wave wave = Wave::Chirp;
    PitchMode pitchMode = PitchMode::Track;
    float pitch = 0.0f;       // semitones, -24..24
    float tracking = 1.0f;    // 0 = monotone (fixed note), 1 = follows the input's intonation
    float detune = 0.0f;      // cents, 0..100: a second oscillator per voice, spread +-detune/2
    float noise = 0.0f;       // -1..1: <0 buzzes the consonants too, 0 natural, >0 breath/whisper
    float rate = 40.0f;       // frames per second, 2..250 (40 = the chip's 25 ms frames)
    int sync = 0;             // 0 = free, otherwise a beat division (syncDivBeats)
    float smooth = 1.0f;      // 0 = parameters jump each frame (sample & hold), 1 = glide over the frame
    bool freeze = false;      // formants (and voicing) frozen, pitch and volume stay live
    int freezeLen = 0;        // 0 = hold one frame, else loop the last N beats, locked to the beat
    float gateDb = -60.0f;    // frames below this level are silent
    float bendRange = 2.0f;   // semitones
    float mix = 1.0f;         // dry/wet
    float outputDb = 0.0f;
};

struct HostTime
{
    bool valid = false;
    bool playing = false;
    double bpm = 120.0;
    double ppq = 0.0;   // quarter notes at the first sample of the block
};

// What the GUI shows, written once per frame by the audio thread.
struct Display
{
    float k[kMaxOrder + 1] {};
    int order = 10;
    float gain = 0.0f;       // excitation gain (linear)
    float level = 0.0f;      // input frame RMS
    float pitchHz = 0.0f;    // pitch the oscillator plays (first voice)
    float inputHz = 0.0f;    // tracked input pitch (0 = unvoiced)
    bool voiced = false;
    bool frozen = false;
    int freezeSlot = 0, freezeSlots = 0;
    uint32_t frameCount = 0;
};

class Engine
{
public:
    Engine();
    void prepare (double hostRate, int maxBlock);
    void reset();
    void setParams (const Params& p);
    const Params& params() const { return prm; }

    void noteOn (int note, float velocity);
    void noteOff (int note);
    void allNotesOff();
    void pitchBend (float normalised);   // -1..1

    // Mono in/out at the host rate; in and out may alias.
    void process (const float* in, float* out, int numSamples, const HostTime& time);

    int latencySamples() const { return latency; }
    double codecRate() const { return rate; }
    bool readDisplay (Display& d) const;   // false if the audio thread was writing

private:
    struct Config
    {
        double rate;
        int order;
        int window;
        int decim;
        Resampler down, up;
        LpcAnalyzer lpc;
        PitchTracker pitch;
        std::vector<float> chirp, pulse;   // excitation shapes at this rate, oversampled
        int chirpLen = 0, pulseLen = 0, pulseDelay = 0;
        float waveGain[kNumWaves] { 1.0f, 1.0f, 1.0f };   // evens out the loudness of the three waves
        int latency = 0;
        double upDelay = 0;
    };
    struct Frame
    {
        float k[kMaxOrder + 1];
        float gain;
        float note;       // MIDI note of the tracked pitch (held through unvoiced frames)
        float voiced;     // 0..1
    };
    struct History
    {
        float k[kMaxOrder + 1];
        int chipK[10];
        float voiced;
        double beat;
    };
    struct Osc
    {
        double phase = 0.0;
        int counter = 0;
    };
    struct Voice
    {
        int note = -1;
        bool held = false;
        float amp = 0.0f;
        uint32_t age = 0;
        Osc osc[2];
    };

    void buildConfig (Config& c, double codecRate, int order);
    void applyModel();
    float codecSample (float x);
    void analyzeFrame();
    void beginFreeze();
    // Speak & Spell model: chip emulation driven by a real-time encoder
    float chipSample (float x);
    void encodeChipFrame();
    bool analyzeVoice (LpcResult& res, float& f0);   // shared LPC + pitch + voicing, returns voiced
    void applyFreeze (float* k, int* chipK, float& voiced);
    void writeDisplay (const float* k, float gain, bool voiced);
    int chipExcitation();
    void renderVoices (float& oscOut);
    void addShape (const std::vector<float>& shape, int len, double frac, float amp);
    float noiseSample();

    Params prm;
    Model activeModel = Model::SpeakSpell;
    double hostRate = 44100.0;
    Config cfg[2];   // 0 = 8 kHz, 1 = 22.05 kHz
    Config* c = nullptr;
    double rate = 8000.0;
    int latency = 0;

    // resampler clocks
    int64_t hostIn = 0, hostOut = 0;
    double nextCodecTime = 0.0;   // in host samples
    double codecStep = 1.0;       // host samples per codec sample

    // analysis buffers (codec rate)
    std::vector<float> ring, pitchRing;
    int64_t ringPos = 0, pitchPos = 0;
    int decimCount = 0;
    float lpState[4] {};
    float lpCoef[5] {};
    std::vector<float> scratch, pitchScratch;

    // frame clock
    double beat = 0.0, bpm = 120.0;
    double framePhase = 1.0;
    int64_t lastDivIndex = -1;
    double framePeriod = 200.0;   // codec samples

    // analysis state
    float lastNote = 48.0f, noteAvg = 48.0f;
    float pitchHist[3] { 0, 0, 0 };
    int pitchHistN = 0;
    bool wasVoiced = false;
    float inputHz = 0.0f, inputLevel = 0.0f;

    // interpolation
    Frame cur {}, start {}, target {};
    int interpCount = 0, interpLen = 1, interpSteps = 0;

    // freeze
    std::vector<History> history;
    int historyPos = 0, historyCount = 0;
    std::vector<History> slots;
    int numSlots = 0, freezeSlot = 0;
    bool frozenActive = false, freezeRequested = false;
    double freezeBeats = 0.0;

    // synthesis
    Voice voices[kMaxVoices];
    uint32_t ageCounter = 0;
    float bend = 0.0f;
    std::vector<float> excBuf;
    int excPos = 0;
    float lattice[kMaxOrder + 1] {};
    float deemph = 0.0f;
    uint32_t lfsr = 0x1u, rng = 22222u;
    float normGain = 1.0f;
    float zohLp = 0.0f, zohLp2 = 0.0f, zohCoef = 0.5f;
    float lastNoteHz = 0.0f;

    // Speak & Spell chip
    TmsChip chip;
    LpcAnalyzer chipLpc;          // 50 ms window (two frames), like the python_wizard / BlueWizard encoders
    float lastAperiodicity = 1.0f;
    ChipFrame chipFrame;
    double chipFrameAcc = 0.0;
    float chipPeak = 0.0f;        // slow peak of the residual level, for the 4-bit energy (like TI normalised its recordings)
    int lastVoicedPeriod = 80;
    int ghostCount = 0;           // voiced excitation counter used when NOISE < 0 buzzes unvoiced frames
    float dcIn = 0.0f, dcOut = 0.0f;

    // output
    std::vector<float> dryDelay;
    int dryPos = 0;
    float mixS = 1.0f, outS = 1.0f;

    // display (seqlock)
    mutable std::atomic<uint32_t> dispSeq { 0 };
    Display disp;
};

} // namespace speak
