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

#include "pico.h"
// Core 1 functions run from flash (__in_flash) to save RAM. That is safe because they never
// run on core 0, in an interrupt, or while flash is being written: the SDK's flash
// routines (called from flushFlash) restore flash access before they return. read(),
// write() and markDirty() are called by the Maple side on core 0 and stay in RAM.
#include "VmuStore.hpp"
#include "msc_disk.hpp"
#include "Settings.hpp"

#include "hardware/flash.h"
#include "hardware/regs/addressmap.h"
#include "pico/time.h"

#include <string.h>

extern "C" {
#include "ff.h"
}

// How long to wait at power up for a drive before falling back to internal flash
static const uint64_t BOOT_WAIT_US = 3000000;
// How long the VMU stays detached so the console notices it was removed
static const uint64_t DETACH_HOLD_US = 1500000;
// Save after this long without a write from the console
static const uint64_t SAVE_IDLE_US = 1000000;
// The VMU root block (block 255) starts with 16 bytes of 0x55 when formatted
static const uint32_t ROOT_BLOCK = 255;

static uint8_t gImage[VmuStore::IMAGE_SIZE] __attribute__((aligned(4)));
static FATFS gFs;
static FIL gFile;

static const char* const DIR_PATH = "0:/SAMURAI";
static const char* const SLOT_PATH = "0:/SAMURAI/SLOT.TXT";

// Large file transfers are split so no single USB command exceeds this (some drives
// reject very large transfers)
static const UINT IO_CHUNK = 8 * 1024;

__in_flash("vmustore") static bool readAll(FIL* f, uint8_t* buf, UINT len)
{
    for (UINT done = 0; done < len; done += IO_CHUNK)
    {
        UINT n = 0;
        const UINT want = (len - done < IO_CHUNK) ? (len - done) : IO_CHUNK;
        if (f_read(f, buf + done, want, &n) != FR_OK || n != want)
        {
            return false;
        }
    }
    return true;
}

__in_flash("vmustore") static bool writeAll(FIL* f, const uint8_t* buf, UINT len)
{
    for (UINT done = 0; done < len; done += IO_CHUNK)
    {
        UINT n = 0;
        const UINT want = (len - done < IO_CHUNK) ? (len - done) : IO_CHUNK;
        if (f_write(f, buf + done, want, &n) != FR_OK || n != want)
        {
            return false;
        }
    }
    return true;
}

__in_flash("vmustore") static void slotPath(char* out, size_t len, uint8_t slot)
{
    // "0:/SAMURAI/VMU<n>.BIN" (avoids pulling printf into this path)
    static const char prefix[] = "0:/SAMURAI/VMU";
    static const char suffix[] = ".BIN";
    if (len < sizeof(prefix) + sizeof(suffix) + 1)
    {
        out[0] = 0;
        return;
    }
    memcpy(out, prefix, sizeof(prefix) - 1);
    out[sizeof(prefix) - 1] = static_cast<char>('0' + slot);
    memcpy(&out[sizeof(prefix)], suffix, sizeof(suffix));
}

__in_flash("vmustore") static bool imageFormatted()
{
    const uint8_t* root = &gImage[ROOT_BLOCK * VmuStore::BLOCK_SIZE];
    for (uint32_t i = 0; i < 16; ++i)
    {
        if (root[i] != 0x55)
        {
            return false;
        }
    }
    return true;
}

VmuStore::VmuStore(uint32_t flashOffset, std::function<void()> formatFn) :
    mFlashOffset(flashOffset),
    mFormatFn(formatFn),
    mLock(),
    mDirty{},
    mLastWriteUs(0),
    mLastActivityUs(0),
    mWantAttached(false),
    mAttached(false),
    mRequestedSlot(0),
    mPhase(Phase::BOOT_WAIT),
    mPhaseStartUs(0),
    mSource(Source::NONE),
    mSlot(1),
    mDriveMounted(false),
    mFileOpen(false),
    mDriveError(false),
    mBusy(false),
    mMicMode(false),
    mSettingsDirty(false)
{
    critical_section_init(&mLock);
}

