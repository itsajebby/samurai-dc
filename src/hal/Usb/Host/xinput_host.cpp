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
// Parsing, enumeration and the periodic task run from flash (__in_flash) to save RAM:
// they are only called from the USB task, never from an interrupt.
#include "xinput_host.hpp"
#include "GamepadHost.hpp"
#include "RumbleState.hpp"
#include "InputHosts.hpp"

#include "tusb.h"
#include "host/usbh.h"
#include "host/usbh_pvt.h"

#include <string.h>

namespace
{

enum class PadType : uint8_t
{
    NONE = 0,
    X360,   //!< Xbox 360 wired protocol (class FF, subclass 5D, protocol 01)
    X360W,  //!< Xbox 360 wireless receiver, one interface per pad (FF, 5D, 81)
    XONE    //!< Xbox One / Series GIP protocol (class FF, subclass 47, protocol D0)
};

struct Pad
{
    PadType type;
    uint8_t daddr;
    uint8_t itf;
    uint8_t epIn;
    uint8_t epOut;
    uint16_t inSize;
    volatile bool outBusy;
    uint8_t initStage;  //!< start-up packets sent so far
    bool started;       //!< all start-up packets sent
    uint8_t gipSeq;
    uint8_t lastRumble;
    uint64_t lastRumbleUs;
    bool guide;         //!< Xbox One guide button (comes in its own message)
    bool present;       //!< wireless: a pad is linked to this receiver slot
    bool ledPending;    //!< wireless: light the player LED once linked
    uint16_t vid;
    uint16_t pid;
};

const uint8_t MAX_PADS = 4;    // a wireless receiver has four pad slots
Pad gPads[MAX_PADS] = {};

CFG_TUH_MEM_SECTION struct
{
    TUH_EPBUF_DEF(in, 64);
    TUH_EPBUF_DEF(out, 64);
} gBuf[MAX_PADS];

GamepadHost* gHost = nullptr;
const RumbleState* gRumble = nullptr;

Pad* findPad(uint8_t daddr)
{
    for (uint8_t i = 0; i < MAX_PADS; ++i)
    {
        if (gPads[i].type != PadType::NONE && gPads[i].daddr == daddr)
        {
            return &gPads[i];
        }
    }
    return nullptr;
}

uint8_t padIndex(const Pad* p)
{
    return static_cast<uint8_t>(p - gPads);
}

bool armIn(Pad* p)
{
    const uint8_t i = padIndex(p);
    if (!usbh_edpt_claim(p->daddr, p->epIn))
    {
        return false;
    }
    if (!usbh_edpt_xfer(p->daddr, p->epIn, gBuf[i].in, p->inSize))
    {
        usbh_edpt_release(p->daddr, p->epIn);
        return false;
    }
    return true;
}

bool sendOut(Pad* p, const uint8_t* data, uint16_t len)
{
    if (p->epOut == 0 || p->outBusy || len > 64)
    {
        return false;
    }
    const uint8_t i = padIndex(p);
    if (!usbh_edpt_claim(p->daddr, p->epOut))
    {
        return false;
    }
    memcpy(gBuf[i].out, data, len);
    p->outBusy = true;
    if (!usbh_edpt_xfer(p->daddr, p->epOut, gBuf[i].out, len))
    {
        p->outBusy = false;
        usbh_edpt_release(p->daddr, p->epOut);
        return false;
    }
    return true;
}

GamepadHost::Hat toHat(bool up, bool down, bool left, bool right)
{
    using Hat = GamepadHost::Hat;
    if (up && left) return Hat::UP_LEFT;
    if (up && right) return Hat::UP_RIGHT;
    if (down && left) return Hat::DOWN_LEFT;
    if (down && right) return Hat::DOWN_RIGHT;
    if (up) return Hat::UP;
    if (down) return Hat::DOWN;
    if (left) return Hat::LEFT;
    if (right) return Hat::RIGHT;
    return Hat::NEUTRAL;
}

inline int16_t le16(const uint8_t* b)
{
    return static_cast<int16_t>(b[0] | (b[1] << 8));
}

//! Signed 16-bit stick axis to 0-255 (128 = centre)
inline uint8_t axis(int16_t v)
{
    return static_cast<uint8_t>((static_cast<int32_t>(v) + 32768) >> 8);
}

//! Same, flipped: XInput Y is positive up, the Dreamcast's is 0 up
inline uint8_t axisInv(int16_t v)
{
    return static_cast<uint8_t>(255 - axis(v));
}

void sendNeutral()
{
    if (gHost)
    {
        GamepadHost::Controls c = {};
        c.hat = GamepadHost::Hat::NEUTRAL;
        c.lx = c.ly = c.rx = c.ry = 128;
        gHost->setControls(c);
    }
}

__in_flash("usbhost") void parseX360(const uint8_t* b, uint32_t len, bool wireless = false)
{
    // 20-byte report: 00 14, buttons (2 bytes), LT, RT, LX, LY, RX, RY (int16 LE). The
    // wireless receiver carries the same layout (its length byte differs).
    if (len < 14 || !gHost || (!wireless && (b[0] != 0x00 || b[1] < 0x14)))
    {
        return;
    }
    GamepadHost::Controls c = {};
    c.hat = toHat(b[2] & 0x01, b[2] & 0x02, b[2] & 0x04, b[2] & 0x08);
    c.start = b[2] & 0x10;
    const bool back = b[2] & 0x20;
    c.l3 = b[2] & 0x40;
    c.r3 = b[2] & 0x80;
    c.l1 = b[3] & 0x01;
    c.r1 = b[3] & 0x02;
    const bool guide = b[3] & 0x04;
    c.south = b[3] & 0x10;
    c.east = b[3] & 0x20;
    c.west = b[3] & 0x40;
    c.north = b[3] & 0x80;
    c.menu = back || guide;
    c.l2 = b[4];
    c.r2 = b[5];
    c.lx = axis(le16(&b[6]));
    c.ly = axisInv(le16(&b[8]));
    c.rx = axis(le16(&b[10]));
    c.ry = axisInv(le16(&b[12]));
    gHost->setControls(c);
}

//! Wireless receiver packet (as Linux's xpad handles it): byte 0 bit 3 = presence change
//! (byte 1 bit 7 = pad linked); byte 1 == 1 = input, a wired-style report from byte 4
__in_flash("usbhost") void parseX360W(Pad* p, const uint8_t* b, uint32_t len)
{
    if (len < 2)
    {
        return;
    }
    if (b[0] & 0x08)
    {
        const bool present = b[1] & 0x80;
        if (present && !p->present)
        {
            p->present = true;
            p->ledPending = true;
            usb_input_connected(UsbInputKind::GAMEPAD, p->vid, p->pid, "X360W");
        }
        else if (!present && p->present)
        {
            p->present = false;
            usb_input_disconnected(UsbInputKind::GAMEPAD);
            sendNeutral();
        }
        return;
    }
    if (b[1] == 0x01 && len >= 4 + 14 && p->present)
    {
        parseX360(b + 4, len - 4, true);
    }
}

__in_flash("usbhost") void parseXone(Pad* p, const uint8_t* b, uint32_t len)
{
    if (len < 4)
    {
        return;
    }
    if (b[0] == 0x07 && len >= 5)
    {
        // Guide button message
        p->guide = b[4] & 0x01;
        return;
    }
    // 0x20: input report, payload from byte 4
    if (b[0] != 0x20 || len < 18 || !gHost)
    {
        return;
    }
    GamepadHost::Controls c = {};
    c.start = b[4] & 0x04;          // Menu
    const bool view = b[4] & 0x08;  // View
    c.south = b[4] & 0x10;
    c.east = b[4] & 0x20;
    c.west = b[4] & 0x40;
    c.north = b[4] & 0x80;
    c.hat = toHat(b[5] & 0x01, b[5] & 0x02, b[5] & 0x04, b[5] & 0x08);
    c.l1 = b[5] & 0x10;
    c.r1 = b[5] & 0x20;
    c.l3 = b[5] & 0x40;
    c.r3 = b[5] & 0x80;
    c.menu = view || p->guide;
    // Triggers are 10-bit
    c.l2 = static_cast<uint8_t>((b[6] | (b[7] << 8)) >> 2);
    c.r2 = static_cast<uint8_t>((b[8] | (b[9] << 8)) >> 2);
    c.lx = axis(le16(&b[10]));
    c.ly = axisInv(le16(&b[12]));
    c.rx = axis(le16(&b[14]));
    c.ry = axisInv(le16(&b[16]));
    gHost->setControls(c);
}

//
// TinyUSB class driver callbacks
//

bool xinput_init(void)
{
    memset(gPads, 0, sizeof(gPads));
    return true;
}

bool xinput_deinit(void)
{
    return true;
}

__in_flash("usbhost") bool xinput_open(uint8_t rhport, uint8_t daddr, tusb_desc_interface_t const* itf, uint16_t max_len)
{
    (void)rhport;
    if (itf->bInterfaceClass != TUSB_CLASS_VENDOR_SPECIFIC)
    {
        return false;
    }
    PadType type = PadType::NONE;
    if (itf->bInterfaceSubClass == 0x5D && itf->bInterfaceProtocol == 0x01)
    {
        type = PadType::X360;
    }
    else if (itf->bInterfaceSubClass == 0x5D && itf->bInterfaceProtocol == 0x81)
    {
        type = PadType::X360W;
    }
    else if (itf->bInterfaceSubClass == 0x47 && itf->bInterfaceProtocol == 0xD0
             && itf->bInterfaceNumber == 0 && itf->bNumEndpoints >= 2)
    {
        // Interface 0 carries the gamepad; the other GIP interfaces are audio/accessories
        type = PadType::XONE;
    }
    if (type == PadType::NONE)
    {
        return false;
    }

    Pad* p = nullptr;
    for (uint8_t i = 0; i < MAX_PADS; ++i)
    {
        if (gPads[i].type == PadType::NONE)
        {
            p = &gPads[i];
            break;
        }
    }
    if (!p)
    {
        return false;
    }
    memset(p, 0, sizeof(*p));

    // Walk this interface's descriptors for its interrupt endpoints (a 360 pad has a
    // vendor descriptor in between, so skip anything that is not an endpoint)
    uint8_t const* desc = reinterpret_cast<uint8_t const*>(itf);
    uint8_t const* end = desc + max_len;
    desc = tu_desc_next(desc);
    while (desc < end && tu_desc_type(desc) != TUSB_DESC_INTERFACE)
    {
        if (tu_desc_type(desc) == TUSB_DESC_ENDPOINT)
        {
            tusb_desc_endpoint_t const* ep = reinterpret_cast<tusb_desc_endpoint_t const*>(desc);
            if (ep->bmAttributes.xfer == TUSB_XFER_INTERRUPT)
            {
                if (!tuh_edpt_open(daddr, ep))
                {
                    return false;
                }
                if (tu_edpt_dir(ep->bEndpointAddress) == TUSB_DIR_IN)
                {
                    if (p->epIn == 0)
                    {
                        p->epIn = ep->bEndpointAddress;
                        p->inSize = tu_edpt_packet_size(ep);
                        if (p->inSize > 64) p->inSize = 64;
                    }
                }
                else if (p->epOut == 0)
                {
                    p->epOut = ep->bEndpointAddress;
                }
            }
        }
        desc = tu_desc_next(desc);
    }
    if (p->epIn == 0)
    {
        return false;
    }
    p->type = type;
    p->daddr = daddr;
    p->itf = itf->bInterfaceNumber;
    return true;
}

bool xinput_set_config(uint8_t daddr, uint8_t itf_num)
{
    Pad* p = findPad(daddr);
    if (p && p->itf == itf_num)
    {
        uint16_t vid = 0, pid = 0;
        tuh_vid_pid_get(daddr, &vid, &pid);
        p->vid = vid;
        p->pid = pid;
        if (p->type != PadType::X360W)
        {
            // Wireless pads count as connected once they link (see parseX360W)
            usb_input_connected(UsbInputKind::GAMEPAD, vid, pid,
                                p->type == PadType::XONE ? "XONE" : "X360");
        }
        armIn(p);
    }
    usbh_driver_set_config_complete(daddr, itf_num);
    return true;
}

bool xinput_xfer_cb(uint8_t daddr, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    Pad* p = findPad(daddr);
    if (!p)
    {
        return false;
    }
    if (ep_addr == p->epIn)
    {
        if (result == XFER_RESULT_SUCCESS)
        {
            const uint8_t* b = gBuf[padIndex(p)].in;
            if (p->type == PadType::X360)
            {
                parseX360(b, xferred_bytes);
            }
            else if (p->type == PadType::X360W)
            {
                parseX360W(p, b, xferred_bytes);
            }
            else
            {
                parseXone(p, b, xferred_bytes);
            }
        }
        armIn(p);
    }
    else if (ep_addr == p->epOut)
    {
        p->outBusy = false;
    }
    return true;
}

void xinput_close(uint8_t daddr)
{
    Pad* p = findPad(daddr);
    if (p)
    {
        const bool counted = (p->type != PadType::X360W) || p->present;
        p->type = PadType::NONE;
        if (counted)
        {
            usb_input_disconnected(UsbInputKind::GAMEPAD);
            sendNeutral();
        }
    }
}

const usbh_class_driver_t gXinputDriver = {
    .name = "XINPUT",
    .init = xinput_init,
    .deinit = xinput_deinit,
    .open = xinput_open,
    .set_config = xinput_set_config,
    .xfer_cb = xinput_xfer_cb,
    .close = xinput_close
};

} // namespace

