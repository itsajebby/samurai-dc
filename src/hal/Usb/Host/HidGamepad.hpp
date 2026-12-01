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

#include "GamepadHost.hpp"
#include <stdint.h>

//! Generic USB HID gamepad / joystick.
//!
//! parse() reads the HID report descriptor and records where each button, axis and hat
//! switch sits in the input report. decode() turns an input report into Controls.
//!
//! Default mapping (the layout most DirectInput pads share, PlayStation-style order):
//!   button 1 west (X), 2 south (A), 3 east (B), 4 north (Y), 5 L1, 6 R1, 7 L2, 8 R2,
//!   9 select/share (menu), 10 start, 11 L3, 12 R3, 13 home (menu)
//!   X/Y left stick; right stick Rx/Ry when the pad has them (then Z/Rz are the
//!   triggers), otherwise Z/Rz. Pads that differ get an entry in the override table in
//!   HidGamepad.cpp, keyed by USB vendor and product ID.
//! A button order for one controller, from the settings file
struct HidButtonMap
{
    uint16_t vid;
    uint16_t pid;
    uint8_t map[16];    //!< logical button for HID buttons 1-16 (see HidGamepad.cpp)
};

class HidGamepad
{
public:
    static const uint8_t MAX_RUNTIME_MAPS = 4;

    //! Replaces the button maps loaded from the settings file. Pads already connected pick
    //! them up on their next report.
    static void setRuntimeMaps(const HidButtonMap* maps, uint8_t count);

    //! Parses "VVVV:PPPP,b1,b2,..." where each b is WEST, SOUTH, EAST, NORTH, L1, R1, L2,
    //! R2, MENU, START, L3, R3 or NONE (case-insensitive), for HID buttons 1, 2 ...
    //! @returns true if the text was valid
    static bool parseMap(const char* text, HidButtonMap& out);

    HidGamepad();

    //! @returns true if the descriptor holds a gamepad or joystick with at least one
    //!          button or axis
    bool parse(const uint8_t* desc, uint16_t len, uint16_t vid, uint16_t pid);

    //! Decodes one input report (starting with the report ID byte if the device uses IDs)
    //! @returns false if the report is not the gamepad's
    bool decode(const uint8_t* report, uint16_t len, GamepadHost::Controls& out) const;

private:
    enum Role : uint8_t
    {
        ROLE_NONE = 0,
        ROLE_BUTTON,    //!< usage = button number (1-32)
        ROLE_X, ROLE_Y, ROLE_Z, ROLE_RX, ROLE_RY, ROLE_RZ,
        ROLE_SLIDER, ROLE_HAT,
        ROLE_ACCEL, ROLE_BRAKE,
        ROLE_DPAD_UP, ROLE_DPAD_DOWN, ROLE_DPAD_RIGHT, ROLE_DPAD_LEFT
    };

    struct Field
    {
        uint8_t reportId;
        uint8_t role;
        uint8_t button;     //!< button number for ROLE_BUTTON
        uint8_t bitSize;
        uint16_t bitOffset;
        int32_t lmin;
        int32_t lmax;
    };

    static const uint8_t MAX_FIELDS = 32;

    void addField(uint8_t reportId, uint16_t bitOffset, uint8_t bitSize, uint16_t page,
                  uint16_t usage, int32_t lmin, int32_t lmax);
    static int32_t extract(const uint8_t* data, uint16_t dataLen, uint16_t bitOffset,
                           uint8_t bitSize, bool isSigned, bool& ok);
    static uint8_t scale(int32_t v, int32_t lmin, int32_t lmax);
    void applyMaps() const;

    Field mFields[MAX_FIELDS];
    uint8_t mNumFields;
    bool mUsesReportIds;
    uint8_t mGamepadReportId;
    mutable uint8_t mButtonMap[16];     //!< HID button n+1 -> logical button (see .cpp)
    mutable uint32_t mMapVersion;       //!< runtime map version mButtonMap was built from
    uint16_t mVid;
    uint16_t mPid;
    bool mHasRx;
    bool mHasRy;
    bool mHasZ;
    bool mHasRz;
    bool mZCentred;     //!< Z rests mid-range (a stick axis, not a trigger)
    bool mRzCentred;
};
