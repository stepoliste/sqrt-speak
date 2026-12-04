#pragma once
// Integer emulation of the synthesis section of the TI TMC0281 / TMS5100, the chip in the
// 1978-80 Speak & Spell: 8 kHz, 10-pole lattice, 25 ms frames in 8 interpolation periods,
// chirp ROM excitation, 13-bit LFSR noise, 10-bit coefficients, 14-bit wrap-around arithmetic
// and the 8-bit clipped analog output.
//
// The ROM tables (energy, pitch, K1-K10, chirp, interpolation shifts) and the timing come from
// the MAME TMS5110 core (src/devices/sound/tms5110.cpp, tms5110r.hxx), whose tables were verified
// against chip decaps and PROMOUT dumps:
//   license: BSD-3-Clause
//   copyright-holders: Frank Palazzolo, Jarek Burczynski, Aaron Giles, Jonathan Gevaryahu, Couriersud
// See LICENSE-MAME-BSD3.txt. With 25-sample interpolation periods this class produces the same
// samples as that core (checked by test/engine_test.cpp against a copy of its process loop).
#include <cstdint>

namespace speak
{

struct ChipTables
{
    int energy[16];
    int pitch[32];
    int k[10][32];
    int kBits[10];
    int8_t chirp[52];
    int interpShift[8];
};

// T0280B / 0281A: the 1979 Speak & Spell (== TMS5100).
const ChipTables& chip0281A();

struct ChipFrame
{
    int energy = 0;    // index 0..14 (0 = silence)
    int pitch = 0;     // pitch period in samples, 0 = unvoiced (normally a value of the pitch table)
    int k[10] {};      // indices into the K tables
};

class TmsChip
{
public:
    TmsChip();
    void reset();

    // Length of the next frame in samples (200 = the chip's 25 ms at 8 kHz). Used from the next load.
    void setFrameLength (int samples) { nextFrameLength = samples < 8 ? 8 : samples; }

    // True on the sample where the chip latches a new frame (last sample of interpolation period 0).
    bool wantsFrame() const { return ip == 0 && s == ipLen - 1; }
    // Call when wantsFrame(); noInterp forces the "interpolation inhibit" path (parameters jump).
    void loadFrame (const ChipFrame& f, bool noInterp = false);

    // Per sample: beginSample(), then build the excitation (chirp/noise), then endSample().
    void beginSample();
    bool voiced() const { return oldP == 0; }   // excitation type the chip uses now
    int pitchCount() const { return pitchCnt; }
    int currentPitch() const { return curPitch; }
    bool pitchZero() const { return pitchZeroLatch; }
    int noise() const { return (rng & 1) ? -64 : 64; }   // ~0x3F or 0x40, as the chip
    int chirp (int count) const { return tab->chirp[count >= 51 ? 51 : (count < 0 ? 0 : count)]; }
    int endSample (int excitation);   // returns the analog output, -2048..2047 in steps of 16

    // current (interpolated) values, for the display
    int currentEnergy() const { return curEnergy; }
    int currentK (int i) const { return curK[i]; }
    const ChipTables& tables() const { return *tab; }

private:
    void startIp();
    int lattice (int excitation);

    const ChipTables* tab;
    // frame state
    int newE = 0, newPitch = 0, newK[10] {};
    bool uvZpar = false;
    int oldE = 1, oldP = 1;   // OLDE (last frame silent) / OLDP (last frame unvoiced) latches
    bool inhibit = false;
    // interpolated parameters
    int curEnergy = 0, prevEnergy = 0, curPitch = 0, curK[10] {};
    // lattice
    int32_t u[11] {}, x[10] {};
    // counters
    int ip = 0, s = 0, ipLen = 25;
    int ipLens[8] { 25, 25, 25, 25, 25, 25, 25, 25 };
    int updAt[12] {};
    int nextFrameLength = 200;
    int pitchCnt = 0;
    bool pitchZeroLatch = false;
    uint32_t rng = 0x1FFF;
};

} // namespace speak
