// Host-side test for client::DreamcastMicrophone (Maple mic protocol encoding).
// Build and run from the repo root (one command):
//   g++ -std=c++17 -Wall -Iinc -Iinc/hal/MapleBus -Isrc/clientLib tools/tests/mic_test.cpp
//       -o /tmp/mic_test && /tmp/mic_test
//
// Expected bytes follow Flycast's maple_microphone (memory byte order); this project's
// Maple words put the first byte in the most significant position.
#include "DreamcastMicrophone.hpp"
#include <cstdio>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

struct FakeSource : public MicSource
{
    bool running = false;
    bool eight = false;
    uint8_t lastGain = 0;
    void start(bool e) override { running = true; eight = e; }
    void stop() override { running = false; }
    uint32_t read(int16_t* out, uint32_t max, uint8_t gain) override
    {
        lastGain = gain;
        const int16_t s[3] = {0x1234, -2, 0x7FFF};
        uint32_t n = max < 3 ? max : 3;
        for (uint32_t i = 0; i < n; ++i) out[i] = s[i];
        return n;
    }
};

static MaplePacket cmd(uint8_t sub, uint8_t dt1)
{
    MaplePacket p({.command = COMMAND_MIC_CONTROL, .recipientAddr = 0x02, .senderAddr = 0x00, .length = 2},
                  {DEVICE_FN_AUDIO_INPUT, (static_cast<uint32_t>(sub) << 24) | (static_cast<uint32_t>(dt1) << 16)});
    return p;
}

int main()
{
    FakeSource src;
    client::DreamcastMicrophone mic(src);

    // Start sampling, 8 kHz, 16-bit: DT1 = 0x80 | (1 << 2)
    MaplePacket out(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(mic.handlePacket(cmd(0x02, 0x84), out));
    CHECK(out.frame.command == COMMAND_RESPONSE_ACK);
    CHECK(src.running && src.eight);
    CHECK(mic.isSampling());

    // Get samples with gain 0x0F
    MaplePacket out2(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(mic.handlePacket(cmd(0x01, 0x0F), out2));
    CHECK(out2.frame.command == COMMAND_RESPONSE_DATA_XFER);
    CHECK(src.lastGain == 0x0F);
    // function, status, then 3 samples in 2 words
    CHECK(out2.payload.size() == 4);
    CHECK(out2.payload[0] == DEVICE_FN_AUDIO_INPUT);
    // status byte: sampling (0x04) | 8 kHz (0x01); gain; 0; count 3
    printf("status word %08x\n", (unsigned)out2.payload[1]);
    CHECK(out2.payload[1] == 0x050F0003);
    // samples little-endian: 34 12 | FE FF || FF 7F | 00 00
    printf("sample words %08x %08x\n", (unsigned)out2.payload[2], (unsigned)out2.payload[3]);
    CHECK(out2.payload[2] == 0x3412FEFF);
    CHECK(out2.payload[3] == 0xFF7F0000);

    // u-law mode at 11 kHz: DT1 = 0x80 | 0x01
    MaplePacket out3(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(mic.handlePacket(cmd(0x02, 0x81), out3));
    CHECK(!src.eight);
    MaplePacket out4(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(mic.handlePacket(cmd(0x01, 0x0F), out4));
    CHECK(out4.payload.size() == 3);
    CHECK(((out4.payload[1] >> 24) & 0xFF) == 0x06);    // sampling | u-law
    printf("ulaw word %08x\n", (unsigned)out4.payload[2]);
    // G.711 u-law (worked by hand): 0x1234 -> 0xAD, -2 -> 0x7F, 0x7FFF -> 0x80; 4th byte unused
    CHECK(out4.payload[2] == 0xAD7F8000);

    // Stop
    MaplePacket out5(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(mic.handlePacket(cmd(0x02, 0x00), out5));
    CHECK(!src.running && !mic.isSampling());

    // Other commands are not the mic's
    MaplePacket other({.command = COMMAND_GET_CONDITION, .recipientAddr = 0x02, .senderAddr = 0x00, .length = 1},
                      {DEVICE_FN_AUDIO_INPUT});
    MaplePacket out6(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(!mic.handlePacket(other, out6));

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
