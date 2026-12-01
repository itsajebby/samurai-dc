// Host-side test for client::DreamcastMouse and client::DreamcastKeyboard encoding.
// Build and run from the repo root (one command):
//   g++ -std=c++17 -Wall -Iinc -Iinc/hal/MapleBus -Isrc/clientLib tools/tests/kbmouse_test.cpp
//       -o /tmp/kbmouse_test && /tmp/kbmouse_test
#include "DreamcastMouse.hpp"
#include "DreamcastKeyboard.hpp"
#include <cstdio>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static MaplePacket getCondition(uint32_t fn)
{
    return MaplePacket({.command = COMMAND_GET_CONDITION, .recipientAddr = 0x20, .senderAddr = 0x00, .length = 1}, {fn});
}

int main()
{
    // Mouse: left + middle held, two reports accumulate to dx=+5, dy=-3, wheel up 1
    client::DreamcastMouse mouse;
    mouse.addMotion(0x05, 2, -1, 0);
    mouse.addMotion(0x05, 3, -2, 1);
    MaplePacket out(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(mouse.handlePacket(getCondition(DEVICE_FN_MOUSE), out));
    CHECK(out.frame.command == COMMAND_RESPONSE_DATA_XFER);
    CHECK(out.payload.size() == 6);
    CHECK(out.payload[0] == DEVICE_FN_MOUSE);
    // Active low: left clears bit 2, middle clears bit 3 -> 0xF3
    printf("buttons %08x axes %08x %08x\n", (unsigned)out.payload[1], (unsigned)out.payload[2], (unsigned)out.payload[3]);
    CHECK(out.payload[1] == 0xF3000000);
    // X = 0x205 -> 05 02, Y = 0x1FD -> FD 01
    CHECK(out.payload[2] == 0x0502FD01);
    // Wheel up 1 -> -1 -> 0x1FF -> FF 01; unused axis 0x200 -> 00 02
    CHECK(out.payload[3] == 0xFF010002);
    CHECK(out.payload[4] == 0x00020002 && out.payload[5] == 0x00020002);
    // Movement is consumed by the poll
    MaplePacket out2(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(mouse.handlePacket(getCondition(DEVICE_FN_MOUSE), out2));
    CHECK(out2.payload[2] == 0x00020002);
    // Large movement clamps to 0-0x3FF
    mouse.addMotion(0, 2000, -2000, 0);
    MaplePacket out3(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(mouse.handlePacket(getCondition(DEVICE_FN_MOUSE), out3));
    CHECK(out3.payload[2] == 0xFF030000);
    CHECK(out3.payload[1] == 0xFF000000);

    // Keyboard: left shift + 'a' (HID 0x04) and 'b' (0x05)
    client::DreamcastKeyboard kb(client::DreamcastKeyboard::Language::America,
                                 client::DreamcastKeyboard::Type::Key104,
                                 false, false, false, false, false, false, true);
    CHECK(kb.getFunctionDefinition() == 0x02050080);
    uint8_t keys[6] = {0x04, 0x05, 0, 0, 0, 0};
    kb.setKeys(0x02, keys);
    MaplePacket out4(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(kb.handlePacket(getCondition(DEVICE_FN_KEYBOARD), out4));
    printf("keyboard %08x %08x\n", (unsigned)out4.payload[1], (unsigned)out4.payload[2]);
    // Flycast layout: shift, led, key[0..5] in byte order
    CHECK(out4.payload[1] == 0x02000405);
    CHECK(out4.payload[2] == 0x00000000);

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