//
// Core 0 side
//

uint32_t VmuStore::getMemorySize()
{
    return IMAGE_SIZE;
}

const uint8_t* VmuStore::read(uint32_t offset, uint32_t& size)
{
    if (offset >= IMAGE_SIZE)
    {
        size = 0;
        return nullptr;
    }
    if (offset + size > IMAGE_SIZE)
    {
        size = IMAGE_SIZE - offset;
    }
    mLastActivityUs = time_us_64();
    return &gImage[offset];
}

bool VmuStore::write(uint32_t offset, const void* data, uint32_t& size)
{
    if (offset >= IMAGE_SIZE)
    {
        size = 0;
        return false;
    }
    if (offset + size > IMAGE_SIZE)
    {
        size = IMAGE_SIZE - offset;
    }
    critical_section_enter_blocking(&mLock);
    memcpy(&gImage[offset], data, size);
    markDirty(offset, size);
    critical_section_exit(&mLock);
    const uint64_t now = time_us_64();
    mLastWriteUs = now;
    mLastActivityUs = now;
    return true;
}

uint64_t VmuStore::getLastActivityTime()
{
    return mLastActivityUs;
}

// Caller holds mLock
void VmuStore::markDirty(uint32_t offset, uint32_t size)
{
    if (size == 0)
    {
        return;
    }
    for (uint32_t b = offset / BLOCK_SIZE; b <= (offset + size - 1) / BLOCK_SIZE; ++b)
    {
        mDirty[b / 32] |= (1u << (b % 32));
    }
}

//
// Core 1 side
//

__in_flash("vmustore") void VmuStore::requestSlot(uint8_t slot)
{
    if (slot >= 1 && slot <= NUM_SLOTS)
    {
        mRequestedSlot = slot;
    }
}

__in_flash("vmustore") void VmuStore::setMicMode(bool mic)
{
    if (mic != mMicMode)
    {
        mMicMode = mic;
        mSettingsDirty = true;
    }
}

__in_flash("vmustore") VmuStore::Status VmuStore::getStatus()
{
    Status s;
    s.source = mSource;
    s.slot = (mRequestedSlot != 0) ? mRequestedSlot : mSlot;
    s.busy = mBusy || mPhase != Phase::RUNNING;
    s.driveError = mDriveError;
    return s;
}

__in_flash("vmustore") bool VmuStore::anyDirty()
{
    bool dirty = false;
    critical_section_enter_blocking(&mLock);
    for (uint32_t i = 0; i < NUM_BLOCKS / 32 && !dirty; ++i)
    {
        dirty = (mDirty[i] != 0);
    }
    critical_section_exit(&mLock);
    return dirty;
}

__in_flash("vmustore") bool VmuStore::flush()
{
    if (!anyDirty())
    {
        return true;
    }
    mBusy = true;
    bool ok = false;
    if (mSource == Source::USB)
    {
        ok = flushUsb();
    }
    else if (mSource == Source::FLASH)
    {
        ok = flushFlash();
    }
    mBusy = false;
    return ok;
}

__in_flash("vmustore") bool VmuStore::flushUsb()
{
    if (!mFileOpen)
    {
        return false;
    }
    // Write runs of consecutive dirty blocks straight from the image. Each block's dirty
    // bit is cleared before it is written, so if the console changes it meanwhile it is
    // marked dirty again and saved on the next pass.
    uint32_t b = 0;
    while (b < NUM_BLOCKS)
    {
        critical_section_enter_blocking(&mLock);
        while (b < NUM_BLOCKS && !(mDirty[b / 32] & (1u << (b % 32))))
        {
            ++b;
        }
        const uint32_t first = b;
        while (b < NUM_BLOCKS && (mDirty[b / 32] & (1u << (b % 32))))
        {
            mDirty[b / 32] &= ~(1u << (b % 32));
            ++b;
        }
        critical_section_exit(&mLock);

        const uint32_t count = b - first;
        if (count == 0)
        {
            break;
        }
        if (f_lseek(&gFile, first * BLOCK_SIZE) != FR_OK
            || !writeAll(&gFile, &gImage[first * BLOCK_SIZE], count * BLOCK_SIZE))
        {
            // Put the bits back so nothing is silently dropped
            critical_section_enter_blocking(&mLock);
            for (uint32_t i = first; i < first + count; ++i)
            {
                mDirty[i / 32] |= (1u << (i % 32));
            }
            critical_section_exit(&mLock);
            return false;
        }
    }
    return f_sync(&gFile) == FR_OK;
}