extern "C" usbh_class_driver_t const* usbh_app_driver_get_cb(uint8_t* driver_count)
{
    *driver_count = 1;
    return &gXinputDriver;
}

void xinput_set_targets(GamepadHost* host, const RumbleState* rumble)
{
    gHost = host;
    gRumble = rumble;
}

bool xinput_connected()
{
    for (uint8_t i = 0; i < MAX_PADS; ++i)
    {
        if (gPads[i].type != PadType::NONE)
        {
            return true;
        }
    }
    return false;
}

__in_flash("usbhost") void xinput_task(uint64_t nowUs)
{
    for (uint8_t i = 0; i < MAX_PADS; ++i)
    {
        Pad* p = &gPads[i];
        if (p->type == PadType::NONE || p->epOut == 0)
        {
            continue;
        }
        if (!p->started)
        {
            if (p->type == PadType::XONE)
            {
                // GIP start-up, as Linux's xpad driver does it: "power on", then the
                // packet some Xbox One S pads need before they send any input
                if (p->initStage == 0)
                {
                    const uint8_t powerOn[] = {0x05, 0x20, p->gipSeq, 0x01, 0x00};
                    if (sendOut(p, powerOn, sizeof(powerOn))) { ++p->gipSeq; p->initStage = 1; }
                }
                else
                {
                    const uint8_t sInit[] = {0x05, 0x20, p->gipSeq, 0x0F, 0x06};
                    if (sendOut(p, sInit, sizeof(sInit))) { ++p->gipSeq; p->started = true; }
                }
            }
            else if (p->type == PadType::X360W)
            {
                // Ask the receiver whether a pad is linked to this slot
                const uint8_t inquiry[12] = {0x08, 0x00, 0x0F, 0xC0};
                p->started = sendOut(p, inquiry, sizeof(inquiry));
            }
            else
            {
                // Light player 1
                const uint8_t led[] = {0x01, 0x03, 0x06};
                p->started = sendOut(p, led, sizeof(led));
            }
            continue;
        }

        if (p->type == PadType::X360W)
        {
            if (!p->present)
            {
                continue;
            }
            if (p->ledPending)
            {
                // Player 1 LED on
                const uint8_t led[12] = {0x00, 0x00, 0x08, 0x46};
                if (sendOut(p, led, sizeof(led))) p->ledPending = false;
                continue;
            }
        }

        const uint8_t level = gRumble ? gRumble->level(nowUs) : 0;
        // Send on change, and refresh every 500 ms while running
        if (level != p->lastRumble || (level != 0 && nowUs - p->lastRumbleUs > 500000))
        {
            bool sent;
            if (p->type == PadType::XONE)
            {
                const uint8_t pct = static_cast<uint8_t>((level * 100 + 127) / 255);
                const uint8_t rumble[] = {0x09, 0x00, p->gipSeq, 0x09, 0x00, 0x0F, 0x00, 0x00,
                                          pct, pct, 0xFF, 0x00, 0x00};
                sent = sendOut(p, rumble, sizeof(rumble));
                if (sent) ++p->gipSeq;
            }
            else if (p->type == PadType::X360W)
            {
                const uint8_t rumble[12] = {0x00, 0x01, 0x0F, 0xC0, 0x00, level, level};
                sent = sendOut(p, rumble, sizeof(rumble));
            }
            else
            {
                const uint8_t rumble[] = {0x00, 0x08, 0x00, level, level, 0x00, 0x00, 0x00};
                sent = sendOut(p, rumble, sizeof(rumble));
            }
            if (sent)
            {
                p->lastRumble = level;
                p->lastRumbleUs = nowUs;
            }
        }
    }
}
