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

//! Receives USB boot-protocol keyboard state
class KeyboardHost
{
public:
    virtual ~KeyboardHost() {}
    //! @param[in] modifiers  HID modifier byte (LCtrl, LShift, LAlt, LGui, RCtrl, RShift, RAlt, RGui)
    //! @param[in] keys  Up to 6 pressed keys, HID usage IDs (0 = none)
    virtual void setKeys(uint8_t modifiers, const uint8_t keys[6]) = 0;
};

//! Receives USB mouse movement
class MouseHost
{
public:
    virtual ~MouseHost() {}
    //! @param[in] buttons  HID button bits: bit 0 left, 1 right, 2 middle, 3 back, 4 forward
    //! @param[in] dx, dy  Movement since the last report (right / down positive)
    //! @param[in] wheel  Wheel movement (up positive)
    virtual void addMotion(uint8_t buttons, int16_t dx, int16_t dy, int8_t wheel) = 0;
};

//! Kinds of USB input device
enum class UsbInputKind : uint8_t
{
    NONE = 0,
    GAMEPAD,
    KEYBOARD,
    MOUSE
};

void set_keyboard_host(KeyboardHost* host);
void set_mouse_host(MouseHost* host);

//! Called by the USB drivers when an input device comes or goes
//! @param[in] type  Short driver name for diagnostics ("X360", "HID", "KBD" ...)
void usb_input_connected(UsbInputKind kind, uint16_t vid = 0, uint16_t pid = 0, const char* type = "");
void usb_input_disconnected(UsbInputKind kind);

//! The most recently connected input device, for the diagnostics screen
struct UsbInputInfo
{
    UsbInputKind kind;
    uint16_t vid;
    uint16_t pid;
    const char* type;
};
UsbInputInfo usb_last_input_info();

//! Rumble strength for USB pads, 0-100 %
void usb_set_rumble_scale(uint8_t percent);

//! @returns the kind of the most recently connected input device that is still
//!          connected, or NONE
UsbInputKind usb_preferred_input();
