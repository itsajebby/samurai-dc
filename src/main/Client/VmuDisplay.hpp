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

#include "VmuStore.hpp"
#include "GamepadHost.hpp"
#include "InputHosts.hpp"
#include <stdint.h>

//! A screen that shows the VMU picture plus slot status and the slot menu. Each panel type
//! (SSD1309 now; SSD1306, SSD1331, ST7789 and so on later) implements this, so the rest of
//! the firmware does not care which screen is fitted.
class VmuDisplay
{
public:
    static const uint32_t VMU_WIDTH = 48;
    static const uint32_t VMU_HEIGHT = 32;

    struct Menu
    {
        bool open;
        uint8_t slot;   //!< Slot being picked
        bool mic;       //!< Expansion slot 2: microphone (true) or rumble pack
        uint32_t freeHeapLowest;    //!< Lowest free heap seen, bytes (diagnostic)
        bool diag;                  //!< Show the diagnostics page
        UsbInputInfo input;         //!< Last connected USB input device
        GamepadHost::Controls controls; //!< Live pad state, before the menu blanks it
    };

    struct Mic
    {
        bool enabled;   //!< The microphone is in expansion slot 2
        bool sampling;  //!< The console is recording
        uint16_t peak;  //!< Recent peak level, 0-32767
        uint16_t voicePeak; //!< Voice chat playback level, 0-32767
    };

    virtual ~VmuDisplay() {}

    //! Redraws everything
    //! @param[in] frame  The VMU picture: 48 Maple words, 1 bit per pixel, as the console sent it
    //! @param[in] portMode  What the port presents: 1 controller, 2 keyboard, 3 mouse,
    //!                      0 swapping
    virtual void draw(const uint32_t* frame, const VmuStore::Status& status, const Menu& menu,
                      const Mic& mic, uint8_t portMode) = 0;

    //! Moves pending data to the panel; call often
    virtual void task() = 0;

    //! @returns whether VMU pixel (x, y) is on, in the console's own orientation (the
    //!          console sends frames rotated 180 degrees, because a VMU sits upside down
    //!          in the controller)
    static inline bool pixel(const uint32_t* frame, uint32_t x, uint32_t y)
    {
        const uint32_t bit = y * VMU_WIDTH + x;
        const uint32_t k = bit / 8;
        // Byte k of the frame is the most significant byte first within each word
        const uint8_t byte = (frame[k / 4] >> (24 - 8 * (k % 4))) & 0xFF;
        return (byte & (0x80 >> (bit % 8))) != 0;
    }
};