__in_flash("vmustore") bool VmuStore::flushFlash()
{
    const uint32_t blocksPerSector = FLASH_SECTOR_SIZE / BLOCK_SIZE;
    for (uint32_t sector = 0; sector < IMAGE_SIZE / FLASH_SECTOR_SIZE; ++sector)
    {
        bool dirty = false;
        critical_section_enter_blocking(&mLock);
        for (uint32_t b = sector * blocksPerSector; b < (sector + 1) * blocksPerSector; ++b)
        {
            if (mDirty[b / 32] & (1u << (b % 32)))
            {
                dirty = true;
                mDirty[b / 32] &= ~(1u << (b % 32));
            }
        }
        critical_section_exit(&mLock);

        if (dirty)
        {
            // Core 0's code runs from RAM in this build, so it keeps serving the console
            // while flash is busy. Programming straight from the image is safe: if the
            // console writes this sector meanwhile, it is marked dirty again and rewritten.
            const uint32_t addr = mFlashOffset + sector * FLASH_SECTOR_SIZE;
            flash_range_erase(addr, FLASH_SECTOR_SIZE);
            flash_range_program(addr, &gImage[sector * FLASH_SECTOR_SIZE], FLASH_SECTOR_SIZE);
        }
    }
    return true;
}

__in_flash("vmustore") void VmuStore::loadFlash()
{
    memcpy(gImage, reinterpret_cast<const void*>(XIP_BASE + mFlashOffset), IMAGE_SIZE);
    memset(mDirty, 0, sizeof(mDirty));
    if (!imageFormatted())
    {
        // Blank flash: format it, and the writes mark the image dirty so it gets saved
        mFormatFn();
    }
    mSource = Source::FLASH;
}

__in_flash("vmustore") bool VmuStore::mountDrive()
{
    if (f_mount(&gFs, "0:", 1) != FR_OK)
    {
        return false;
    }
    FRESULT r = f_mkdir(DIR_PATH);
    if (r != FR_OK && r != FR_EXIST)
    {
        return false;
    }
    settings_load_from_drive();
    return true;
}

__in_flash("vmustore") uint8_t VmuStore::loadSlotNumber()
{
    FIL f;
    uint8_t slot = 1;
    if (f_open(&f, SLOT_PATH, FA_READ) == FR_OK)
    {
        // "<slot><R or M>": VMU slot, then expansion slot 2 (rumble or mic)
        char c[2] = {0, 0};
        UINT n = 0;
        if (f_read(&f, c, 2, &n) == FR_OK && n >= 1 && c[0] >= '1' && c[0] < '1' + NUM_SLOTS)
        {
            slot = c[0] - '0';
        }
        if (n == 2 && !mSettingsDirty)
        {
            mMicMode = (c[1] == 'M');
        }
        f_close(&f);
    }
    return slot;
}

