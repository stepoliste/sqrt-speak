#include "resampler.h"
#include <algorithm>
#include <cmath>

namespace speak
{

static double besselI0 (double x)
{
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 40; ++k)
    {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < 1e-12 * sum) break;
    }
    return sum;
}

void Resampler::prepare (double inRate, double outRate, double cutoff, int zeroCrossings)
{
    zc = zeroCrossings;
    fc = cutoff * std::min (1.0, outRate / inRate);   // sinc zero crossings every 1/fc input samples
    halfWidthIn = zc / fc;

    const double beta = 7.5;
    const double i0b = besselI0 (beta);
    table.assign ((size_t) (zc * tableRes + 2), 0.0f);
    for (int i = 0; i <= zc * tableRes; ++i)
    {
        const double u = (double) i / tableRes;
        const double s = u == 0.0 ? 1.0 : std::sin (M_PI * u) / (M_PI * u);
        const double r = u / zc;
        const double w = r >= 1.0 ? 0.0 : besselI0 (beta * std::sqrt (1.0 - r * r)) / i0b;
        table[(size_t) i] = (float) (s * w);
    }

    size_t size = 64;
    while ((double) size < 2.0 * halfWidthIn + 64.0) size <<= 1;
    ring.assign (size, 0.0f);
    mask = (int64_t) size - 1;
    count = 0;
}

void Resampler::reset()
{
    std::fill (ring.begin(), ring.end(), 0.0f);
    count = 0;
}

float Resampler::read (double t) const
{
    const int64_t first = std::max<int64_t> ((int64_t) std::ceil (t - halfWidthIn), std::max<int64_t> (0, count - mask));
    const int64_t last = std::min<int64_t> ((int64_t) std::floor (t + halfWidthIn), count - 1);
    double acc = 0.0;
    const double scale = fc * tableRes;
    const int tmax = zc * tableRes;
    for (int64_t n = first; n <= last; ++n)
    {
        const double pos = std::abs (t - (double) n) * scale;
        const int i = (int) pos;
        if (i >= tmax) continue;
        const float f = (float) (pos - i);
        const float h = table[(size_t) i] + f * (table[(size_t) i + 1] - table[(size_t) i]);
        acc += (double) (h * ring[(size_t) (n & mask)]);
    }
    return (float) (acc * fc);
}

} // namespace speak
