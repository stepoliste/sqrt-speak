#pragma once
// Streaming fractional resampler: Kaiser-windowed sinc evaluated at any fractional
// input time. Used to bring the host rate down to the codec rate (8 kHz or 22.05 kHz)
// and back up again. No allocation after prepare().
#include <cstdint>
#include <vector>

namespace speak
{

class Resampler
{
public:
    // cutoff: passband edge as a fraction of the lower of the two Nyquist frequencies.
    void prepare (double inRate, double outRate, double cutoff = 0.85, int zeroCrossings = 8);
    void reset();

    void push (float x)
    {
        ring[(size_t) (count & mask)] = x;
        ++count;
    }

    // Band-limited value at fractional input time t (absolute input sample index).
    float read (double t) const;
    // Plain sample (zero-order hold), 0 for indices not yet written or already overwritten.
    float raw (int64_t n) const
    {
        if (n < 0 || n >= count || count - n > (int64_t) mask) return 0.0f;
        return ring[(size_t) (n & mask)];
    }

    int64_t written() const { return count; }
    double halfWidth() const { return halfWidthIn; }   // in input samples

private:
    std::vector<float> ring, table;
    int64_t count = 0, mask = 0;
    double fc = 1.0, halfWidthIn = 8.0;
    int zc = 8;
    static constexpr int tableRes = 256;
};

} // namespace speak
