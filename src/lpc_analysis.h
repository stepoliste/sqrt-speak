#pragma once
// Frame analysis for the pitch-excited LPC codec: autocorrelation LPC (Levinson-Durbin,
// reflection coefficients for a lattice filter), YIN pitch and a voiced/unvoiced decision.
// Plain C++17, allocation only in prepare().
#include <vector>

namespace speak
{

constexpr int kMaxOrder = 24;

struct LpcResult
{
    float k[kMaxOrder + 1] {};   // reflection coefficients k[1..order], |k| < 1
    float residual = 0.0f;       // prediction error power (per sample) of the pre-emphasised frame
    float rms = 0.0f;            // RMS of the raw frame
    float lowRatio = 0.0f;       // r1/r0 of the raw frame: near 1 for vowels, low or negative for hiss
};

// Levinson-Durbin on autocorrelation r[0..order]. A(z) = 1 + sum a_i z^-i.
// Returns the final error power; k receives the reflection coefficients (same convention
// as the synthesis lattice in lpc_engine.cpp).
float levinson (const double* r, int order, float* k);

class LpcAnalyzer
{
public:
    void prepare (int windowLength, int order, double rate);
    // x: the newest windowLength samples, oldest first.
    void analyze (const float* x, LpcResult& out);
    int window() const { return n; }

private:
    int n = 0, order = 10;
    std::vector<float> win, buf;
    std::vector<double> lag;
};

struct PitchResult
{
    float f0 = 0.0f;            // Hz, 0 if nothing found
    float aperiodicity = 1.0f;  // YIN d'(tau) at the chosen lag: 0 = perfectly periodic
};

// YIN on a low-passed, decimated copy of the signal.
class PitchTracker
{
public:
    void prepare (double rate, double minHz = 50.0, double maxHz = 1000.0, double windowSec = 0.025);
    // x: the newest needed() samples, oldest first.
    void analyze (const float* x, PitchResult& out);
    int needed() const { return w + maxLag + 1; }

private:
    double rate = 8000.0;
    int w = 200, minLag = 8, maxLag = 160;
    std::vector<float> d;
};

} // namespace speak
