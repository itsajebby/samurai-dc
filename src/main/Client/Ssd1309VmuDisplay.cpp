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
    mImg{}
{
    mI2c.addDevice(&mOled);
}

void Ssd1309VmuDisplay::task()
{
    mI2c.process();
}

void Ssd1309VmuDisplay::draw(const uint32_t* frame, const VmuStore::Status& status, const Menu& menu)
{
    mOled.clearScreen();
    if (menu.open)
    {
        drawMenu(status, menu);
    }
    else
    {
        drawVmu(frame);
        drawStatus(status);
    }
    mOled.queueScreenWrite();
}

void Ssd1309VmuDisplay::drawVmu(const uint32_t* frame)
{
    // Panel page format: 8 pages of 96 column bytes, bit 0 is the top row of its page
    memset(mImg, 0, sizeof(mImg));
    for (uint32_t y = 0; y < VMU_HEIGHT; ++y)
    {
        for (uint32_t x = 0; x < VMU_WIDTH; ++x)
        {
            if (!pixel(frame, x, y))
            {
                continue;
            }
            const uint32_t dx = mRotate180 ? (VMU_WIDTH - 1 - x) : x;
            const uint32_t dy = mRotate180 ? (VMU_HEIGHT - 1 - y) : y;
            for (uint32_t sy = 0; sy < 2; ++sy)
            {
                const uint32_t row = dy * 2 + sy;
                mImg[(row / 8) * 96 + dx * 2] |= (1 << (row % 8));
                mImg[(row / 8) * 96 + dx * 2 + 1] |= (1 << (row % 8));
            }
        }
    }
    mOled.setScreenData(16, 0, mImg, 96, 64, Ssd1309::DataFormat::EIGHT_BIT_ROWS);
}

void Ssd1309VmuDisplay::drawStatus(const VmuStore::Status& status)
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
}

void Ssd1309VmuDisplay::drawMenu(const VmuStore::Status& status, const Menu& menu)
{
    mOled.setScreenText(40, 2, 1, "VMU SLOT");
    char s[2] = {static_cast<char>('0' + menu.slot), 0};
    mOled.setScreenText(54, 18, 4, s);
    mOled.setScreenText(20, 25, 3, "<");
    mOled.setScreenText(93, 25, 3, ">");
    if (status.source == VmuStore::Source::USB)
    {
        mOled.setScreenText(19, 55, 1, "RELEASE TO LOAD");
    }
    else
    {
        mOled.setScreenText(40, 55, 1, "NO DRIVE");
    }
}
