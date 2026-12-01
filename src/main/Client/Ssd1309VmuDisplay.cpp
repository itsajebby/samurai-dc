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
    if (menu.open && menu.diag)
    {
        drawDiag(status, menu, mic, portMode);
    }
    else if (menu.open)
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
    // Right margin: mic level bar while the console is recording, and voice chat
    // playback level beside it
    if (mic.sampling)
    {
        uint32_t h = (static_cast<uint32_t>(mic.peak) * 64) / 32768;
        if (h == 0) h = 1;
        mOled.clearScreenData(118, 64 - h, 6, h, false);
    }
    if (mic.voicePeak > 256)
    {
        const uint32_t h = (static_cast<uint32_t>(mic.voicePeak) * 64) / 32768;
        mOled.clearScreenData(113, 64 - h, 3, h, false);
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
    mOled.setScreenText(19, 44, 1, menu.mic ? "SLOT 2: MIC   " : "SLOT 2: RUMBLE");
    mOled.setScreenText(4, 55, 1, "A:INFO RELEASE:APPLY");
    // Diagnostic: lowest free heap seen, in 100-byte units ("M93" = 9.3 KB)
    uint32_t k = menu.freeHeapLowest / 100;
    if (k > 999) k = 999;
    char m[5] = {'M', static_cast<char>('0' + (k / 100) % 10), static_cast<char>('0' + (k / 10) % 10),
                 static_cast<char>('0' + k % 10), 0};
    mOled.setScreenText(104, 28, 1, m);
}

namespace
{
//! Tiny text builder (no printf in this build)
struct Line
{
    char buf[22];
    uint8_t n = 0;
    Line() { buf[0] = 0; }
    Line& str(const char* s) { while (*s && n < 21) buf[n++] = *s++; buf[n] = 0; return *this; }
    Line& ch(char c) { if (n < 21) { buf[n++] = c; buf[n] = 0; } return *this; }
    Line& hex4(uint16_t v)
    {
        static const char* d = "0123456789ABCDEF";
        for (int s = 12; s >= 0; s -= 4) ch(d[(v >> s) & 0xF]);
        return *this;
    }
    Line& dec3(uint32_t v)
    {
        if (v > 999) v = 999;
        ch(static_cast<char>('0' + v / 100)).ch(static_cast<char>('0' + (v / 10) % 10)).ch(static_cast<char>('0' + v % 10));
        return *this;
    }
};

const char* hatName(GamepadHost::Hat h)
{
    using Hat = GamepadHost::Hat;
    switch (h)
    {
        case Hat::UP: return "U";
        case Hat::UP_RIGHT: return "UR";
        case Hat::RIGHT: return "R";
        case Hat::DOWN_RIGHT: return "DR";
        case Hat::DOWN: return "D";
        case Hat::DOWN_LEFT: return "DL";
        case Hat::LEFT: return "L";
        case Hat::UP_LEFT: return "UL";
        default: return "-";
    }
}
} // namespace

void Ssd1309VmuDisplay::drawDiag(const VmuStore::Status& status, const Menu& menu, const Mic& mic,
                                 uint8_t portMode)
{
    const GamepadHost::Controls& c = menu.controls;

    // Device: driver type and USB vendor:product ID
    Line l0;
    if (menu.input.kind == UsbInputKind::NONE)
    {
        l0.str("NO USB INPUT");
    }
    else
    {
        l0.str(menu.input.type).ch(' ').hex4(menu.input.vid).ch(':').hex4(menu.input.pid);
    }
    mOled.setScreenText(0, 0, 1, l0.buf);

    // Buttons as the Dreamcast sees them; '-' when not pressed
    Line l1;
    l1.ch(c.south ? 'A' : '-').ch(c.east ? 'B' : '-').ch(c.west ? 'X' : '-').ch(c.north ? 'Y' : '-')
      .ch(' ').ch(c.r1 ? 'C' : '-').ch(c.l1 ? 'Z' : '-').ch(c.l3 ? 'D' : '-')
      .ch(' ').ch(c.start ? 'S' : '-').ch(c.menu ? 'M' : '-').ch(c.r3 ? '3' : '-')
      .str(" HAT ").str(hatName(c.hat));
    mOled.setScreenText(0, 9, 1, l1.buf);

    Line l2;
    l2.str("L").dec3(c.l2).str(" R").dec3(c.r2).str(" LS").dec3(c.lx).ch(',').dec3(c.ly);
    mOled.setScreenText(0, 18, 1, l2.buf);

    Line l3;
    l3.str("RS").dec3(c.rx).ch(',').dec3(c.ry);
    mOled.setScreenText(0, 27, 1, l3.buf);

    Line l4;
    l4.str("DRIVE ");
    if (status.driveError) l4.str("ERROR");
    else if (status.source == VmuStore::Source::USB) l4.str("SLOT ").ch(static_cast<char>('0' + status.slot));
    else l4.str("NONE (INTERNAL)");
    if (status.busy) l4.str(" *");
    mOled.setScreenText(0, 36, 1, l4.buf);

    Line l5;
    l5.str(portMode == 2 ? "KBD" : (portMode == 3 ? "MOUSE" : (portMode == 1 ? "PAD" : "SWAP")));
    l5.str(" MIC ");
    if (!mic.enabled) l5.str("OFF");
    else l5.dec3((static_cast<uint32_t>(mic.peak) * 100) / 32767).ch('%');
    l5.str(" V").dec3((static_cast<uint32_t>(mic.voicePeak) * 100) / 32767);
    mOled.setScreenText(0, 45, 1, l5.buf);

    Line l6;
    const uint32_t tenths = menu.freeHeapLowest / 100;
    l6.str("RAM ").dec3(tenths / 10).ch('.').ch(static_cast<char>('0' + tenths % 10)).str("K A:BACK");
    mOled.setScreenText(0, 55, 1, l6.buf);
}
