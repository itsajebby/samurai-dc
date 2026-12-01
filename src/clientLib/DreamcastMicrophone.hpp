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
#include "VoiceSink.hpp"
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
//!
//! samurai-dc voice chat extension (only with a VoiceSink): lets a game send other
//! players' voice to the headset earpiece. A real mic, or Flycast, rejects these
//! subcommands, which is how a game tells the adapter apart. Byte layouts are given in
//! console memory order (as a KallistiOS frame buffer holds them); see
//! tools/kos/samurai_voice.h for the console side.
//!  - 0x10 VOICE_INFO. Reply: data transfer of function code, then 8 bytes:
//!    'S' 'D' 'C' 'V', version (u16 LE, 1), max samples per packet (u16 LE).
//!    Then 4 more bytes: queue capacity (u16 LE), rates bitmask (bit 0 8 kHz,
//!    bit 1 11.025 kHz), formats bitmask (bit 0 16-bit signed LE, bit 1 u-law).
//!  - 0x11 VOICE_PLAY. Parameter byte: bit 0 = u-law (else 16-bit signed LE),
//!    bit 2 = 11.025 kHz (else 8 kHz). Bytes 2-3 of the command word: sample count
//!    (u16 LE). Then the samples. Reply: data transfer of function code, then queued
//!    samples (u16 LE) and free space (u16 LE).
//!  - 0x12 VOICE_VOLUME. Parameter byte: volume 0-255. Reply: ACK.
class DreamcastMicrophone : public DreamcastPeripheralFunction
{
public:
    static const uint32_t MAX_SAMPLES = 240;
    static const uint32_t MAX_VOICE_SAMPLES = 256;  //!< per VOICE_PLAY packet
    static const uint16_t VOICE_VERSION = 1;

    explicit DreamcastMicrophone(MicSource& source, VoiceSink* voice = nullptr) :
        DreamcastPeripheralFunction(DEVICE_FN_AUDIO_INPUT),
        mSource(source),
        mVoice(voice),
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

            case 0x10: // VOICE_INFO (samurai-dc)
            {
                if (!mVoice) break;
                const uint16_t cap = static_cast<uint16_t>(mVoice->capacity());
                out.frame.command = COMMAND_RESPONSE_DATA_XFER;
                out.reservePayload(4);
                out.appendPayload(getFunctionCode());
                out.appendPayload(0x53444356);  // "SDCV"
                out.appendPayload(pair(VOICE_VERSION, MAX_VOICE_SAMPLES));
                out.appendPayload((static_cast<uint32_t>(cap & 0xFF) << 24)
                                  | (static_cast<uint32_t>(cap >> 8) << 16)
                                  | (0x03u << 8)    // rates: 8 kHz, 11.025 kHz
                                  | 0x03u);         // formats: 16-bit, u-law
                return true;
            }

            case 0x11: // VOICE_PLAY (samurai-dc)
            {
                if (!mVoice) break;
                const bool ulawIn = dt1 & 0x01;
                mVoice->setRate((dt1 & 0x04) ? 11025 : 8000);
                // Count is bytes 2-3 of the command word, little-endian
                uint32_t count = ((w >> 8) & 0xFF) | ((w & 0xFF) << 8);
                const uint32_t availBytes = (in.payload.size() - 2) * 4;
                const uint32_t maxCount = ulawIn ? availBytes : availBytes / 2;
                if (count > maxCount) count = maxCount;
                if (count > MAX_VOICE_SAMPLES) count = MAX_VOICE_SAMPLES;
                int16_t samples[MAX_VOICE_SAMPLES];
                for (uint32_t i = 0; i < count; ++i)
                {
                    if (ulawIn)
                    {
                        samples[i] = ulawDecode(byteAt(in, 8 + i));
                    }
                    else
                    {
                        samples[i] = static_cast<int16_t>(byteAt(in, 8 + 2 * i)
                                                          | (byteAt(in, 9 + 2 * i) << 8));
                    }
                }
                mVoice->push(samples, count);
                const uint32_t q = mVoice->queued();
                const uint32_t cap = mVoice->capacity();
                out.frame.command = COMMAND_RESPONSE_DATA_XFER;
                out.reservePayload(2);
                out.appendPayload(getFunctionCode());
                out.appendPayload(pair(static_cast<uint16_t>(q), static_cast<uint16_t>(cap - q)));
                return true;
            }

            case 0x12: // VOICE_VOLUME (samurai-dc)
                if (!mVoice) break;
                mVoice->setVolume(dt1);
                out.frame.command = COMMAND_RESPONSE_ACK;
                return true;

            default:
                break;
        }
        // A real mic does not know this subcommand
        out.frame.command = COMMAND_RESPONSE_UNKNOWN_COMMAND;
        return true;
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
    //! Byte k of the packet payload in console memory order (word 0 is the function code)
    static uint8_t byteAt(const MaplePacket& in, uint32_t k)
    {
        return static_cast<uint8_t>(in.payload[k / 4] >> (24 - 8 * (k % 4)));
    }

    //! Two 16-bit little-endian values, first one first in memory
    static uint32_t pair(uint16_t a, uint16_t b)
    {
        return (static_cast<uint32_t>(a & 0xFF) << 24) | (static_cast<uint32_t>(a >> 8) << 16)
               | (static_cast<uint32_t>(b & 0xFF) << 8) | static_cast<uint32_t>(b >> 8);
    }

    //! G.711 u-law decoder
    static int16_t ulawDecode(uint8_t u)
    {
        u = static_cast<uint8_t>(~u);
        const int32_t exponent = (u >> 4) & 0x07;
        const int32_t mantissa = u & 0x0F;
        int32_t v = ((mantissa << 3) + 0x84) << exponent;
        v -= 0x84;
        return static_cast<int16_t>((u & 0x80) ? -v : v);
    }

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
    VoiceSink* mVoice;
    volatile bool mSampling;
    bool mEightKhz;
    bool mUlaw;
    uint8_t mGain;
    volatile uint16_t mPeak;
};

} // namespace client
