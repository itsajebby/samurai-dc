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

#include "Settings.hpp"
#include "HidGamepad.hpp"

#include <string.h>
#include <stdlib.h>

extern "C" {
#include "ff.h"
}

Settings gSettings = {true, 1500, false, 100, 100, 0};

static const char* const CONFIG_PATH = "0:/SAMURAI/CONFIG.TXT";

static const char DEFAULT_CONFIG[] =
    "# samurai-dc settings. Lines are key=value; # starts a comment.\r\n"
    "# Saved changes apply the next time the drive is plugged in or the adapter boots.\r\n"
    "\r\n"
    "# 1 = undo the Dreamcast's upside-down VMU picture, 0 = show it as sent\r\n"
    "oled_flip=1\r\n"
    "\r\n"
    "# How long the port or a slot stays empty when its device changes (ms, 500-5000)\r\n"
    "swap_gap_ms=1500\r\n"
    "\r\n"
    "# 1 = reverse the mouse wheel\r\n"
    "mouse_wheel_invert=0\r\n"
    "\r\n"
    "# Rumble strength for USB pads (0-100)\r\n"
    "rumble_percent=100\r\n"
    "\r\n"
    "# Extra mic gain on top of the game's own setting (25-400, 100 = none)\r\n"
    "mic_gain_percent=100\r\n"
    "\r\n"
    "# Button order for a generic USB pad whose buttons land in the wrong places.\r\n"
    "# hidmap=VID:PID,then what HID buttons 1, 2, 3 ... do, from:\r\n"
    "#   WEST SOUTH EAST NORTH L1 R1 L2 R2 MENU START L3 R3 NONE\r\n"
    "# (Dreamcast A = SOUTH, B = EAST, X = WEST, Y = NORTH, C = R1, Z = L1.)\r\n"
    "# The diagnostics screen (menu, then A) shows a pad's VID:PID and which button is which.\r\n"
    "# Up to 4 hidmap lines. Example:\r\n"
    "# hidmap=1234:5678,SOUTH,EAST,WEST,NORTH,L1,R1,L2,R2,MENU,START,L3,R3\r\n";

//! Reads one line (FatFs is built without f_gets). @returns false at end of file
static bool readLine(FIL* f, char* buf, uint32_t size)
{
    uint32_t n = 0;
    bool any = false;
    char c;
    UINT got = 0;
    while (f_read(f, &c, 1, &got) == FR_OK && got == 1)
    {
        any = true;
        if (c == '\n') break;
        if (n + 1 < size) buf[n++] = c;
    }
    buf[n] = 0;
    return any;
}

static long clampValue(long v, long lo, long hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

void settings_load_from_drive()
{
    FIL f;
    if (f_open(&f, CONFIG_PATH, FA_READ) != FR_OK)
    {
        if (f_open(&f, CONFIG_PATH, FA_WRITE | FA_CREATE_NEW) == FR_OK)
        {
            UINT n = 0;
            f_write(&f, DEFAULT_CONFIG, sizeof(DEFAULT_CONFIG) - 1, &n);
            f_close(&f);
        }
        gSettings.version = gSettings.version + 1;
        return;
    }

    HidButtonMap maps[HidGamepad::MAX_RUNTIME_MAPS];
    uint8_t numMaps = 0;
    char line[160];
    while (readLine(&f, line, sizeof(line)))
    {
        // Strip comment and line ending
        char* hash = strchr(line, '#');
        if (hash) *hash = 0;
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char* key = line;
        char* value = eq + 1;
        while (*key == ' ') ++key;
        for (char* e = key + strlen(key); e > key && (e[-1] == ' '); --e) e[-1] = 0;
        for (char* e = value + strlen(value); e > value && (e[-1] == ' ' || e[-1] == '\r' || e[-1] == '\n'); --e) e[-1] = 0;
        while (*value == ' ') ++value;
        const long v = strtol(value, nullptr, 10);

        if (strcmp(key, "oled_flip") == 0) gSettings.oledFlip = (v != 0);
        else if (strcmp(key, "swap_gap_ms") == 0) gSettings.swapGapMs = static_cast<uint16_t>(clampValue(v, 500, 5000));
        else if (strcmp(key, "mouse_wheel_invert") == 0) gSettings.mouseWheelInvert = (v != 0);
        else if (strcmp(key, "rumble_percent") == 0) gSettings.rumblePercent = static_cast<uint8_t>(clampValue(v, 0, 100));
        else if (strcmp(key, "mic_gain_percent") == 0) gSettings.micGainPercent = static_cast<uint16_t>(clampValue(v, 25, 400));
        else if (strcmp(key, "hidmap") == 0 && numMaps < HidGamepad::MAX_RUNTIME_MAPS)
        {
            if (HidGamepad::parseMap(value, maps[numMaps]))
            {
                ++numMaps;
            }
        }
    }
    f_close(&f);
    HidGamepad::setRuntimeMaps(maps, numMaps);
    gSettings.version = gSettings.version + 1;
}
