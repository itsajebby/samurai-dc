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

struct FakeSink : public VoiceSink
{
    uint32_t rate = 0;
    uint8_t volume = 0;
    std::vector<int16_t> got;
    void setRate(uint32_t hz) override { rate = hz; }
    void setVolume(uint8_t v) override { volume = v; }
    void push(const int16_t* s, uint32_t n) override { got.insert(got.end(), s, s + n); }
    uint32_t queued() const override { return static_cast<uint32_t>(got.size()); }
    uint32_t capacity() const override { return 1023; }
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

    // --- Voice chat extension ---
    // Without a sink the voice subcommands are unknown, like a real mic
    MaplePacket outV0(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(mic.handlePacket(cmd(0x10, 0), outV0));
    CHECK(outV0.frame.command == COMMAND_RESPONSE_UNKNOWN_COMMAND);

    FakeSink sink;
    client::DreamcastMicrophone vmic(src, &sink);
    MaplePacket outV1(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(vmic.handlePacket(cmd(0x10, 0), outV1));
    CHECK(outV1.frame.command == COMMAND_RESPONSE_DATA_XFER);
    CHECK(outV1.payload.size() == 4);
    CHECK(outV1.payload[1] == 0x53444356);              // "SDCV" in memory order
    CHECK(outV1.payload[2] == 0x01000001);              // version 1, max 256 samples (LE)
    CHECK(outV1.payload[3] == 0xFF030303);              // capacity 1023 LE, rates 3, formats 3

    // u-law play at 8 kHz: 3 samples, count in bytes 2-3 of the command word (LE)
    // Command word memory bytes: 11 01 03 00 -> our word 0x11010300
    // Samples (u-law): 0xAD 0x7F 0x80 (the encoder's output for 0x1234, -2, 0x7FFF)
    MaplePacket play({.command = COMMAND_MIC_CONTROL, .recipientAddr = 0x02, .senderAddr = 0x00, .length = 3},
                     {DEVICE_FN_AUDIO_INPUT, 0x11010300, 0xAD7F8000});
    MaplePacket outV2(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(vmic.handlePacket(play, outV2));
    CHECK(outV2.frame.command == COMMAND_RESPONSE_DATA_XFER);
    CHECK(sink.rate == 8000);
    CHECK(sink.got.size() == 3);
    printf("ulaw decoded %d %d %d\n", sink.got[0], sink.got[1], sink.got[2]);
    // u-law is lossy: within the step size of the original values
    CHECK(sink.got.size() == 3 && sink.got[0] > 0x1100 && sink.got[0] < 0x1300);
    CHECK(sink.got.size() == 3 && sink.got[1] >= -8 && sink.got[1] <= 0);
    CHECK(sink.got.size() == 3 && sink.got[2] > 30000);
    // Reply: queued 3, free 1020 (LE pairs)
    CHECK(outV2.payload[1] == 0x0300FC03);

    // 16-bit play at 11 kHz: count 2, samples 0x1234 and -2 (LE bytes 34 12 FE FF)
    MaplePacket play16({.command = COMMAND_MIC_CONTROL, .recipientAddr = 0x02, .senderAddr = 0x00, .length = 3},
                       {DEVICE_FN_AUDIO_INPUT, 0x11040200, 0x3412FEFF});
    MaplePacket outV3(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(vmic.handlePacket(play16, outV3));
    CHECK(sink.rate == 11025);
    CHECK(sink.got.size() == 5 && sink.got[3] == 0x1234 && sink.got[4] == -2);

    // Count larger than the data sent is clamped to the data
    MaplePacket playBad({.command = COMMAND_MIC_CONTROL, .recipientAddr = 0x02, .senderAddr = 0x00, .length = 3},
                        {DEVICE_FN_AUDIO_INPUT, 0x11016400, 0x00000000});
    MaplePacket outV4(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(vmic.handlePacket(playBad, outV4));
    CHECK(sink.got.size() == 9);    // 4 u-law bytes in one word

    // Volume
    MaplePacket outV5(MaplePacket::Frame::defaultFrame(), std::vector<uint32_t>{});
    CHECK(vmic.handlePacket(cmd(0x12, 0x80), outV5));
    CHECK(outV5.frame.command == COMMAND_RESPONSE_ACK && sink.volume == 0x80);

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
