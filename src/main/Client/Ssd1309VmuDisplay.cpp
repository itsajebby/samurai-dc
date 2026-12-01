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

#include "Ssd1309VmuDisplay.hpp"

#include <string.h>
#include <stdio.h>

Ssd1309VmuDisplay::Ssd1309VmuDisplay(uint32_t i2cIdx, uint32_t sdaPin, uint8_t addr, bool rotate180) :
    mI2c(i2cIdx, 400 * 1000, sdaPin),
    mOled(addr),
    mRotate180(rotate180),
    mPage{}
{
    mI2c.addDevice(&mOled);
}

void Ssd1309VmuDisplay::task()
{
    mI2c.process();
}

void Ssd1309VmuDisplay::draw(const uint32_t* frame, const VmuStore::Status& status, const Menu& menu,
                             const Mic& mic, uint8_t portMode)
{
    mOled.clearScreen();
    if (menu.open)
    {
        drawMenu(status, menu);
    }
    else if (portMode == 2 || portMode == 3)
    {
        // Keyboard or mouse: no VMU on this port
        mOled.setScreenText(portMode == 2 ? 16 : 34, 24, 2, portMode == 2 ? "KEYBOARD" : "MOUSE");
    }
    else
    {
        drawVmu(frame);
        drawStatus(status, mic);
    }
    mOled.queueScreenWrite();
}

void Ssd1309VmuDisplay::drawVmu(const uint32_t* frame)
{
    // Panel page format: a band of 8 rows is 96 column bytes, bit 0 = top row of the band.
    // At 2x, each band holds 4 VMU rows; build and send one band at a time.
    for (uint32_t page = 0; page < 8; ++page)
    {
        memset(mPage, 0, sizeof(mPage));
        for (uint32_t r = 0; r < 4; ++r)
        {
            const uint32_t dy = page * 4 + r;   // VMU row on screen
            const uint32_t y = mRotate180 ? (VMU_HEIGHT - 1 - dy) : dy;
            const uint8_t bits = static_cast<uint8_t>(0x3 << (r * 2));
            for (uint32_t dx = 0; dx < VMU_WIDTH; ++dx)
            {
                const uint32_t x = mRotate180 ? (VMU_WIDTH - 1 - dx) : dx;
                if (pixel(frame, x, y))
                {
                    mPage[dx * 2] |= bits;
                    mPage[dx * 2 + 1] |= bits;
                }
            }
        }
        mOled.setScreenData(16, page * 8, mPage, 96, 8, Ssd1309::DataFormat::EIGHT_BIT_ROWS);
    }
}

void Ssd1309VmuDisplay::drawStatus(const VmuStore::Status& status, const Mic& mic)
{
    // Left margin is 16 pixels: slot number (or "IN" for internal flash) on top,
    // "*" while loading or saving, "!" if the drive could not be used
    if (status.source == VmuStore::Source::USB)
    {
        char s[2] = {static_cast<char>('0' + status.slot), 0};
        mOled.setScreenText(3, 2, 2, s);
    }
    else if (status.source == VmuStore::Source::FLASH)
    {
        mOled.setScreenText(2, 4, 1, "IN");
    }
    if (status.driveError)
    {
        mOled.setScreenText(5, 44, 1, "!");
    }
    if (status.busy)
    {
        mOled.setScreenText(5, 54, 1, "*");
    }
    if (mic.enabled)
    {
        mOled.setScreenText(2, 24, 1, "MC");
    }
    // Right margin: mic level bar while the console is recording
    if (mic.sampling)
    {
        uint32_t h = (static_cast<uint32_t>(mic.peak) * 64) / 32768;
        if (h == 0) h = 1;
        mOled.clearScreenData(118, 64 - h, 6, h, false);
    }
}

void Ssd1309VmuDisplay::drawMenu(const VmuStore::Status& status, const Menu& menu)
{
    mOled.setScreenText(status.source == VmuStore::Source::USB ? 40 : 25, 1, 1,
                        status.source == VmuStore::Source::USB ? "VMU SLOT" : "VMU SLOT NO DRIVE");
    char s[2] = {static_cast<char>('0' + menu.slot), 0};
    mOled.setScreenText(57, 13, 3, s);
    mOled.setScreenText(30, 16, 2, "<");
    mOled.setScreenText(88, 16, 2, ">");
    mOled.setScreenText(19, 42, 1, menu.mic ? "SLOT 2: MIC   " : "SLOT 2: RUMBLE");
    mOled.setScreenText(19, 54, 1, "RELEASE TO APPLY");
    // Diagnostic: lowest free heap seen, in 100-byte units ("M93" = 9.3 KB)
    uint32_t k = menu.freeHeapLowest / 100;
    if (k > 999) k = 999;
    char m[5] = {'M', static_cast<char>('0' + (k / 100) % 10), static_cast<char>('0' + (k / 10) % 10),
                 static_cast<char>('0' + k % 10), 0};
    mOled.setScreenText(104, 28, 1, m);
}
