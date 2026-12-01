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
#include "special_pads.hpp"
#include "GamepadHost.hpp"
#include "RumbleState.hpp"
#include "InputHosts.hpp"

#include "tusb.h"

#include <string.h>

// Everything here runs from flash (__in_flash) to save RAM in copy_to_ram builds; it is
// only called from the USB task, never from an interrupt.

namespace
{

enum class Kind : uint8_t
{
    NONE = 0,
    SWITCH_PRO,
    DUALSENSE
};

struct Pad
{
    Kind kind;
    uint8_t dev;
    uint8_t inst;
    uint8_t step;           //!< start-up step (Switch Pro)
    uint64_t stepUs;        //!< when the current step was sent
    bool ready;
    uint8_t packet;         //!< Switch Pro output packet counter
    uint8_t lastRumble;
    uint64_t lastRumbleUs;
};

Pad gPads[2] = {};
GamepadHost* gHost = nullptr;
const RumbleState* gRumble = nullptr;

__in_flash("usbhost") Pad* find(uint8_t dev, uint8_t inst)
{
    for (Pad& p : gPads)
    {
        if (p.kind != Kind::NONE && p.dev == dev && p.inst == inst) return &p;
    }
    return nullptr;
}

__in_flash("usbhost") GamepadHost::Hat hatFrom(bool up, bool down, bool left, bool right)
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

//
// Switch Pro controller
//
// USB start-up as Linux's hid-nintendo does it: output report 0x80 commands handshake
// (0x02), 3 Mbit (0x03), handshake again, then "no timeout" (0x04, USB only). Then
// subcommands in output report 0x01 (packet counter, 8 bytes of neutral rumble, subcommand,
// argument): 0x03 = input report mode, 0x30 = full reports; 0x30 = player lights, 0x01.
//

const uint8_t SWITCH_STEPS = 6;

__in_flash("usbhost") void switchSubcommand(Pad& p, uint8_t sub, uint8_t arg)
{
    uint8_t buf[11] = {static_cast<uint8_t>(p.packet++ & 0x0F),
                       0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40, sub, arg};
    tuh_hid_send_report(p.dev, p.inst, 0x01, buf, sizeof(buf));
}

__in_flash("usbhost") void switchStep(Pad& p, uint64_t now)
{
    switch (p.step)
    {
        case 0: { const uint8_t c = 0x02; tuh_hid_send_report(p.dev, p.inst, 0x80, &c, 1); } break;
        case 1: { const uint8_t c = 0x03; tuh_hid_send_report(p.dev, p.inst, 0x80, &c, 1); } break;
        case 2: { const uint8_t c = 0x02; tuh_hid_send_report(p.dev, p.inst, 0x80, &c, 1); } break;
        case 3: { const uint8_t c = 0x04; tuh_hid_send_report(p.dev, p.inst, 0x80, &c, 1); } break;
        case 4: switchSubcommand(p, 0x03, 0x30); break;
        case 5: switchSubcommand(p, 0x30, 0x01); break;
        default: break;
    }
    p.stepUs = now;
}

//! 12-bit stick value (centre about 2048, usable range about +-1500) to 0-255
__in_flash("usbhost") uint8_t switchAxis(uint16_t raw, bool invert)
{
    int32_t v = 128 + ((static_cast<int32_t>(raw) - 2048) * 128) / 1500;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    return static_cast<uint8_t>(invert ? 255 - v : v);
}

__in_flash("usbhost") void switchReport(Pad& p, const uint8_t* r, uint16_t len)
{
    if (r[0] == 0x81 || r[0] == 0x21)
    {
        // Reply to a start-up command or subcommand: go straight to the next step
        if (!p.ready)
        {
            p.stepUs = 0;
        }
        return;
    }
    if (r[0] != 0x30 || len < 12 || !gHost)
    {
        return;
    }
    p.ready = true;
    // Byte 3: Y X B A SR SL R ZR; byte 4: - + RS LS Home Capture; byte 5: down up right left SR SL L ZL
    GamepadHost::Controls c = {};
    // Positional: Nintendo B (bottom) = south, A (right) = east, Y (left) = west, X (top) = north
    c.west = r[3] & 0x01;
    c.north = r[3] & 0x02;
    c.south = r[3] & 0x04;
    c.east = r[3] & 0x08;
    c.r1 = r[3] & 0x40;
    c.r2 = (r[3] & 0x80) ? 255 : 0;
    c.start = r[4] & 0x02;
    c.menu = (r[4] & 0x01) || (r[4] & 0x10);    // minus or Home
    c.r3 = r[4] & 0x04;
    c.l3 = r[4] & 0x08;
    c.hat = hatFrom(r[5] & 0x02, r[5] & 0x01, r[5] & 0x08, r[5] & 0x04);
    c.l1 = r[5] & 0x40;
    c.l2 = (r[5] & 0x80) ? 255 : 0;
    const uint16_t lx = r[6] | ((r[7] & 0x0F) << 8);
    const uint16_t ly = (r[7] >> 4) | (r[8] << 4);
    const uint16_t rx = r[9] | ((r[10] & 0x0F) << 8);
    const uint16_t ry = (r[10] >> 4) | (r[11] << 4);
    c.lx = switchAxis(lx, false);
    c.ly = switchAxis(ly, true);    // up is larger on the Switch
    c.rx = switchAxis(rx, false);
    c.ry = switchAxis(ry, true);
    gHost->setControls(c);
}

//
// DualSense (USB): input report 0x01 is LX LY RX RY L2 R2, a counter, then buttons:
// byte 8 = D-pad (hat, 8 = released) | square, cross, circle, triangle in bits 4-7;
// byte 9 = L1 R1 L2 R2 Create Options L3 R3; byte 10 = PS, touchpad, mute.
// Rumble: output report 0x02, flags 0x03 (compatible vibration, haptics select), then the
// right (weak) and left (strong) motors.
//

__in_flash("usbhost") void dualsenseReport(const uint8_t* r, uint16_t len)
{
    if (r[0] != 0x01 || len < 11 || !gHost)
    {
        return;
    }
    using Hat = GamepadHost::Hat;
    static const Hat dirs[8] = {Hat::UP, Hat::UP_RIGHT, Hat::RIGHT, Hat::DOWN_RIGHT,
                                Hat::DOWN, Hat::DOWN_LEFT, Hat::LEFT, Hat::UP_LEFT};
    GamepadHost::Controls c = {};
    c.lx = r[1];
    c.ly = r[2];
    c.rx = r[3];
    c.ry = r[4];
    c.l2 = r[5];
    c.r2 = r[6];
    const uint8_t d = r[8] & 0x0F;
    c.hat = (d < 8) ? dirs[d] : Hat::NEUTRAL;
    c.west = r[8] & 0x10;
    c.south = r[8] & 0x20;
    c.east = r[8] & 0x40;
    c.north = r[8] & 0x80;
    c.l1 = r[9] & 0x01;
    c.r1 = r[9] & 0x02;
    c.l3 = r[9] & 0x40;
    c.r3 = r[9] & 0x80;
    // Same as the DualShock 4 mapping: PS or touchpad = Start, Options = menu
    c.start = (r[10] & 0x01) || (r[10] & 0x02);
    c.menu = (r[9] & 0x20) || (r[9] & 0x10);    // Options or Create
    gHost->setControls(c);
}

__in_flash("usbhost") void dualsenseRumble(Pad& p, uint8_t level)
{
    uint8_t buf[47] = {};
    buf[0] = 0x03;      // valid_flag0: compatible vibration + haptics select
    buf[2] = level;     // right motor
    buf[3] = level;     // left motor
    tuh_hid_send_report(p.dev, p.inst, 0x02, buf, sizeof(buf));
}

__in_flash("usbhost") void neutral()
{
    if (gHost)
    {
        GamepadHost::Controls c = {};
        c.hat = GamepadHost::Hat::NEUTRAL;
        c.lx = c.ly = c.rx = c.ry = 128;
        gHost->setControls(c);
    }
}

} // namespace

