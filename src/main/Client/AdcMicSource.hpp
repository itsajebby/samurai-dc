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

#include "MicSource.hpp"
#include <stdint.h>

//! Analog microphone on an RP2040 ADC pin (GP26-GP29), for example a 3.5 mm TRRS headset
//! mic through a MAX9814 preamp biased at mid-supply.
//!
//! The ADC free-runs at the console's sample rate (11025 or 8000 Hz) and DMA writes into a
//! ring buffer, so read() only copies and filters what is already there. A one-pole
//! high-pass filter removes the DC bias.
class AdcMicSource : public MicSource
{
public:
    static const uint32_t RING_BITS = 10;                           // 1 KB ring
    static const uint32_t RING_SAMPLES = (1u << RING_BITS) / 2;     // 512 samples (46 ms at 11 kHz)

    //! @param[in] gpio  ADC pin, 26-29
    explicit AdcMicSource(uint32_t gpio);

    virtual void start(bool eightKhz) final;
    virtual void stop() final;
    virtual uint32_t read(int16_t* out, uint32_t maxSamples, uint8_t gain) final;

    //! Extra gain on top of the console's, in percent (settings file)
    inline void setExtraGain(uint16_t percent) { mExtraGain = percent; }

private:
    uint32_t writeIndex() const;

    const uint32_t mGpio;
    int mDma;
    bool mRunning;
    uint32_t mReadIdx;
    int32_t mDc;        //!< DC estimate, 12-bit value << 16
    volatile uint16_t mExtraGain;
};
