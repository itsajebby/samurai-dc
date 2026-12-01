// MIT License
//
// Copyright (c) 2026 The samurai-dc Contributors
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#pragma once

#include "DreamcastPeripheralFunction.hpp"
#include "MicSource.hpp"
#include "dreamcast_constants.h"

#include <stdint.h>

namespace client
{

//! Dreamcast microphone (the "Sound Input Peripheral" used by Seaman, Alien Front Online
//! and others). It sits in a controller expansion slot.
//!
//! Protocol, from KallistiOS's sip driver and Flycast's emulation (Flycast's byte-level
//! layout, converted to this project's Maple word order where the first byte on the
//! wire is the word's most significant byte):
//!  - Command 0x0F (mic control), payload word 0 = function code, word 1 = subcommand in
//!    the top byte and a parameter (DT1) in the next byte.
//!  - Subcommand 0x02 Basic_Control: DT1 bit 7 = sampling on, bits 2-3 == 1 = 8 kHz
//!    (else 11.025 kHz), bit 0 = 8-bit u-law (else 16-bit signed). Reply: ACK.
//!  - Subcommand 0x01 Get_Sampling_Data: DT1 = amp gain (0-0x1F). Reply: data transfer of
//!    function code, a status word (status, gain, 0, sample count up to 240), then the
//!    samples (16-bit little-endian, or 1 byte each in u-law).
//!  - Subcommands 0x03 (gain), 0x04 (EXTU bit), 0x05 (volume mode): ACK.
class DreamcastMicrophone : public DreamcastPeripheralFunction
{
public:
    static const uint32_t MAX_SAMPLES = 240;

    explicit DreamcastMicrophone(MicSource& source) :
        DreamcastPeripheralFunction(DEVICE_FN_AUDIO_INPUT),
        mSource(source),
        mSampling(false),
        mEightKhz(false),
        mUlaw(false),
        mGain(0x0F),
        mPeak(0)
    {}

    virtual bool handlePacket(const MaplePacket& in, MaplePacket& out) final
    {
        if (in.frame.command != COMMAND_MIC_CONTROL || in.payload.size() < 2)
        {
            return false;
        }
        const uint32_t w = in.payload[1];
        const uint8_t sub = (w >> 24) & 0xFF;
        const uint8_t dt1 = (w >> 16) & 0xFF;

        switch (sub)
        {
            case 0x01: // Get_Sampling_Data
            {
                mGain = dt1 & 0x1F;
                int16_t samples[MAX_SAMPLES];
                const uint32_t n = mSampling ? mSource.read(samples, MAX_SAMPLES, mGain) : 0;

                uint16_t peak = 0;
                for (uint32_t i = 0; i < n; ++i)
                {
                    const int32_t a = samples[i] < 0 ? -samples[i] : samples[i];
                    if (a > peak) peak = static_cast<uint16_t>(a > 0x7FFF ? 0x7FFF : a);
                }
                mPeak = peak;

                out.frame.command = COMMAND_RESPONSE_DATA_XFER;
                out.reservePayload(2 + (n * 2 + 3) / 4);
                out.appendPayload(getFunctionCode());
                const uint8_t status = (mSampling ? 0x04 : 0) | (mUlaw ? 0x02 : 0) | (mEightKhz ? 0x01 : 0);
                out.appendPayload((static_cast<uint32_t>(status) << 24)
                                  | (static_cast<uint32_t>(mGain) << 16)
                                  | static_cast<uint32_t>(n & 0xFF));
                if (mUlaw)
                {
                    // 1 byte per sample, first sample in the top byte
                    uint32_t word = 0;
                    for (uint32_t i = 0; i < n; ++i)
                    {
                        word |= static_cast<uint32_t>(ulaw(samples[i])) << (24 - 8 * (i % 4));
                        if (i % 4 == 3 || i == n - 1)
                        {
                            out.appendPayload(word);
                            word = 0;
                        }
                    }
                }
                else
                {
                    // 16-bit little-endian samples: low byte first on the wire
                    for (uint32_t i = 0; i < n; i += 2)
                    {
                        const uint16_t a = static_cast<uint16_t>(samples[i]);
                        const uint16_t b = (i + 1 < n) ? static_cast<uint16_t>(samples[i + 1]) : 0;
                        out.appendPayload((static_cast<uint32_t>(a & 0xFF) << 24)
                                          | (static_cast<uint32_t>(a >> 8) << 16)
                                          | (static_cast<uint32_t>(b & 0xFF) << 8)
                                          | static_cast<uint32_t>(b >> 8));
                    }
                }
                return true;
            }

            case 0x02: // Basic_Control
            {
                const bool on = dt1 & 0x80;
                const bool eightKhz = ((dt1 >> 2) & 0x3) == 1;
                mUlaw = dt1 & 0x01;
                if (on && (!mSampling || eightKhz != mEightKhz))
                {
                    mSource.start(eightKhz);
                }
                else if (!on && mSampling)
                {
                    mSource.stop();
                    mPeak = 0;
                }
                mEightKhz = eightKhz;
                mSampling = on;
                out.frame.command = COMMAND_RESPONSE_ACK;
                return true;
            }

            case 0x03: // AMP_GAIN
                mGain = dt1 & 0x1F;
                out.frame.command = COMMAND_RESPONSE_ACK;
                return true;

            case 0x04: // EXTU_BIT
            case 0x05: // Volume_Mode
                out.frame.command = COMMAND_RESPONSE_ACK;
                return true;

            default:
                out.frame.command = COMMAND_RESPONSE_UNKNOWN_COMMAND;
                return true;
        }
    }

    virtual void reset() final
    {
        if (mSampling)
        {
            mSource.stop();
        }
        mSampling = false;
        mEightKhz = false;
        mUlaw = false;
        mGain = 0x0F;
        mPeak = 0;
    }

    //! Same definition word Flycast reports for the mic
    virtual uint32_t getFunctionDefinition() final
    {
        return 0x000000F0;
    }

    //! @returns true while the console is recording
    inline bool isSampling() const { return mSampling; }

    //! @returns peak level (0-32767) of the last batch sent to the console
    inline uint16_t peak() const { return mPeak; }

private:
    //! G.711 u-law encoder
    static uint8_t ulaw(int16_t pcm)
    {
        const int32_t BIAS = 0x84, CLIP = 32635;
        int32_t s = pcm;
        uint8_t sign = 0;
        if (s < 0) { s = -s; sign = 0x80; }
        if (s > CLIP) s = CLIP;
        s += BIAS;
        uint8_t exponent = 7;
        for (int32_t mask = 0x4000; (s & mask) == 0 && exponent > 0; mask >>= 1)
        {
            --exponent;
        }
        const uint8_t mantissa = (s >> (exponent + 3)) & 0x0F;
        return static_cast<uint8_t>(~(sign | (exponent << 4) | mantissa));
    }

    MicSource& mSource;
    volatile bool mSampling;
    bool mEightKhz;
    bool mUlaw;
    uint8_t mGain;
    volatile uint16_t mPeak;
};

} // namespace client