__in_flash("usbhost") void special_pads_set_targets(GamepadHost* host, const RumbleState* rumble)
{
    gHost = host;
    gRumble = rumble;
}

__in_flash("usbhost") bool special_pad_mount(uint8_t dev_addr, uint8_t instance, uint16_t vid, uint16_t pid)
{
    Kind kind = Kind::NONE;
    const char* type = "";
    if (vid == 0x057E && pid == 0x2009)
    {
        kind = Kind::SWITCH_PRO;
        type = "SWPRO";
    }
    else if (vid == 0x054C && (pid == 0x0CE6 || pid == 0x0DF2))
    {
        kind = Kind::DUALSENSE;
        type = "DS5";
    }
    if (kind == Kind::NONE)
    {
        return false;
    }
    for (Pad& p : gPads)
    {
        if (p.kind == Kind::NONE)
        {
            memset(&p, 0, sizeof(p));
            p.kind = kind;
            p.dev = dev_addr;
            p.inst = instance;
            p.ready = (kind == Kind::DUALSENSE);
            p.stepUs = 0;
            usb_input_connected(UsbInputKind::GAMEPAD, vid, pid, type);
            tuh_hid_receive_report(dev_addr, instance);
            return true;
        }
    }
    return true;    // ours, but no free slot: ignore it rather than misparse it
}

__in_flash("usbhost") bool special_pad_report(uint8_t dev_addr, uint8_t instance, const uint8_t* report, uint16_t len)
{
    Pad* p = find(dev_addr, instance);
    if (!p || len == 0)
    {
        return p != nullptr;
    }
    if (p->kind == Kind::SWITCH_PRO)
    {
        switchReport(*p, report, len);
    }
    else
    {
        dualsenseReport(report, len);
    }
    return true;
}

__in_flash("usbhost") bool special_pad_umount(uint8_t dev_addr, uint8_t instance)
{
    Pad* p = find(dev_addr, instance);
    if (!p)
    {
        return false;
    }
    p->kind = Kind::NONE;
    usb_input_disconnected(UsbInputKind::GAMEPAD);
    neutral();
    return true;
}

__in_flash("usbhost") void special_pads_task(uint64_t nowUs)
{
    for (Pad& p : gPads)
    {
        if (p.kind == Kind::SWITCH_PRO && !p.ready && p.step < SWITCH_STEPS)
        {
            // Next step on a reply (which resets stepUs to 0) or after 100 ms
            if (p.stepUs == 0 || nowUs - p.stepUs > 100000)
            {
                switchStep(p, nowUs);
                ++p.step;
            }
        }
        else if (p.kind == Kind::DUALSENSE && gRumble)
        {
            const uint8_t level = gRumble->level(nowUs);
            if (level != p.lastRumble || (level != 0 && nowUs - p.lastRumbleUs > 500000))
            {
                dualsenseRumble(p, level);
                p.lastRumble = level;
                p.lastRumbleUs = nowUs;
            }
        }
    }
}
