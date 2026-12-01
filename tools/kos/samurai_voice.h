/* samurai_voice.h - console side of the samurai-dc voice chat extension (KallistiOS).

   Lets a Dreamcast game send other players' voice to the headset plugged into a
   samurai-dc adapter's 3.5 mm jack. The adapter's emulated microphone (in controller
   expansion slot 2) accepts three extra mic-control subcommands; a real Dreamcast mic,
   or an emulator, rejects them, so probe first and fall back if the probe fails.

   Usage:
     maple_device_t *mic = maple_enum_type(0, MAPLE_FUNC_MICROPHONE);
     samurai_voice_info_t info;
     if (mic && samurai_voice_probe(mic, &info)) {
         samurai_voice_set_volume(mic, 200);
         ... every frame, with decoded voice from the network (8 kHz u-law here):
         samurai_voice_play(mic, ulaw, n, SAMURAI_VOICE_ULAW);
     }

   - samurai_voice_probe() blocks for up to 100 ms; call it once (e.g. at menu time).
   - samurai_voice_play() and samurai_voice_set_volume() do not block. They return
     MAPLE_EAGAIN when the mic's frame is busy (for example the sip driver is polling
     samples); keep the samples and try again next frame.
   - Send at most SAMURAI_VOICE_MAX_SAMPLES per call. The adapter buffers about 128 ms
     (info.capacity samples) and drops the oldest when full. samurai_voice_queued() and
     samurai_voice_free() report the adapter's buffer as of the last reply; keep a frame
     or two queued for smooth playback.

   Wire format (see DreamcastMicrophone.hpp in samurai-dc):
     command MAPLE_COMMAND_MICCONTROL, send_buf[0] = MAPLE_FUNC_MICROPHONE,
     send_buf[1] = subcommand | (parameter << 8) | (count << 16), then data.
     0x10 info   -> reply: function, "SDCV", version u16, max samples u16,
                    capacity u16, rates u8 (bit0 8 kHz, bit1 11.025 kHz),
                    formats u8 (bit0 16-bit, bit1 u-law)
     0x11 play   -> parameter bit0 u-law (else 16-bit signed), bit2 11.025 kHz (else
                    8 kHz); reply: function, queued u16, free u16
     0x12 volume -> parameter 0-255; reply ACK

   Not yet compiled against a KallistiOS toolchain: treat as a starting point. */

#ifndef SAMURAI_VOICE_H
#define SAMURAI_VOICE_H

#include <stdint.h>
#include <string.h>
#include <dc/maple.h>
#include <kos/genwait.h>

#define SAMURAI_VOICE_INFO          0x10
#define SAMURAI_VOICE_PLAY          0x11
#define SAMURAI_VOICE_VOLUME        0x12

#define SAMURAI_VOICE_ULAW          0x01    /* samples are 8-bit u-law (else 16-bit signed) */
#define SAMURAI_VOICE_11KHZ         0x04    /* 11025 Hz (else 8000 Hz) */

#define SAMURAI_VOICE_MAX_SAMPLES   256

typedef struct {
    uint16_t version;
    uint16_t max_samples;
    uint16_t capacity;
    uint8_t  rates;
    uint8_t  formats;
} samurai_voice_info_t;

static samurai_voice_info_t samurai_voice__info;
static volatile int samurai_voice__probe_ok;
static volatile uint16_t samurai_voice__queued;
static volatile uint16_t samurai_voice__free;

