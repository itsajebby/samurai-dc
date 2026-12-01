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

#include <stdint.h>

//! Where voice chat audio sent by the console goes (the headset jack's earpiece). Called
//! on the Maple core.
class VoiceSink
{
public:
    virtual ~VoiceSink() {}
    //! Sample rate of the samples that follow (8000 or 11025)
    virtual void setRate(uint32_t hz) = 0;
    //! Volume 0-255 (255 = full scale)
    virtual void setVolume(uint8_t volume) = 0;
    //! Queues samples; when the queue is full the oldest are dropped to keep latency low
    virtual void push(const int16_t* samples, uint32_t count) = 0;
    //! Samples waiting to play
    virtual uint32_t queued() const = 0;
    //! Queue size in samples
    virtual uint32_t capacity() const = 0;
};
