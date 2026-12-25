// Measure only the CPU work of packet admission and RTP packetization.
// No sockets, media devices, encoder, or actual screen content are involved.
#include "tailrtc_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t packet[1500];
static unsigned committed;
static volatile unsigned sample;

static uint8_t *acquire(void *ctx, size_t *capacity)
{
    (void)ctx;
    *capacity = sizeof(packet);
    return packet;
}

static int commit(void *ctx, size_t len)
{
    (void)ctx;
    sample += packet[len - 1] + (unsigned)len;
    ++committed;
    return 0;
}

static void run(tailrtc_rtp_sender_t *sender, const tailrtc_video_frame_t *f)
{
    committed = 0;
    uint32_t count = tailrtc_video_frame_packet_count(sender, f);
    int n = f->codec == TAILRTC_CODEC_H265
        ? tailrtc_h265_packetize_frame(sender, f->data, f->len, 0, 90000, 0,
              NULL, 0, NULL, 0, NULL, 0, acquire, commit, NULL)
        : tailrtc_h264_packetize_frame(sender, f->data, f->len, 0, 90000, 0,
              NULL, 0, NULL, 0, acquire, commit, NULL);
    if (n <= 0 || count != committed || (uint32_t)n != count) abort();
}

static int cmp(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

int main(void)
{
    static uint8_t buf[512 * 1024];
    unsigned state = 42;
    for (size_t i = 0; i < sizeof(buf); i++) {
        state = 1664525u * state + 1013904223u;
        buf[i] = (uint8_t)(state >> 24);
        if (i >= 2 && !buf[i-2] && !buf[i-1] && buf[i] <= 3) buf[i] = 4;
    }
    for (int h = 0; h <= 1; ++h) {
        for (size_t i = 0; i < sizeof(buf); i += 16384) {
            buf[i] = buf[i+1] = buf[i+2] = 0;
            buf[i+3] = 1;
            buf[i+4] = h ? 0x02 : 0x41;
            buf[i+5] = 1;
        }
        for (size_t kib = 8; kib <= 512; kib *= 8) {
            tailrtc_rtp_sender_t sender;
            tailrtc_rtp_sender_init(&sender, 123, 104, 1180);
            tailrtc_rtp_sender_set_playout_delay(&sender, 5);
            tailrtc_rtp_sender_set_twcc(&sender, 6);
            tailrtc_video_frame_t f = {0};
            f.codec = h ? TAILRTC_CODEC_H265 : TAILRTC_CODEC_H264;
            f.data = buf;
            f.len = kib * 1024;
            double times[51];
            unsigned batch = (unsigned)(2048 / kib);
            for (int pass = -3; pass < 51; pass++) {
                uint64_t start = tailrtc_now_us();
                for (unsigned j = 0; j < batch; ++j) run(&sender, &f);
                uint64_t end = tailrtc_now_us();
                if (pass >= 0) times[pass] = (double)(end - start) / batch;
            }
            qsort(times, 51, sizeof(double), cmp);
            printf("H26%d %zu KiB %u packets median %.2f us p95 %.2f us\n",
                   4 + h, kib, committed, times[25], times[48]);
        }
    }
    return 0;
}
