#include "tms_chip.h"
#include <cstring>

namespace speak
{

// Tables of the T0280B/0281A (1979 Speak & Spell, TMS5100), as in MAME's tms5110r.hxx
// (TI_0280_PATENT_ENERGY, TI_0280_2801_PATENT_PITCH, TI_0280_PATENT_LPC, TI_0280_PATENT_CHIRP,
// TI_INTERP). BSD-3-Clause, see the header.
const ChipTables& chip0281A()
{
    static const ChipTables t = {
        { 0, 0, 1, 1, 2, 3, 5, 7, 10, 15, 21, 30, 43, 61, 86, 0 },
        { 0, 41, 43, 45, 47, 49, 51, 53, 55, 58, 60, 63, 66, 70, 73, 76,
          79, 83, 87, 90, 94, 99, 103, 107, 112, 118, 123, 129, 134, 140, 147, 153 },
        {
            { -501, -497, -493, -488, -480, -471, -460, -446, -427, -405, -378, -344, -305, -259, -206, -148,
              -86, -21, 45, 110, 171, 227, 277, 320, 357, 388, 413, 434, 451, 464, 474, 498 },
            { -349, -328, -305, -280, -252, -223, -192, -158, -124, -88, -51, -14, 23, 60, 97, 133,
              167, 199, 230, 259, 286, 310, 333, 354, 372, 389, 404, 417, 429, 439, 449, 506 },
            { -397, -365, -327, -282, -229, -170, -104, -36, 35, 104, 169, 228, 281, 326, 364, 396 },
            { -369, -334, -293, -245, -191, -131, -67, -1, 64, 128, 188, 243, 291, 332, 367, 397 },
            { -319, -286, -250, -211, -168, -122, -74, -25, 24, 73, 121, 167, 210, 249, 285, 318 },
            { -290, -252, -209, -163, -114, -62, -9, 44, 97, 147, 194, 238, 278, 313, 344, 371 },
            { -291, -256, -216, -174, -128, -80, -31, 19, 69, 117, 163, 206, 246, 283, 316, 345 },
            { -218, -133, -38, 59, 152, 235, 305, 361 },
            { -226, -157, -82, -3, 76, 151, 220, 280 },
            { -179, -122, -61, 1, 62, 123, 179, 231 },
        },
        { 5, 5, 4, 4, 4, 4, 4, 3, 3, 3 },
        { (int8_t) 0x00, (int8_t) 0x2a, (int8_t) 0xd4, (int8_t) 0x32, (int8_t) 0xb2, (int8_t) 0x12, (int8_t) 0x25, (int8_t) 0x14,
          (int8_t) 0x02, (int8_t) 0xe1, (int8_t) 0xc5, (int8_t) 0x02, (int8_t) 0x5f, (int8_t) 0x5a, (int8_t) 0x05, (int8_t) 0x0f,
          (int8_t) 0x26, (int8_t) 0xfc, (int8_t) 0xa5, (int8_t) 0xa5, (int8_t) 0xd6, (int8_t) 0xdd, (int8_t) 0xdc, (int8_t) 0xfc,
          (int8_t) 0x25, (int8_t) 0x2b, (int8_t) 0x22, (int8_t) 0x21, (int8_t) 0x0f, (int8_t) 0xff, (int8_t) 0xf8, (int8_t) 0xee,
          (int8_t) 0xed, (int8_t) 0xef, (int8_t) 0xf7, (int8_t) 0xf6, (int8_t) 0xfa, (int8_t) 0x00, (int8_t) 0x03, (int8_t) 0x02,
          (int8_t) 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
        { 0, 3, 3, 3, 2, 2, 1, 1 },
    };
    return t;
}

namespace
{
// 10-bit coefficient times 14-bit value, both wrapping like the chip's registers, >> 9
inline int32_t mul (int32_t a, int32_t b)
{
    a = ((a + 512) & 1023) - 512;
    b = ((b + 16384) & 32767) - 16384;
    return (a * b) >> 9;
}
} // namespace

TmsChip::TmsChip() : tab (&chip0281A()) { reset(); }

void TmsChip::reset()
{
    newE = newPitch = 0;
    std::memset (newK, 0, sizeof (newK));
    uvZpar = false;
    oldE = oldP = 1;
    inhibit = true;
    curEnergy = prevEnergy = curPitch = 0;
    std::memset (curK, 0, sizeof (curK));
    std::memset (u, 0, sizeof (u));
    std::memset (x, 0, sizeof (x));
    ip = 0;
    s = 0;
    for (auto& l : ipLens) l = 25;
    nextFrameLength = 200;
    pitchCnt = 0;
    pitchZeroLatch = false;
    rng = 0x1FFF;
    startIp();
}

void TmsChip::startIp()
{
    ipLen = ipLens[ip];
    // parameter writes happen on the B cycle of PC 0..11 (samples 1, 3, ... 23 of the 25)
    for (int p = 0; p < 12; ++p)
    {
        if (ipLen == 25) updAt[p] = 2 * p + 1;
        else
        {
            int a = (2 * p + 1) * ipLen / 25;
            if (ipLen >= 2 && a > ipLen - 2) a = ipLen - 2;
            updAt[p] = a;
        }
    }
}

void TmsChip::loadFrame (const ChipFrame& f, bool noInterp)
{
    // parse: energy 0 = silence (keeps the old pitch and K targets), unvoiced frames zero K5..K10
    uvZpar = false;
    newE = f.energy < 0 ? 0 : (f.energy > 14 ? 14 : f.energy);
    if (newE != 0)
    {
        newPitch = f.pitch < 0 ? 0 : (f.pitch > 511 ? 511 : f.pitch);
        uvZpar = newPitch == 0;
        for (int i = 0; i < 10; ++i)
        {
            const int maxIdx = (1 << tab->kBits[i]) - 1;
            const int v = f.k[i];
            if (i < 4 || newPitch != 0) newK[i] = v < 0 ? 0 : (v > maxIdx ? maxIdx : v);
        }
    }
    const bool newSilent = newE == 0, newUnvoiced = newPitch == 0;
    inhibit = noInterp || (oldP == 0 && newUnvoiced) || (oldP == 1 && ! newUnvoiced) || (oldE == 1 && ! newSilent);

    // lengths of the next 8 interpolation periods (IP 1..7, then 0); 25 each for a 200-sample frame
    const int len = nextFrameLength;
    int prev = 0;
    for (int j = 1; j <= 8; ++j)
    {
        const int b = (int) ((int64_t) len * j / 8);
        int l = b - prev;
        if (l < 1) l = 1;
        ipLens[j & 7] = l;
        prev = b;
    }
}

void TmsChip::beginSample()
{
    if (ip == 0 && s == ipLen - 1) return;   // the frame was just parsed on this sample
    const int inhibitState = (inhibit && ip != 0) ? 1 : 0;
    const int shift = tab->interpShift[ip];
    for (int p = 0; p < 12; ++p)
    {
        if (updAt[p] != s) continue;
        if (p == 0)
        {
            if (ip == 0) pitchZeroLatch = false;
            curEnergy = curEnergy + (((tab->energy[newE] - curEnergy) * (1 - inhibitState)) >> shift);
        }
        else if (p == 1)
        {
            curPitch = curPitch + (((newPitch - curPitch) * (1 - inhibitState)) >> shift);
        }
        else
        {
            const int i = p - 2;
            const int zero = (i >= 4 && uvZpar) ? 1 : 0;
            curK[i] = (curK[i] + (((tab->k[i][newK[i]] - curK[i]) * (1 - inhibitState)) >> shift)) * (1 - zero);
        }
    }
}

int TmsChip::lattice (int excitation)
{
    u[10] = mul (prevEnergy, excitation * 64);
    u[9] = u[10] - mul (curK[9], x[9]);
    u[8] = u[9] - mul (curK[8], x[8]);
    u[7] = u[8] - mul (curK[7], x[7]);
    u[6] = u[7] - mul (curK[6], x[6]);
    u[5] = u[6] - mul (curK[5], x[5]);
    u[4] = u[5] - mul (curK[4], x[4]);
    u[3] = u[4] - mul (curK[3], x[3]);
    u[2] = u[3] - mul (curK[2], x[2]);
    u[1] = u[2] - mul (curK[1], x[1]);
    u[0] = u[1] - mul (curK[0], x[0]);
    x[9] = x[8] + mul (curK[8], u[8]);
    x[8] = x[7] + mul (curK[7], u[7]);
    x[7] = x[6] + mul (curK[6], u[6]);
    x[6] = x[5] + mul (curK[5], u[5]);
    x[5] = x[4] + mul (curK[4], u[4]);
    x[4] = x[3] + mul (curK[3], u[3]);
    x[3] = x[2] + mul (curK[2], u[2]);
    x[2] = x[1] + mul (curK[1], u[1]);
    x[1] = x[0] + mul (curK[0], u[0]);
    x[0] = u[0];
    prevEnergy = curEnergy;
    return u[0];
}

int TmsChip::endSample (int excitation)
{
    // the LFSR steps 20 times per sample
    for (int i = 0; i < 20; ++i)
    {
        const uint32_t bit = ((rng >> 12) ^ (rng >> 3) ^ (rng >> 2) ^ rng) & 1u;
        rng = ((rng << 1) | bit) & 0xFFFFu;
    }
    int v = lattice (excitation);
    // 14-bit wrap, then the analog pin: clip to 12 bits and keep the top 8
    while (v > 16383) v -= 32768;
    while (v < -16384) v += 32768;
    if (v > 2047) v = 2047;
    else if (v < -2048) v = -2048;
    v &= ~0xF;

    // counters
    ++s;
    if (s >= ipLen)
    {
        if (ip == 7)
        {
            if (inhibit) pitchZeroLatch = true;
            oldE = newE == 0 ? 1 : 0;
            oldP = newPitch == 0 ? 1 : 0;
        }
        s = 0;
        ip = (ip + 1) & 7;
        startIp();
    }
    ++pitchCnt;
    if (pitchCnt >= curPitch || pitchZeroLatch) pitchCnt = 0;
    pitchCnt &= 0x1FF;
    return v;
}

} // namespace speak
