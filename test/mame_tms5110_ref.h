#pragma once
// Reference for the bit-exactness test: the sample loop of MAME's TMS5110 core
// (src/devices/sound/tms5110.cpp, function tms5110_device::process, lattice_filter,
// matrix_multiply, clip_analog), reduced to the speaking state and with parse_frame()
// replaced by frames handed in directly. Logic and data types kept as in MAME
// (default build: no PERFECT_INTERPOLATION_HACK, no ALLOW_4_LSB, analog output).
//
// license: BSD-3-Clause
// copyright-holders: Frank Palazzolo, Jarek Burczynski, Aaron Giles, Jonathan Gevaryahu, Couriersud
// (see LICENSE-MAME-BSD3.txt)
#include "tms_chip.h"
#include <cstdint>
#include <functional>

struct MameTms5110Ref
{
    struct Frame { int energyIdx, pitchIdx, kIdx[10]; };
    std::function<Frame()> nextFrame;   // called where MAME calls parse_frame()
    const speak::ChipTables& t = speak::chip0281A();

    uint8_t m_OLDE = 1, m_OLDP = 1;
    uint8_t m_new_frame_energy_idx = 0, m_new_frame_pitch_idx = 0, m_new_frame_k_idx[10] {};
    int16_t m_current_energy = 0, m_current_pitch = 0, m_current_k[10] {};
    uint16_t m_previous_energy = 0;
    uint8_t m_subcycle = 1, m_subc_reload = 1, m_PC = 0, m_IP = 0, m_inhibit = 1, m_uv_zpar = 0, m_zpar = 0, m_pitch_zero = 0;
    uint16_t m_pitch_count = 0;
    int32_t m_u[11] {}, m_x[10] {};
    uint16_t m_RNG = 0x1FFF;
    int16_t m_excitation_data = 0;

    bool NEW_FRAME_SILENCE_FLAG() const { return m_new_frame_energy_idx == 0; }
    bool NEW_FRAME_UNVOICED_FLAG() const { return m_new_frame_pitch_idx == 0; }

    void parse_frame()
    {
        m_uv_zpar = m_zpar = 0;
        const Frame f = nextFrame();
        m_new_frame_energy_idx = (uint8_t) f.energyIdx;
        if ((m_new_frame_energy_idx == 0) || (m_new_frame_energy_idx == 15)) return;
        m_new_frame_pitch_idx = (uint8_t) f.pitchIdx;
        m_uv_zpar = NEW_FRAME_UNVOICED_FLAG() ? 1 : 0;
        for (int i = 0; i < 4; i++) m_new_frame_k_idx[i] = (uint8_t) f.kIdx[i];
        if (m_new_frame_pitch_idx == 0) return;
        for (int i = 4; i < 10; i++) m_new_frame_k_idx[i] = (uint8_t) f.kIdx[i];
    }

    static int32_t matrix_multiply (int32_t a, int32_t b)
    {
        while (a > 511) { a -= 1024; }
        while (a < -512) { a += 1024; }
        while (b > 16383) { b -= 32768; }
        while (b < -16384) { b += 32768; }
        return ((a * b) >> 9);
    }

    int32_t lattice_filter()
    {
        m_u[10] = matrix_multiply (m_previous_energy, (m_excitation_data * 64));
        m_u[9] = m_u[10] - matrix_multiply (m_current_k[9], m_x[9]);
        m_u[8] = m_u[9] - matrix_multiply (m_current_k[8], m_x[8]);
        m_u[7] = m_u[8] - matrix_multiply (m_current_k[7], m_x[7]);
        m_u[6] = m_u[7] - matrix_multiply (m_current_k[6], m_x[6]);
        m_u[5] = m_u[6] - matrix_multiply (m_current_k[5], m_x[5]);
        m_u[4] = m_u[5] - matrix_multiply (m_current_k[4], m_x[4]);
        m_u[3] = m_u[4] - matrix_multiply (m_current_k[3], m_x[3]);
        m_u[2] = m_u[3] - matrix_multiply (m_current_k[2], m_x[2]);
        m_u[1] = m_u[2] - matrix_multiply (m_current_k[1], m_x[1]);
        m_u[0] = m_u[1] - matrix_multiply (m_current_k[0], m_x[0]);
        m_x[9] = m_x[8] + matrix_multiply (m_current_k[8], m_u[8]);
        m_x[8] = m_x[7] + matrix_multiply (m_current_k[7], m_u[7]);
        m_x[7] = m_x[6] + matrix_multiply (m_current_k[6], m_u[6]);
        m_x[6] = m_x[5] + matrix_multiply (m_current_k[5], m_u[5]);
        m_x[5] = m_x[4] + matrix_multiply (m_current_k[4], m_u[4]);
        m_x[4] = m_x[3] + matrix_multiply (m_current_k[3], m_u[3]);
        m_x[3] = m_x[2] + matrix_multiply (m_current_k[2], m_u[2]);
        m_x[2] = m_x[1] + matrix_multiply (m_current_k[1], m_u[1]);
        m_x[1] = m_x[0] + matrix_multiply (m_current_k[0], m_u[0]);
        m_x[0] = m_u[0];
        m_previous_energy = (uint16_t) m_current_energy;
        return m_u[0];
    }

