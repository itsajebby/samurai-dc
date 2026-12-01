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

#include "AdcMicSource.hpp"

#include "hardware/adc.h"
#include "hardware/dma.h"
#include "hardware/clocks.h"

// The DMA ring needs its buffer aligned to its own size
static uint16_t gRing[AdcMicSource::RING_SAMPLES] __attribute__((aligned(1u << AdcMicSource::RING_BITS)));

AdcMicSource::AdcMicSource(uint32_t gpio) :
    mGpio(gpio),
    mDma(-1),
    mRunning(false),
    mReadIdx(0),
    mDc(2048 << 16),
    mExtraGain(100)
{}

uint32_t AdcMicSource::writeIndex() const
{
    const uint32_t addr = dma_hw->ch[mDma].write_addr;
    return ((addr - reinterpret_cast<uint32_t>(gRing)) / 2) & (RING_SAMPLES - 1);
}

void AdcMicSource::start(bool eightKhz)
{
    if (mRunning)
    {
        stop();
    }
    if (mDma < 0)
    {
        adc_init();
        adc_gpio_init(mGpio);
        mDma = dma_claim_unused_channel(true);
    }
    adc_select_input(mGpio - 26);
    // DREQ on every sample, no error bit, keep all 12 bits
    adc_fifo_setup(true, true, 1, false, false);
    adc_fifo_drain();
    // ADC clock is 48 MHz; one conversion every (1 + div) cycles
    const float rate = eightKhz ? 8000.0f : 11025.0f;
    adc_set_clkdiv(static_cast<float>(clock_get_hz(clk_adc)) / rate - 1.0f);

    dma_channel_config c = dma_channel_get_default_config(mDma);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_16);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_ring(&c, true, RING_BITS);
    channel_config_set_dreq(&c, DREQ_ADC);
    dma_channel_configure(mDma, &c, gRing, &adc_hw->fifo, 0xFFFFFFFF, true);

    mReadIdx = 0;
    mDc = 2048 << 16;
    adc_run(true);
    mRunning = true;
}

void AdcMicSource::stop()
{
    if (!mRunning)
    {
        return;
    }
    adc_run(false);
    dma_channel_abort(mDma);
    adc_fifo_drain();
    mRunning = false;
}

uint32_t AdcMicSource::read(int16_t* out, uint32_t maxSamples, uint8_t gain)
{
    if (!mRunning)
    {
        return 0;
    }
    const uint32_t w = writeIndex();
    uint32_t avail = (w - mReadIdx) & (RING_SAMPLES - 1);
    if (avail > 2 * maxSamples)
    {
        // The console fell behind: skip ahead to keep latency low
        mReadIdx = (w - maxSamples) & (RING_SAMPLES - 1);
        avail = maxSamples;
    }
    const uint32_t n = (avail < maxSamples) ? avail : maxSamples;
    // Console gain 0-31, 15 = unity: multiplier (gain + 1) / 16
    const int32_t mult = (static_cast<int32_t>(gain) + 1) * mExtraGain;
    for (uint32_t i = 0; i < n; ++i)
    {
        const int32_t raw = gRing[mReadIdx] & 0x0FFF;
        mReadIdx = (mReadIdx + 1) & (RING_SAMPLES - 1);
        // High-pass: track the DC level (time constant about 1000 samples)
        mDc += ((raw << 16) - mDc) >> 10;
        const int32_t centred = (raw << 4) - (mDc >> 12);   // 12-bit to 16-bit scale
        int32_t v = (centred * mult) / (16 * 100);
        if (v > 32767) v = 32767;
        if (v < -32768) v = -32768;
        out[i] = static_cast<int16_t>(v);
    }
    return n;
}
