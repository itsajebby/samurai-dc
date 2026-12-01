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
#include "InputHosts.hpp"
#include "dreamcast_constants.h"

#include <atomic>
#include <stdint.h>

namespace client
{

//! Dreamcast mouse. Layout from Flycast's maple_mouse, converted to this project's word
//! order (first byte on the wire = most significant byte):
//!  - Get condition reply: function code; buttons byte (active low: bit 2 left, bit 1
//!    right, bit 3 middle, bits 4-5 extra), 3 zero bytes; then eight 16-bit little-endian
//!    axes, each 0x200 + movement since the last poll (clamped 0-0x3FF): X, Y, wheel,
//!    then five unused.
//!
//! USB reports arrive faster than the console polls, so movement is accumulated (on the
//! USB core) and taken (on the Maple core) atomically.
class DreamcastMouse : public DreamcastPeripheralFunction, public MouseHost
{
public:
    DreamcastMouse() :
        DreamcastPeripheralFunction(DEVICE_FN_MOUSE),
        mDx(0), mDy(0), mWheel(0), mButtons(0), mWheelInvert(false)
    {}

    //! Reverses the wheel direction (settings file)
    inline void setWheelInvert(bool invert) { mWheelInvert = invert; }

    //! MouseHost (USB core)
    virtual void addMotion(uint8_t buttons, int16_t dx, int16_t dy, int8_t wheel) final
    {
        mDx.fetch_add(dx);
        mDy.fetch_add(dy);
        mWheel.fetch_add(wheel);
        mButtons.store(buttons);
    }

    virtual bool handlePacket(const MaplePacket& in, MaplePacket& out) final
    {
        if (in.frame.command != COMMAND_GET_CONDITION)
        {
            return false;
        }
        const uint8_t hid = mButtons.load();
        // Active low; HID bit 0 left -> bit 2, bit 1 right -> bit 1, bit 2 middle -> bit 3,
        // bits 3-4 extra -> bits 4-5
        uint8_t b = 0xFF;
        if (hid & 0x01) b &= ~0x04;
        if (hid & 0x02) b &= ~0x02;
        if (hid & 0x04) b &= ~0x08;
        if (hid & 0x08) b &= ~0x10;
        if (hid & 0x10) b &= ~0x20;

        const uint16_t x = axis(mDx.exchange(0));
        const uint16_t y = axis(mDy.exchange(0));
        // HID wheel is up-positive. The Dreamcast's sign is unconfirmed: this sends
        // scroll-down as positive; flip it here if scrolling comes out inverted.
        const int32_t wheel = mWheel.exchange(0);
        const uint16_t w = axis(mWheelInvert ? wheel : -wheel);
        const uint16_t z = 0x200;

        out.frame.command = COMMAND_RESPONSE_DATA_XFER;
        out.reservePayload(6);
        out.appendPayload(getFunctionCode());
        out.appendPayload(static_cast<uint32_t>(b) << 24);
        out.appendPayload(pair(x, y));
        out.appendPayload(pair(w, z));
        out.appendPayload(pair(z, z));
        out.appendPayload(pair(z, z));
        return true;
    }

    virtual void reset() final
    {
        mDx.store(0);
        mDy.store(0);
        mWheel.store(0);
    }

    //! Flycast's definition word for a 3-button, 3-axis mouse (0x00070E00 there)
    virtual uint32_t getFunctionDefinition() final
    {
        return 0x000E0700;
    }

private:
    static uint16_t axis(int32_t delta)
    {
        int32_t v = delta + 0x200;
        if (v < 0) v = 0;
        if (v > 0x3FF) v = 0x3FF;
        return static_cast<uint16_t>(v);
    }

    //! Two 16-bit little-endian values, first one first on the wire
    static uint32_t pair(uint16_t a, uint16_t b)
    {
        return (static_cast<uint32_t>(a & 0xFF) << 24) | (static_cast<uint32_t>(a >> 8) << 16)
               | (static_cast<uint32_t>(b & 0xFF) << 8) | static_cast<uint32_t>(b >> 8);
    }

    std::atomic<int32_t> mDx;
    std::atomic<int32_t> mDy;
    std::atomic<int32_t> mWheel;
    std::atomic<uint8_t> mButtons;
    volatile bool mWheelInvert;
};

} // namespace client