    static int16_t clip_analog (int16_t cliptemp)
    {
        if (cliptemp > 2047) cliptemp = 2047;
        else if (cliptemp < -2048) cliptemp = -2048;
        cliptemp &= ~0xF;
        return (int16_t) ((cliptemp << 4) | ((cliptemp & 0x7F0) >> 3) | ((cliptemp & 0x400) >> 10));
    }

#define INTERP_SHIFT >> t.interpShift[m_IP]
    int16_t sample()   // one sample of tms5110_device::process() while TALKD
    {
        int bitout;
        int32_t this_sample;
        if ((m_IP == 0) && (m_PC == 12) && (m_subcycle == 1))
        {
            parse_frame();
            if (((m_OLDP == 0) && NEW_FRAME_UNVOICED_FLAG()) || ((m_OLDP == 1) && ! NEW_FRAME_UNVOICED_FLAG())
                || ((m_OLDE == 1) && ! NEW_FRAME_SILENCE_FLAG()))
                m_inhibit = 1;
            else
                m_inhibit = 0;
        }
        else
        {
            int inhibit_state = ((m_inhibit == 1) && (m_IP != 0));
            if (m_subcycle == 2)
            {
                switch (m_PC)
                {
                    case 0:
                        if (m_IP == 0) m_pitch_zero = 0;
                        m_current_energy = (int16_t) ((m_current_energy + (((t.energy[m_new_frame_energy_idx] - m_current_energy) * (1 - inhibit_state)) INTERP_SHIFT)) * (1 - m_zpar));
                        break;
                    case 1:
                        m_current_pitch = (int16_t) ((m_current_pitch + (((t.pitch[m_new_frame_pitch_idx] - m_current_pitch) * (1 - inhibit_state)) INTERP_SHIFT)) * (1 - m_zpar));
                        break;
                    case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 11:
                        m_current_k[m_PC - 2] = (int16_t) ((m_current_k[m_PC - 2] + (((t.k[m_PC - 2][m_new_frame_k_idx[m_PC - 2]] - m_current_k[m_PC - 2]) * (1 - inhibit_state)) INTERP_SHIFT)) * (1 - (((m_PC - 2) < 4) ? m_zpar : m_uv_zpar)));
                        break;
                    default: break;
                }
            }
        }
        if (m_OLDP == 1)
            m_excitation_data = (m_RNG & 1) ? ~0x3F : 0x40;
        else
            m_excitation_data = (m_pitch_count >= 51) ? (int8_t) t.chirp[51] : (int8_t) t.chirp[m_pitch_count];
        for (int i = 0; i < 20; i++)
        {
            bitout = ((m_RNG >> 12) & 1) ^ ((m_RNG >> 3) & 1) ^ ((m_RNG >> 2) & 1) ^ ((m_RNG >> 0) & 1);
            m_RNG <<= 1;
            m_RNG |= bitout;
        }
        this_sample = lattice_filter();
        while (this_sample > 16383) this_sample -= 32768;
        while (this_sample < -16384) this_sample += 32768;
        const int16_t out = clip_analog ((int16_t) this_sample);

        m_subcycle++;
        if ((m_subcycle == 2) && (m_PC == 12))
        {
            if ((m_IP == 7) && (m_inhibit == 1)) m_pitch_zero = 1;
            if (m_IP == 7)
            {
                m_OLDE = NEW_FRAME_SILENCE_FLAG() ? 1 : 0;
                m_OLDP = NEW_FRAME_UNVOICED_FLAG() ? 1 : 0;
            }
            m_subcycle = m_subc_reload;
            m_PC = 0;
            m_IP++;
            m_IP &= 0x7;
        }
        else if (m_subcycle == 3)
        {
            m_subcycle = m_subc_reload;
            m_PC++;
        }
        m_pitch_count++;
        if ((m_pitch_count >= m_current_pitch) || (m_pitch_zero == 1)) m_pitch_count = 0;
        m_pitch_count &= 0x1FF;
        return out;
    }
#undef INTERP_SHIFT
};
