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

#include "VmuDisplay.hpp"
#include "I2cDriver.hpp"
#include "Ssd1309.hpp"

//! 128x64 SSD1309 (and compatible) I2C OLED: the VMU picture at 2x (96x64) in the middle,
//! slot status in the left margin
class Ssd1309VmuDisplay : public VmuDisplay
{
public:
    //! @param[in] rotate180  True to undo the console's 180 degree rotation
    Ssd1309VmuDisplay(uint32_t i2cIdx, uint32_t sdaPin, uint8_t addr, bool rotate180);

    virtual void draw(const uint32_t* frame, const VmuStore::Status& status, const Menu& menu,
                      const Mic& mic, uint8_t portMode) final;
    virtual void task() final;
    inline void setRotate180(bool rotate) { mRotate180 = rotate; }

private:
    void drawVmu(const uint32_t* frame);
    void drawStatus(const VmuStore::Status& status, const Mic& mic);
    void drawMenu(const VmuStore::Status& status, const Menu& menu);
    void drawDiag(const VmuStore::Status& status, const Menu& menu, const Mic& mic, uint8_t portMode);

    I2cDriver mI2c;
    Ssd1309 mOled;
    bool mRotate180;
    uint8_t mPage[96];    //!< one 8-pixel-high band of the 2x VMU picture
};