static inline uint16_t samurai_voice__u16(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

static void samurai_voice__info_cb(maple_state_t *st, maple_frame_t *frm) {
    maple_response_t *resp = (maple_response_t *)frm->recv_buf;
    const uint8_t *d = resp->data;
    (void)st;

    maple_frame_unlock(frm);
    samurai_voice__probe_ok = 0;
    if(resp->response == MAPLE_RESPONSE_DATATRF && resp->data_len >= 4 &&
       ((const uint32_t *)d)[0] == MAPLE_FUNC_MICROPHONE && memcmp(d + 4, "SDCV", 4) == 0) {
        samurai_voice__info.version = samurai_voice__u16(d + 8);
        samurai_voice__info.max_samples = samurai_voice__u16(d + 10);
        samurai_voice__info.capacity = samurai_voice__u16(d + 12);
        samurai_voice__info.rates = d[14];
        samurai_voice__info.formats = d[15];
        samurai_voice__probe_ok = 1;
    }
    genwait_wake_all(frm);
}

static void samurai_voice__play_cb(maple_state_t *st, maple_frame_t *frm) {
    maple_response_t *resp = (maple_response_t *)frm->recv_buf;
    const uint8_t *d = resp->data;
    (void)st;

    maple_frame_unlock(frm);
    if(resp->response == MAPLE_RESPONSE_DATATRF && resp->data_len >= 2) {
        samurai_voice__queued = samurai_voice__u16(d + 4);
        samurai_voice__free = samurai_voice__u16(d + 6);
    }
}

static void samurai_voice__ack_cb(maple_state_t *st, maple_frame_t *frm) {
    (void)st;
    maple_frame_unlock(frm);
}

/* Returns 1 (and fills info if not NULL) if the mic is a samurai-dc adapter with voice
   output, 0 if not (real mic, emulator, timeout). Blocks up to 100 ms. */
static inline int samurai_voice_probe(maple_device_t *dev, samurai_voice_info_t *info) {
    if(!dev || maple_frame_trylock(&dev->frame) < 0)
        return 0;

    maple_frame_init(&dev->frame);
    dev->frame.send_buf[0] = MAPLE_FUNC_MICROPHONE;
    dev->frame.send_buf[1] = SAMURAI_VOICE_INFO;
    dev->frame.cmd = MAPLE_COMMAND_MICCONTROL;
    dev->frame.dst_port = dev->port;
    dev->frame.dst_unit = dev->unit;
    dev->frame.length = 2;
    dev->frame.callback = samurai_voice__info_cb;
    samurai_voice__probe_ok = 0;
    maple_queue_frame(&dev->frame);

    if(genwait_wait(&dev->frame, "samurai_voice_probe", 100) < 0) {
        if(dev->frame.state != MAPLE_FRAME_VACANT)
            dev->frame.state = MAPLE_FRAME_VACANT;
        return 0;
    }
    if(samurai_voice__probe_ok && info)
        *info = samurai_voice__info;
    return samurai_voice__probe_ok;
}

/* Queues count samples (u-law bytes, or int16_t if flags lacks SAMURAI_VOICE_ULAW) for the
   headset. Returns MAPLE_EOK, or MAPLE_EAGAIN if the frame is busy (try next frame). */
static inline int samurai_voice_play(maple_device_t *dev, const void *samples,
                                     unsigned count, unsigned flags) {
    unsigned bytes;

    if(!dev)
        return MAPLE_EFAIL;
    if(count > SAMURAI_VOICE_MAX_SAMPLES)
        count = SAMURAI_VOICE_MAX_SAMPLES;
    bytes = (flags & SAMURAI_VOICE_ULAW) ? count : count * 2;

    if(maple_frame_trylock(&dev->frame) < 0)
        return MAPLE_EAGAIN;

    maple_frame_init(&dev->frame);
    dev->frame.send_buf[0] = MAPLE_FUNC_MICROPHONE;
    dev->frame.send_buf[1] = SAMURAI_VOICE_PLAY | ((flags & 0xff) << 8) | (count << 16);
    dev->frame.send_buf[2 + bytes / 4] = 0;     /* zero the padding of the last word */
    memcpy(dev->frame.send_buf + 2, samples, bytes);
    dev->frame.cmd = MAPLE_COMMAND_MICCONTROL;
    dev->frame.dst_port = dev->port;
    dev->frame.dst_unit = dev->unit;
    dev->frame.length = 2 + (bytes + 3) / 4;
    dev->frame.callback = samurai_voice__play_cb;
    maple_queue_frame(&dev->frame);
    return MAPLE_EOK;
}

/* Headset volume, 0-255. Returns MAPLE_EOK or MAPLE_EAGAIN. */
static inline int samurai_voice_set_volume(maple_device_t *dev, uint8_t volume) {
    if(!dev)
        return MAPLE_EFAIL;
    if(maple_frame_trylock(&dev->frame) < 0)
        return MAPLE_EAGAIN;

    maple_frame_init(&dev->frame);
    dev->frame.send_buf[0] = MAPLE_FUNC_MICROPHONE;
    dev->frame.send_buf[1] = SAMURAI_VOICE_VOLUME | ((unsigned)volume << 8);
    dev->frame.cmd = MAPLE_COMMAND_MICCONTROL;
    dev->frame.dst_port = dev->port;
    dev->frame.dst_unit = dev->unit;
    dev->frame.length = 2;
    dev->frame.callback = samurai_voice__ack_cb;
    maple_queue_frame(&dev->frame);
    return MAPLE_EOK;
}

/* Adapter buffer state from the last play reply */
static inline unsigned samurai_voice_queued(void) { return samurai_voice__queued; }
static inline unsigned samurai_voice_free(void) { return samurai_voice__free; }

#endif /* SAMURAI_VOICE_H */
