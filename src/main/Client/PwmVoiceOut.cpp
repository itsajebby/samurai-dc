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

#include "PwmVoiceOut.hpp"

#include "hardware/pwm.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/clocks.h"

// DMA read ring: must be aligned to its own size
static uint32_t gRing[PwmVoiceOut::RING_ENTRIES] __attribute__((aligned(1u << PwmVoiceOut::RING_BITS)));

static const uint32_t SILENCE = (PwmVoiceOut::PWM_WRAP + 1) / 2;

PwmVoiceOut::PwmVoiceOut(uint32_t gpio) :
    mGpio(gpio),
    mDma(-1),
    mTimer(-1),
    mRate(8000),
    mFill(0),
    mVolume(200),
    mQueue{},
    mQHead(0),
    mQTail(0),
    mUnderruns(0),
    mPlaying(false),
    mPeak(0)
{}

void PwmVoiceOut::init()
{
    const uint slice = pwm_gpio_to_slice_num(mGpio);
    const uint chan = pwm_gpio_to_channel(mGpio);
    // Both halves of the compare register are written by DMA; keep the other channel at
    // silence too (it is not routed to a pin)
    for (uint32_t i = 0; i < RING_ENTRIES; ++i)
    {
        gRing[i] = SILENCE | (SILENCE << 16);
    }
    gpio_set_function(mGpio, GPIO_FUNC_PWM);
    pwm_config cfg = pwm_get_default_config();
    pwm_config_set_wrap(&cfg, PWM_WRAP);
    pwm_config_set_clkdiv(&cfg, 1.0f);
    pwm_init(slice, &cfg, true);
    pwm_set_chan_level(slice, chan, SILENCE);

    mDma = dma_claim_unused_channel(true);
    mTimer = dma_claim_unused_timer(true);
    setRate(8000);

    dma_channel_config c = dma_channel_get_default_config(mDma);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_32);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, false);
    channel_config_set_ring(&c, false, RING_BITS);
    channel_config_set_dreq(&c, dma_get_timer_dreq(mTimer));
    dma_channel_configure(mDma, &c, &pwm_hw->slice[slice].cc, gRing, 0xFFFFFFFF, true);
    mFill = (readIndex() + 1) & (RING_ENTRIES - 1);
}

void PwmVoiceOut::setRate(uint32_t hz)
{
    if (hz != 8000 && hz != 11025)
    {
        hz = 8000;
    }
    mRate = hz;
    if (mTimer >= 0)
    {
        // DMA timer rate = clk_sys * numerator / denominator
        const uint32_t den = (clock_get_hz(clk_sys) + hz / 2) / hz;
        dma_timer_set_fraction(mTimer, 1, static_cast<uint16_t>(den > 0xFFFF ? 0xFFFF : den));
    }
}

uint32_t PwmVoiceOut::readIndex() const
{
    const uint32_t addr = dma_hw->ch[mDma].read_addr;
    return ((addr - reinterpret_cast<uint32_t>(gRing)) / 4) & (RING_ENTRIES - 1);
}

void PwmVoiceOut::push(const int16_t* samples, uint32_t count)
{
    for (uint32_t i = 0; i < count; ++i)
    {
        const uint32_t next = (mQHead + 1) & (QUEUE_SAMPLES - 1);
        if (next == mQTail)
        {
            // Full: drop the oldest sample to keep latency bounded
            mQTail = (mQTail + 1) & (QUEUE_SAMPLES - 1);
        }
        mQueue[mQHead] = samples[i];
        mQHead = next;
    }
}

void PwmVoiceOut::task()
{
    if (mDma < 0)
    {
        return;
    }
    const uint32_t rd = readIndex();
    uint32_t ahead = (mFill - rd) & (RING_ENTRIES - 1);
    if (ahead > 2 * LEAD)
    {
        // The DMA overtook the fill point (the loop was held up): restart just ahead
        mFill = (rd + 1) & (RING_ENTRIES - 1);
        ahead = 1;
        if (mPlaying)
        {
            ++mUnderruns;
        }
    }
    uint16_t peak = mPeak;
    while (ahead < LEAD)
    {
        uint32_t level = SILENCE;
        if (mQTail != mQHead)
        {
            const int32_t s = (static_cast<int32_t>(mQueue[mQTail]) * mVolume) / 255;
            mQTail = (mQTail + 1) & (QUEUE_SAMPLES - 1);
            // 16-bit signed to 10-bit PWM level around the midpoint
            int32_t l = static_cast<int32_t>(SILENCE) + (s >> 6);
            if (l < 0) l = 0;
            if (l > static_cast<int32_t>(PWM_WRAP)) l = PWM_WRAP;
            level = static_cast<uint32_t>(l);
            const uint16_t a = static_cast<uint16_t>(s < 0 ? -s : s);
            if (a > peak) peak = a;
            mPlaying = true;
        }
        else
        {
            mPlaying = false;
        }
        gRing[mFill] = level | (level << 16);
        mFill = (mFill + 1) & (RING_ENTRIES - 1);
        ++ahead;
    }
    // Let the peak meter fall back slowly
    mPeak = static_cast<uint16_t>(peak - (peak >> 6));
}
