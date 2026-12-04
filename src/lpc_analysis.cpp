#include "lpc_analysis.h"
#include <algorithm>
#include <cmath>

namespace speak
{

float levinson (const double* r, int order, float* k)
{
    double a[kMaxOrder + 1] {}, tmp[kMaxOrder + 1] {};
    for (int i = 0; i <= order; ++i) k[i] = 0.0f;
    double err = r[0];
    if (! (err > 1e-12)) return 0.0f;
    a[0] = 1.0;
    for (int i = 1; i <= order; ++i)
    {
        double acc = r[i];
        for (int j = 1; j < i; ++j) acc += a[j] * r[i - j];
        double ki = -acc / err;
        ki = std::clamp (ki, -0.9995, 0.9995);
        k[i] = (float) ki;
        for (int j = 1; j < i; ++j) tmp[j] = a[j] + ki * a[i - j];
        for (int j = 1; j < i; ++j) a[j] = tmp[j];
        a[i] = ki;
        err *= (1.0 - ki * ki);
        if (err <= 1e-14) { err = 1e-14; break; }
    }
    return (float) err;
}

void LpcAnalyzer::prepare (int windowLength, int ord, double rate)
{
    n = windowLength;
    order = std::min (ord, kMaxOrder);
    win.resize ((size_t) n);
    buf.resize ((size_t) n);
    double sumSq = 0.0;
    for (int i = 0; i < n; ++i)
    {
        win[(size_t) i] = (float) (0.54 - 0.46 * std::cos (2.0 * M_PI * i / (n - 1)));
        sumSq += (double) win[(size_t) i] * win[(size_t) i];
    }
    // normalise so that r[0] is a mean power per sample
    const float norm = (float) std::sqrt (n / sumSq);
    for (auto& w : win) w *= norm;
    // Gaussian lag window: about 60 Hz of bandwidth expansion, keeps formant peaks finite
    lag.resize ((size_t) kMaxOrder + 1);
    const double bw = 60.0 / rate;
    for (int i = 0; i <= kMaxOrder; ++i)
        lag[(size_t) i] = std::exp (-0.5 * std::pow (2.0 * M_PI * bw * i, 2.0));
}

void LpcAnalyzer::analyze (const float* x, LpcResult& out)
{
    // raw statistics
    double e0 = 0.0, e1 = 0.0;
    for (int i = 0; i < n; ++i)
    {
        e0 += (double) x[i] * x[i];
        if (i > 0) e1 += (double) x[i] * x[i - 1];
    }
    out.rms = (float) std::sqrt (e0 / n);
    out.lowRatio = e0 > 1e-12 ? (float) (e1 / e0) : 0.0f;

    // pre-emphasis + window
    float prev = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        const float y = x[i] - 0.9375f * prev;
        prev = x[i];
        buf[(size_t) i] = y * win[(size_t) i];
    }

    double r[kMaxOrder + 1] {};
    for (int l = 0; l <= order; ++l)
    {
        double acc = 0.0;
        for (int i = l; i < n; ++i) acc += (double) buf[(size_t) i] * buf[(size_t) (i - l)];
        r[l] = acc / n * lag[(size_t) l];
    }
    r[0] *= 1.0001;   // white noise correction (-40 dB floor)
    r[0] += 1e-10;
    out.residual = levinson (r, order, out.k);
}

void PitchTracker::prepare (double r, double minHz, double maxHz, double windowSec)
{
    rate = r;
    minLag = std::max (2, (int) std::floor (rate / maxHz));
    maxLag = (int) std::ceil (rate / minHz);
    w = std::max ((int) std::lround (windowSec * rate), maxLag);
    d.assign ((size_t) maxLag + 2, 0.0f);
}

void PitchTracker::analyze (const float* x, PitchResult& out)
{
    out.f0 = 0.0f;
    out.aperiodicity = 1.0f;

    // difference function d(tau), tau = 1..maxLag+1
    for (int tau = 1; tau <= maxLag + 1; ++tau)
    {
        float acc = 0.0f;
        const float* a = x;
        const float* b = x + tau;
        for (int j = 0; j < w; ++j)
        {
            const float diff = a[j] - b[j];
            acc += diff * diff;
        }
        d[(size_t) tau] = acc;
    }
    // cumulative mean normalised difference
    double running = 0.0;
    d[0] = 1.0f;
    for (int tau = 1; tau <= maxLag + 1; ++tau)
    {
        running += d[(size_t) tau];
        d[(size_t) tau] = running > 1e-20 ? (float) (d[(size_t) tau] * tau / running) : 1.0f;
    }

    const float threshold = 0.15f;
    int best = -1;
    for (int tau = minLag; tau <= maxLag; ++tau)
    {
        if (d[(size_t) tau] < threshold)
        {
            while (tau + 1 <= maxLag && d[(size_t) tau + 1] < d[(size_t) tau]) ++tau;
            best = tau;
            break;
        }
    }
    if (best < 0)
    {
        float m = 1e9f;
        for (int tau = minLag; tau <= maxLag; ++tau)
            if (d[(size_t) tau] < m) { m = d[(size_t) tau]; best = tau; }
    }
    if (best < 0) return;

    // parabolic interpolation
    double t = best;
    if (best > 1 && best <= maxLag)
    {
        const double y0 = d[(size_t) best - 1], y1 = d[(size_t) best], y2 = d[(size_t) best + 1];
        const double den = y0 - 2.0 * y1 + y2;
        if (std::abs (den) > 1e-12) t += std::clamp (0.5 * (y0 - y2) / den, -0.5, 0.5);
    }
    out.f0 = (float) (rate / t);
    out.aperiodicity = d[(size_t) best];
}

} // namespace speak
