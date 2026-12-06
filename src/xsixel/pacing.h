/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    XSIXEL_FAST_FRAME_MS = 34,
    XSIXEL_SLOW_FRAME_MS = 67,
    XSIXEL_FRAME_WINDOW = 2,
    XSIXEL_FRAME_BYTE_BUDGET = 64 * 1024,
    XSIXEL_ACK_TIMEOUT_MS = 3000,
    XSIXEL_MAX_FRAME_ID = 999999
};

struct xsixel_pacing {
    uint32_t last_frame;
    unsigned interval, sequence, outstanding, recovery_frames;
    struct {
        unsigned id;
        uint32_t started;
        size_t bytes;
    } inflight[XSIXEL_FRAME_WINDOW];
};

uint32_t xsixel_frame_delay(struct xsixel_pacing *pacing, uint32_t now);
unsigned xsixel_begin_frame(struct xsixel_pacing *pacing, uint32_t now, bool feedback);
void xsixel_record_frame_bytes(struct xsixel_pacing *pacing, size_t bytes);
bool xsixel_ack_frame(struct xsixel_pacing *pacing, unsigned id);
