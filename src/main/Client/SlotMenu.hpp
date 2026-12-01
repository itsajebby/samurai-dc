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
#include "VmuStore.hpp"
#include "pico/time.h"

//! Sits between the USB gamepad and the emulated Dreamcast controller.
//!
//! Hold the gamepad's menu button (Options on a DualShock 4) for half a second to open
//! the menu. While it is open the console sees a neutral controller. D-pad left/right
//! picks a VMU slot, D-pad up/down switches expansion slot 2 between the rumble pack and
//! the microphone, A shows or hides the diagnostics page, and releasing the menu button
//! applies the changes.
class SlotMenu : public GamepadHost
{
public:
    static const uint64_t HOLD_US = 500000;

    SlotMenu(GamepadHost& target, VmuStore& store) :
        mTarget(target), mStore(store), mHeld(false), mOpen(false), mHeldSinceUs(0),
        mPending(1), mPendingMic(false), mLastHat(Hat::NEUTRAL), mDiag(false), mLastSouth(false),
        mRaw()
    {}

    virtual void setControls(const Controls& controls) final
    {
        const uint64_t now = time_us_64();
        mRaw = controls;
        if (controls.menu)
        {
            if (!mHeld)
            {
                mHeld = true;
                mHeldSinceUs = now;
            }
            if (!mOpen && now - mHeldSinceUs > HOLD_US)
            {
                mOpen = true;
                mPending = mStore.getStatus().slot;
                mPendingMic = mStore.micMode();
                mLastHat = controls.hat;
                mDiag = false;
                mLastSouth = controls.south;
            }
        }
        else
        {
            if (mOpen)
            {
                mOpen = false;
                if (mPending != mStore.getStatus().slot)
                {
                    mStore.requestSlot(mPending);
                }
                mStore.setMicMode(mPendingMic);
            }
            mHeld = false;
        }

        if (mOpen)
        {
            if (controls.south && !mLastSouth)
            {
                mDiag = !mDiag;
            }
            mLastSouth = controls.south;
            if (!mDiag && controls.hat != mLastHat)
            {
                if (controls.hat == Hat::LEFT)
                {
                    mPending = (mPending > 1) ? mPending - 1 : VmuStore::NUM_SLOTS;
                }
                else if (controls.hat == Hat::RIGHT)
                {
                    mPending = (mPending < VmuStore::NUM_SLOTS) ? mPending + 1 : 1;
                }
                else if (controls.hat == Hat::UP || controls.hat == Hat::DOWN)
                {
                    mPendingMic = !mPendingMic;
                }
            }
            mLastHat = controls.hat;    // tracked on the diagnostics page too
            Controls neutral = {};
            neutral.hat = Hat::NEUTRAL;
            neutral.lx = neutral.ly = neutral.rx = neutral.ry = 128;
            mTarget.setControls(neutral);
            return;
        }

        mTarget.setControls(controls);
    }

    inline bool isOpen() const { return mOpen; }
    inline uint8_t pendingSlot() const { return mPending; }
    inline bool pendingMic() const { return mPendingMic; }
    inline bool diagOpen() const { return mOpen && mDiag; }
    //! Controls as the USB pad reports them (before the menu blanks them)
    inline Controls rawControls() const { return mRaw; }

private:
    GamepadHost& mTarget;
    VmuStore& mStore;
    bool mHeld;
    volatile bool mOpen;
    uint64_t mHeldSinceUs;
    volatile uint8_t mPending;
    volatile bool mPendingMic;
    Hat mLastHat;
    volatile bool mDiag;
    bool mLastSouth;
    Controls mRaw;
};
