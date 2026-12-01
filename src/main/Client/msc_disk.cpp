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

// FatFs disk I/O on top of TinyUSB's mass storage host. One drive is supported: the
// first one plugged in becomes FatFs volume "0:".
//
// Reads and writes block until the transfer finishes, calling tuh_task() meanwhile so
// the rest of USB (the controller) keeps running. They must only be called from the
// core that runs USB, and never from inside a TinyUSB callback.

#include "msc_disk.hpp"

#include "tusb.h"
#include "pico/time.h"

extern "C" {
#include "ff.h"
#include "diskio.h"
}

static volatile uint8_t gDevAddr = 0;      // 0 = no drive
static volatile bool gReady = false;       // inquiry done, capacity known
static volatile bool gBusy = false;
static volatile bool gIoOk = false;

static const uint64_t IO_TIMEOUT_US = 2000000;

CFG_TUH_MEM_SECTION static struct {
    TUH_EPBUF_TYPE_DEF(scsi_inquiry_resp_t, inquiry);
} gScsiResp;

bool msc_disk_ready()
{
    return gReady && gDevAddr != 0 && tuh_msc_mounted(gDevAddr);
}

static bool inquiry_complete_cb(uint8_t dev_addr, tuh_msc_complete_data_t const* cb_data)
{
    if (cb_data->csw->status == 0 && dev_addr == gDevAddr)
    {
        gReady = true;
    }
    return true;
}

extern "C" void tuh_msc_mount_cb(uint8_t dev_addr)
{
    if (gDevAddr == 0)
    {
        gDevAddr = dev_addr;
        gReady = false;
        tuh_msc_inquiry(dev_addr, 0, &gScsiResp.inquiry, inquiry_complete_cb, 0);
    }
}

extern "C" void tuh_msc_umount_cb(uint8_t dev_addr)
{
    if (dev_addr == gDevAddr)
    {
        gDevAddr = 0;
        gReady = false;
        gBusy = false;
    }
}

static bool io_complete_cb(uint8_t dev_addr, tuh_msc_complete_data_t const* cb_data)
{
    (void)dev_addr;
    gIoOk = (cb_data->csw->status == 0);
    gBusy = false;
    return true;
}

//! Waits for the current transfer, servicing USB meanwhile
static DRESULT wait_io()
{
    const uint64_t start = time_us_64();
    while (gBusy)
    {
        tuh_task();
        if (gDevAddr == 0 || time_us_64() - start > IO_TIMEOUT_US)
        {
            gBusy = false;
            return RES_ERROR;
        }
    }
    return gIoOk ? RES_OK : RES_ERROR;
}

extern "C" DSTATUS disk_status(BYTE pdrv)
{
    return (pdrv == 0 && msc_disk_ready()) ? 0 : STA_NODISK;
}

extern "C" DSTATUS disk_initialize(BYTE pdrv)
{
    return disk_status(pdrv);
}

extern "C" DRESULT disk_read(BYTE pdrv, BYTE* buff, LBA_t sector, UINT count)
{
    if (pdrv != 0 || !msc_disk_ready())
    {
        return RES_NOTRDY;
    }
    gBusy = true;
    if (!tuh_msc_read10(gDevAddr, 0, buff, sector, (uint16_t)count, io_complete_cb, 0))
    {
        gBusy = false;
        return RES_ERROR;
    }
    return wait_io();
}

extern "C" DRESULT disk_write(BYTE pdrv, const BYTE* buff, LBA_t sector, UINT count)
{
    if (pdrv != 0 || !msc_disk_ready())
    {
        return RES_NOTRDY;
    }
    gBusy = true;
    if (!tuh_msc_write10(gDevAddr, 0, buff, sector, (uint16_t)count, io_complete_cb, 0))
    {
        gBusy = false;
        return RES_ERROR;
    }
    return wait_io();
}

extern "C" DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void* buff)
{
    if (pdrv != 0 || !msc_disk_ready())
    {
        return RES_NOTRDY;
    }
    switch (cmd)
    {
        case CTRL_SYNC:
            return RES_OK;
        case GET_SECTOR_COUNT:
            *((LBA_t*)buff) = tuh_msc_get_block_count(gDevAddr, 0);
            return RES_OK;
        case GET_SECTOR_SIZE:
            *((WORD*)buff) = (WORD)tuh_msc_get_block_size(gDevAddr, 0);
            return RES_OK;
        case GET_BLOCK_SIZE:
            *((DWORD*)buff) = 1;
            return RES_OK;
        default:
            return RES_PARERR;
    }
}