__in_flash("vmustore") void VmuStore::saveSlotNumber(uint8_t slot)
{
    FIL f;
    if (f_open(&f, SLOT_PATH, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK)
    {
        const char c[2] = {static_cast<char>('0' + slot), mMicMode ? 'M' : 'R'};
        UINT n = 0;
        f_write(&f, c, 2, &n);
        f_close(&f);
        mSettingsDirty = false;
    }
}

__in_flash("vmustore") bool VmuStore::loadUsb(uint8_t slot)
{
    char path[32];
    slotPath(path, sizeof(path), slot);
    if (f_open(&gFile, path, FA_READ | FA_WRITE | FA_OPEN_ALWAYS) != FR_OK)
    {
        return false;
    }
    mFileOpen = true;

    bool ok = false;
    if (f_size(&gFile) == IMAGE_SIZE)
    {
        ok = readAll(&gFile, gImage, IMAGE_SIZE);
        memset(mDirty, 0, sizeof(mDirty));
        if (ok && !imageFormatted())
        {
            mFormatFn();
        }
    }
    else
    {
        // New slot (or a file of the wrong size): start from a freshly formatted VMU
        memset(gImage, 0, IMAGE_SIZE);
        mFormatFn();
        memset(mDirty, 0, sizeof(mDirty));
        ok = f_lseek(&gFile, 0) == FR_OK
             && writeAll(&gFile, gImage, IMAGE_SIZE)
             && f_truncate(&gFile) == FR_OK
             && f_sync(&gFile) == FR_OK;
    }

    if (!ok)
    {
        f_close(&gFile);
        mFileOpen = false;
        return false;
    }
    mSource = Source::USB;
    mSlot = slot;
    saveSlotNumber(slot);
    return true;
}

__in_flash("vmustore") void VmuStore::process(uint64_t nowUs)
{
    if (mPhaseStartUs == 0)
    {
        mPhaseStartUs = nowUs;
    }

    // Track the drive coming and going
    const bool driveReady = msc_disk_ready();
    if (mDriveMounted && !driveReady)
    {
        mDriveMounted = false;
        mFileOpen = false;
        f_unmount("0:");
    }
    if (!driveReady)
    {
        mDriveError = false;    // a new drive gets a fresh try
    }
    else if (!mDriveMounted && !mDriveError)
    {
        mBusy = true;
        mDriveMounted = mountDrive();
        mDriveError = !mDriveMounted;
        if (mDriveMounted && mRequestedSlot == 0)
        {
            mRequestedSlot = loadSlotNumber();
        }
        mBusy = false;
    }

    const uint8_t wantSlot = (mRequestedSlot != 0) ? mRequestedSlot : 1;
    const Source want = (mDriveMounted && !mDriveError) ? Source::USB : Source::FLASH;

    switch (mPhase)
    {
        case Phase::BOOT_WAIT:
        {
            if (want == Source::USB || nowUs - mPhaseStartUs > BOOT_WAIT_US)
            {
                mBusy = true;
                if (want != Source::USB || !loadUsb(wantSlot))
                {
                    mDriveError = (want == Source::USB);
                    loadFlash();
                }
                mBusy = false;
                mWantAttached = true;
                mPhase = Phase::RUNNING;
            }
        }
        break;

        case Phase::RUNNING:
        {
            if (want != mSource || (want == Source::USB && wantSlot != mSlot))
            {
                mWantAttached = false;
                mPhase = Phase::DETACHING;
                mPhaseStartUs = nowUs;
            }
            else if (mSettingsDirty && mSource == Source::USB)
            {
                mBusy = true;
                saveSlotNumber(mSlot);
                mBusy = false;
            }
            else if (anyDirty() && nowUs - mLastWriteUs > SAVE_IDLE_US)
            {
                if (!flush() && mSource == Source::USB)
                {
                    mDriveError = true;
                }
            }
        }
        break;

        case Phase::DETACHING:
        {
            if (!mAttached && nowUs - mPhaseStartUs > DETACH_HOLD_US)
            {
                mBusy = true;
                // Save what the console wrote to the old image, if it is still there
                if (mSource == Source::FLASH || (mSource == Source::USB && mFileOpen && driveReady))
                {
                    flush();
                }
                if (mFileOpen)
                {
                    f_close(&gFile);
                    mFileOpen = false;
                }
                if (want != Source::USB || !loadUsb(wantSlot))
                {
                    mDriveError = (want == Source::USB);
                    loadFlash();
                }
                mBusy = false;
                mWantAttached = true;
                mPhase = Phase::RUNNING;
            }
        }
        break;
    }
}
