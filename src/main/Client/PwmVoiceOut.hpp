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

#include "VoiceSink.hpp"
#include <stdint.h>

//! Voice chat output on a PWM pin, for the headset jack's earpiece (through an RC filter
//! and a headphone amp).
//!
//! PWM runs at about 130 kHz with 10-bit resolution. DMA, paced by a DMA timer at the
//! sample rate, copies levels from a ring buffer into the PWM compare register, so no
//! interrupt touches the Maple core. task(), called from the Maple core's loop, keeps the
//! ring filled a few milliseconds ahead of the DMA from a sample queue, writing mid-level
//! silence when the queue runs dry.
class PwmVoiceOut : public VoiceSink
{
public:
    static const uint32_t RING_BITS = 10;                       // 1 KB ring
    static const uint32_t RING_ENTRIES = (1u << RING_BITS) / 4; // 256 levels (32 ms at 8 kHz)
    static const uint32_t QUEUE_SAMPLES = 1024;                 // 128 ms at 8 kHz
    static const uint32_t LEAD = 64;                            // ring kept 8 ms ahead
    static const uint32_t PWM_WRAP = 1023;

    explicit PwmVoiceOut(uint32_t gpio);

    //! Sets up PWM and DMA; call once on the Maple core
    void init();

    //! Keeps the DMA ring fed; call from the Maple core's loop
    void task();

    virtual void setRate(uint32_t hz) final;
    virtual void setVolume(uint8_t volume) final { mVolume = volume; }
    virtual void push(const int16_t* samples, uint32_t count) final;
    virtual uint32_t queued() const final { return (mQHead - mQTail) & (QUEUE_SAMPLES - 1); }
    virtual uint32_t capacity() const final { return QUEUE_SAMPLES - 1; }

    //! Times the ring ran dry while voice was playing (diagnostic)
    inline uint32_t underruns() const { return mUnderruns; }

    //! Peak level of recently played samples, 0-32767 (for the OLED)
    inline uint16_t peak() const { return mPeak; }

private:
    uint32_t readIndex() const;

    const uint32_t mGpio;
    int mDma;
    int mTimer;
    uint32_t mRate;
    uint32_t mFill;
    volatile uint8_t mVolume;
    int16_t mQueue[QUEUE_SAMPLES];
    uint32_t mQHead;
    uint32_t mQTail;
    uint32_t mUnderruns;
    bool mPlaying;
    volatile uint16_t mPeak;
};
