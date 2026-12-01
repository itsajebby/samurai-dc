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

#include "hal/System/SystemMemory.hpp"
#include "pico/sync.h"

#include <stdint.h>
#include <functional>

//! VMU storage with slot switching.
//!
//! One 128 KB VMU image lives in RAM. The Maple side (core 0) reads and writes only that
//! image, so every access returns in a few microseconds. Core 1 calls process(), which
//! loads the image from and saves it back to one of two places:
//!  - the USB flash drive: one file per slot, /SAMURAI/VMU<n>.BIN (slots 1-8)
//!  - the Pico's internal flash (the same area stock DreamPicoPort uses), when no drive
//!    is plugged in
//!
//! Whenever the image changes (boot, drive plugged or pulled, slot change), the VMU is
//! detached from the console first and reattached once the new image is loaded, the
//! same as pulling a real VMU and inserting another.
class VmuStore : public SystemMemory
{
public:
    static const uint32_t IMAGE_SIZE = 128 * 1024;
    static const uint32_t BLOCK_SIZE = 512;
    static const uint32_t NUM_BLOCKS = IMAGE_SIZE / BLOCK_SIZE;
    static const uint8_t NUM_SLOTS = 8;

    enum class Source : uint8_t
    {
        NONE = 0,   //!< Nothing loaded yet (VMU detached)
        FLASH,      //!< Internal flash fallback
        USB         //!< File on the USB flash drive
    };

    struct Status
    {
        Source source;
        uint8_t slot;       //!< Slot loaded from the drive (1-8)
        bool busy;          //!< Swapping images or saving
        bool driveError;    //!< The drive is present but the VMU file could not be used
    };

    //! @param[in] flashOffset  Offset into flash of the fallback area (sector aligned)
    //! @param[in] formatFn  Formats the RAM image as an empty VMU (DreamcastStorage::format)
    VmuStore(uint32_t flashOffset, std::function<void()> formatFn);

    // SystemMemory, called from core 0
    virtual uint32_t getMemorySize() final;
    virtual const uint8_t* read(uint32_t offset, uint32_t& size) final;
    virtual bool write(uint32_t offset, const void* data, uint32_t& size) final;
    virtual uint64_t getLastActivityTime() final;

    //! Core 1: runs the load/save state machine. Blocks while a drive read or write is
    //! in progress (USB keeps being serviced during that time).
    void process(uint64_t nowUs);

    //! Asks for a different drive slot (1-8). Takes effect from process().
    void requestSlot(uint8_t slot);

    //! @returns the current status, for the display
    Status getStatus();

    //! Expansion slot 2 holds the microphone (true) or the rumble pack (false). Saved on the
    //! drive with the slot number.
    inline bool micMode() const { return mMicMode; }
    void setMicMode(bool mic);

    //! @returns true when core 0 should have the VMU attached to the console
    inline bool wantAttached() const { return mWantAttached; }

    //! Core 0 reports whether the VMU is attached to the console right now
    inline void setAttached(bool attached) { mAttached = attached; }

private:
    void markDirty(uint32_t offset, uint32_t size);
    bool anyDirty();
    bool takeDirtyBlock(uint32_t& block);
    bool flush();
    bool flushUsb();
    bool flushFlash();
    bool loadUsb(uint8_t slot);
    void loadFlash();
    bool mountDrive();
    void saveSlotNumber(uint8_t slot);
    uint8_t loadSlotNumber();

private:
    enum class Phase : uint8_t
    {
        BOOT_WAIT,      //!< Waiting briefly for a drive at power up
        RUNNING,        //!< Image loaded and attached
        DETACHING       //!< Waiting for the console to notice the VMU is gone
    };

    const uint32_t mFlashOffset;
    std::function<void()> mFormatFn;
    critical_section_t mLock;
    uint32_t mDirty[NUM_BLOCKS / 32];
    volatile uint64_t mLastWriteUs;
    volatile uint64_t mLastActivityUs;
    volatile bool mWantAttached;
    volatile bool mAttached;
    volatile uint8_t mRequestedSlot;
    Phase mPhase;
    uint64_t mPhaseStartUs;
    Source mSource;
    uint8_t mSlot;
    bool mDriveMounted;
    bool mFileOpen;
    bool mDriveError;
    volatile bool mBusy;
    volatile bool mMicMode;
    volatile bool mSettingsDirty;
};
