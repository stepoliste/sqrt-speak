#pragma once
// Minimal WAV reader/writer for the tests and demos (16-bit PCM or 32-bit float, mono/stereo).
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace wav
{
inline bool read (const std::string& path, std::vector<float>& mono, double& rate)
{
    FILE* f = std::fopen (path.c_str(), "rb");
    if (! f) return false;
    char id[4];
    uint32_t sz;
    if (std::fread (id, 1, 4, f) != 4 || std::memcmp (id, "RIFF", 4) != 0) { std::fclose (f); return false; }
    if (std::fread (&sz, 4, 1, f) != 1 || std::fread (id, 1, 4, f) != 4) { std::fclose (f); return false; }
    uint16_t fmt = 1, ch = 1, bits = 16;
    uint32_t sr = 44100;
    mono.clear();
    while (std::fread (id, 1, 4, f) == 4 && std::fread (&sz, 4, 1, f) == 1)
    {
        if (std::memcmp (id, "fmt ", 4) == 0)
        {
            std::vector<uint8_t> b (sz);
            if (std::fread (b.data(), 1, sz, f) != sz || sz < 16) { std::fclose (f); return false; }
            std::memcpy (&fmt, &b[0], 2);
            std::memcpy (&ch, &b[2], 2);
            std::memcpy (&sr, &b[4], 4);
            std::memcpy (&bits, &b[14], 2);
            if (fmt == 0xFFFE && sz >= 26) std::memcpy (&fmt, &b[24], 2);
        }
        else if (std::memcmp (id, "data", 4) == 0)
        {
            std::vector<uint8_t> b (sz);
            sz = (uint32_t) std::fread (b.data(), 1, sz, f);
            const size_t bps = bits / 8, frames = sz / (bps * ch);
            mono.resize (frames);
            for (size_t i = 0; i < frames; ++i)
            {
                float acc = 0.0f;
                for (int c = 0; c < ch; ++c)
                {
                    const uint8_t* p = &b[(i * ch + c) * bps];
                    if (fmt == 3 && bits == 32) { float v; std::memcpy (&v, p, 4); acc += v; }
                    else if (bits == 16) { int16_t v; std::memcpy (&v, p, 2); acc += v / 32768.0f; }
                    else if (bits == 24) { int32_t v = (p[0] << 8) | (p[1] << 16) | (p[2] << 24); acc += (v >> 8) / 8388608.0f; }
                }
                mono[i] = acc / ch;
            }
        }
        else
        {
            std::fseek (f, sz + (sz & 1), SEEK_CUR);
        }
    }
    std::fclose (f);
    rate = sr;
    return ! mono.empty();
}

// 16-bit PCM, interleaved channels
inline bool write (const std::string& path, const std::vector<float>& data, int channels, double rate)
{
    FILE* f = std::fopen (path.c_str(), "wb");
    if (! f) return false;
    const uint32_t dataBytes = (uint32_t) (data.size() * 2), sr = (uint32_t) rate, byteRate = sr * channels * 2;
    const uint32_t riff = 36 + dataBytes, fmtLen = 16;
    const uint16_t pcm = 1, ch = (uint16_t) channels, align = (uint16_t) (channels * 2), bits = 16;
    std::fwrite ("RIFF", 1, 4, f); std::fwrite (&riff, 4, 1, f); std::fwrite ("WAVEfmt ", 1, 8, f);
    std::fwrite (&fmtLen, 4, 1, f); std::fwrite (&pcm, 2, 1, f); std::fwrite (&ch, 2, 1, f);
    std::fwrite (&sr, 4, 1, f); std::fwrite (&byteRate, 4, 1, f); std::fwrite (&align, 2, 1, f);
    std::fwrite (&bits, 2, 1, f); std::fwrite ("data", 1, 4, f); std::fwrite (&dataBytes, 4, 1, f);
    for (float v : data)
    {
        float c = v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v);
        int16_t s = (int16_t) (c * 32767.0f);
        std::fwrite (&s, 2, 1, f);
    }
    std::fclose (f);
    return true;
}
} // namespace wav
