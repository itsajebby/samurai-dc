// Host-side test for HidGamepad (generic HID gamepad parser). Build and run from the repo root:
//   mkdir -p /tmp/hidstub && printf "#pragma once\n#define __in_flash(g)\n" > /tmp/hidstub/pico.h
//   g++ -std=c++17 -Wall -I/tmp/hidstub -Iinc -Isrc/hal/Usb/Host tools/tests/hid_gamepad_test.cpp
//       src/hal/Usb/Host/HidGamepad.cpp -o /tmp/hid_gamepad_test && /tmp/hid_gamepad_test
//   (one command; split here for width)
#include "HidGamepad.hpp"
#include <cstdio>
#include <cstring>
#include <cassert>
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

int main() {
    // 1) TinyUSB-style gamepad: X Y Z Rz Rx Ry int8, hat 1-8, 32 buttons, no report ID
    const uint8_t d1[] = {
        0x05,0x01, 0x09,0x05, 0xA1,0x01,
        0x05,0x01, 0x09,0x30, 0x09,0x31, 0x09,0x32, 0x09,0x35, 0x09,0x33, 0x09,0x34,
        0x15,0x81, 0x25,0x7F, 0x95,0x06, 0x75,0x08, 0x81,0x02,
        0x05,0x01, 0x09,0x39, 0x15,0x01, 0x25,0x08, 0x35,0x00, 0x46,0x3B,0x01, 0x65,0x14,
        0x95,0x01, 0x75,0x08, 0x81,0x02,
        0x05,0x09, 0x19,0x01, 0x29,0x20, 0x15,0x00, 0x25,0x01, 0x95,0x20, 0x75,0x01, 0x81,0x02,
        0xC0 };
    HidGamepad g1;
    CHECK(g1.parse(d1, sizeof(d1), 0x1234, 0x5678));
    // x=-128 (left), y=127 (down), z=0, rz=0, rx=127, ry=-128, hat=3 (E), buttons 2 (south) + 10 (start)
    uint8_t r1[] = { 0x80, 0x7F, 0x00, 0x00, 0x7F, 0x80, 0x03, 0x02, 0x02, 0x00, 0x00 };
    GamepadHost::Controls c;
    CHECK(g1.decode(r1, sizeof(r1), c));
    printf("1: lx=%d ly=%d rx=%d ry=%d l2=%d r2=%d hat=%d south=%d start=%d west=%d\n",
           c.lx, c.ly, c.rx, c.ry, c.l2, c.r2, (int)c.hat, c.south, c.start, c.west);
    CHECK(c.lx == 0); CHECK(c.ly == 255);
    CHECK(c.rx == 255); CHECK(c.ry == 0);          // has Rx/Ry -> right stick
    CHECK(c.l2 == 0 && c.r2 == 0);                 // centred Z/Rz are not triggers
    CHECK(c.hat == GamepadHost::Hat::RIGHT);
    CHECK(c.south && c.start && !c.west);
    // hat 0 = released (out of 1-8 range)
    r1[6] = 0; CHECK(g1.decode(r1, sizeof(r1), c)); CHECK(c.hat == GamepadHost::Hat::NEUTRAL);

    // 2) DirectInput PS-style pad: report ID 1, X Y Z Rz 0-255 (max written as 1 byte 0xFF,
    //    a common slip), 4-bit hat 0-7 with null state, 13 buttons + 3 padding bits
    const uint8_t d2[] = {
        0x05,0x01, 0x09,0x05, 0xA1,0x01, 0x85,0x01,
        0x09,0x30, 0x09,0x31, 0x09,0x32, 0x09,0x35, 0x15,0x00, 0x25,0xFF, 0x75,0x08, 0x95,0x04, 0x81,0x02,
        0x09,0x39, 0x15,0x00, 0x25,0x07, 0x75,0x04, 0x95,0x01, 0x81,0x42,
        0x05,0x09, 0x19,0x01, 0x29,0x0D, 0x15,0x00, 0x25,0x01, 0x75,0x01, 0x95,0x0D, 0x81,0x02,
        0x75,0x07, 0x95,0x01, 0x81,0x03,
        0xC0 };
    HidGamepad g2;
    CHECK(g2.parse(d2, sizeof(d2), 0x1111, 0x2222));
    // id=1, x=0, y=128, z=255, rz=10, hat=6 (W) in low nibble, buttons: 1 (west), 5 (L1), 8 (R2)
    // bit layout: hat occupies bits 0-3 of byte 4, buttons start at bit 4
    // button1 -> bit4, button5 -> bit8 (byte5 bit0), button8 -> bit11 (byte5 bit3)
    uint8_t r2[] = { 0x01, 0x00, 0x80, 0xFF, 0x0A, 0x16, 0x09, 0x00 };
    CHECK(g2.decode(r2, sizeof(r2), c));
    printf("2: lx=%d ly=%d rx=%d ry=%d l2=%d r2=%d hat=%d west=%d l1=%d\n",
           c.lx, c.ly, c.rx, c.ry, c.l2, c.r2, (int)c.hat, c.west, c.l1);
    CHECK(c.lx == 0); CHECK(c.ly == 128);
    CHECK(c.rx == 255); CHECK(c.ry == 10);          // no Rx/Ry -> Z/Rz is right stick
    CHECK(c.hat == GamepadHost::Hat::LEFT);
    CHECK(c.west); CHECK(c.l1); CHECK(c.r2 == 255); CHECK(c.l2 == 0);
    // wrong report ID is ignored
    r2[0] = 2; CHECK(!g2.decode(r2, sizeof(r2), c));
    // hat null state (8) -> neutral
    r2[0] = 1; r2[5] = 0x08; CHECK(g2.decode(r2, sizeof(r2), c)); CHECK(c.hat == GamepadHost::Hat::NEUTRAL);

    // 3) Keyboard descriptor must not be taken as a gamepad
    const uint8_t d3[] = { 0x05,0x01, 0x09,0x06, 0xA1,0x01, 0x05,0x07, 0x19,0xE0, 0x29,0xE7,
                           0x15,0x00, 0x25,0x01, 0x75,0x01, 0x95,0x08, 0x81,0x02, 0xC0 };
    HidGamepad g3;
    CHECK(!g3.parse(d3, sizeof(d3), 0, 0));

    // 4) Settings-file button map: swap buttons 1 and 2 for g2's VID:PID (1111:2222)
    HidButtonMap m;
    CHECK(HidGamepad::parseMap("1111:2222, south ,WEST,east,NORTH", m));
    CHECK(m.vid == 0x1111 && m.pid == 0x2222);
    CHECK(!HidGamepad::parseMap("1111:2222,BOGUS", m) );
    CHECK(!HidGamepad::parseMap("nothex", m));
    CHECK(HidGamepad::parseMap("1111:2222,SOUTH,WEST,EAST,NORTH", m));
    HidGamepad::setRuntimeMaps(&m, 1);
    // Same report as before: HID button 1 held -> now SOUTH instead of WEST
    uint8_t r2b[] = { 0x01, 0x00, 0x80, 0xFF, 0x0A, 0x16, 0x09, 0x00 };
    CHECK(g2.decode(r2b, sizeof(r2b), c));
    CHECK(c.south && !c.west);
    HidGamepad::setRuntimeMaps(nullptr, 0);
    CHECK(g2.decode(r2b, sizeof(r2b), c));
    CHECK(c.west && !c.south);

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
