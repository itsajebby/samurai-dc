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

//! Settings from SAMURAI/CONFIG.TXT on the flash drive. Read when the drive mounts; if the
//! file is missing, a commented default is written. Fields are read by both cores.
struct Settings
{
    volatile bool oledFlip;             //!< undo the console's 180 degree VMU rotation
    volatile uint16_t swapGapMs;        //!< empty time when a device in the port changes
    volatile bool mouseWheelInvert;
    volatile uint8_t rumblePercent;     //!< 0-100
    volatile uint16_t micGainPercent;   //!< 25-400, on top of the console's gain
    volatile uint32_t version;          //!< bumps whenever the file is (re)loaded
};

extern Settings gSettings;

//! Core 1, with FatFs volume "0:" mounted: loads CONFIG.TXT, or writes the default.
//! Also hands any hidmap lines to the generic HID driver.
void settings_load_from_drive();
