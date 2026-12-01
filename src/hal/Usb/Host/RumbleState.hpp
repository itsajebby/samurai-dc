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

#include "VibrationObserver.hpp"
#include "pico/time.h"
#include "hardware/sync.h"
#include <stdint.h>

//! Rumble requested by the console. vibrate() is called on the Maple core; level() is
//! read on the USB core, which sends the motor commands. A sequence counter (seqlock)
//! keeps the reader from seeing a half-written request.
class RumbleState : public VibrationObserver
{
public:
    RumbleState() : mSeq(0), mStartUs(0), mDurationUs(0), mIntensity(0), mInclination(0), mScale(100) {}

    //! Overall strength, 0-100 %
    void setScale(uint8_t percent) { mScale = (percent > 100) ? 100 : percent; }

    virtual void vibrate(float frequency, float intensity, int8_t inclination, float duration) final
    {
        (void)frequency;
        if (intensity < 0.0f) intensity = 0.0f;
        if (intensity > 1.0f) intensity = 1.0f;
        mSeq = mSeq + 1;    // odd: write in progress
        __dmb();
        mStartUs = time_us_64();
        mDurationUs = (duration > 0.0f) ? static_cast<uint32_t>(duration * 1000000.0f) : 0;
        mIntensity = static_cast<uint8_t>(intensity * 255.0f + 0.5f);
        mInclination = inclination;
        __dmb();
        mSeq = mSeq + 1;    // even: done
    }

    //! @returns motor level 0-255 at time nowUs, with the strength setting applied
    uint8_t level(uint64_t nowUs) const
    {
        return static_cast<uint8_t>((static_cast<uint32_t>(rawLevel(nowUs)) * mScale) / 100);
    }

    //! @returns motor level 0-255 at time nowUs, as the console asked
    uint8_t rawLevel(uint64_t nowUs) const
    {
        uint32_t s1, s2;
        uint64_t start;
        uint32_t dur;
        uint8_t inten;
        int8_t incl;
        do
        {
            s1 = mSeq;
            __dmb();
            start = mStartUs;
            dur = mDurationUs;
            inten = mIntensity;
            incl = mInclination;
            __dmb();
            s2 = mSeq;
        } while (s1 != s2 || (s1 & 1));

        if (inten == 0 && incl <= 0)
        {
            return 0;
        }
        if (dur == 0)
        {
            return inten;   // no stop time given: hold until the next command
        }
        const uint64_t elapsed = nowUs - start;
        if (elapsed >= dur)
        {
            return 0;
        }
        const float frac = static_cast<float>(elapsed) / dur;
        if (incl < 0)
        {
            return static_cast<uint8_t>(inten * (1.0f - frac));
        }
        if (incl > 0)
        {
            return static_cast<uint8_t>(inten + (255 - inten) * frac);
        }
        return inten;
    }

private:
    volatile uint32_t mSeq;
    volatile uint64_t mStartUs;
    volatile uint32_t mDurationUs;
    volatile uint8_t mIntensity;
    volatile int8_t mInclination;
    volatile uint8_t mScale;
};
