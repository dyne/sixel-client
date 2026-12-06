/* SPDX-License-Identifier: MIT */
#include "pacing.h"

bool
xsixel_ack_frame(struct xsixel_pacing *pacing, unsigned id)
{
    for (unsigned i = 0; i < pacing->outstanding; ++i) {
        if (pacing->inflight[i].id == id) {
            unsigned acknowledged = i + 1;
            pacing->outstanding -= acknowledged;
            for (unsigned j = 0; j < pacing->outstanding; ++j)
                pacing->inflight[j] = pacing->inflight[j + acknowledged];
            return true;
        }
    }
    return false;
}

uint32_t
xsixel_frame_delay(struct xsixel_pacing *pacing, uint32_t now)
{
    uint32_t elapsed = now - pacing->last_frame;
    if (elapsed < pacing->interval)
        return pacing->interval - elapsed;
    /* Wait for a large RGB packet to be decoded before queuing another frame. */
    bool large_frame_pending = pacing->outstanding == 1 &&
                               pacing->inflight[0].bytes >= XSIXEL_FRAME_BYTE_BUDGET;
    if (pacing->outstanding == XSIXEL_FRAME_WINDOW || large_frame_pending) {
        pacing->interval = XSIXEL_SLOW_FRAME_MS;
        pacing->recovery_frames = 0;
        uint32_t age = now - pacing->inflight[0].started;
        if (age < XSIXEL_ACK_TIMEOUT_MS)
            return XSIXEL_ACK_TIMEOUT_MS - age;
        /* Missing feedback must not freeze the session. Reclaim one slot. */
        xsixel_ack_frame(pacing, pacing->inflight[0].id);
    }
    return elapsed < pacing->interval ? pacing->interval - elapsed : 0;
}

unsigned
xsixel_begin_frame(struct xsixel_pacing *pacing, uint32_t now, bool feedback)
{
    pacing->last_frame = now;
    if (!pacing->interval)
        pacing->interval = XSIXEL_FAST_FRAME_MS;
    if (pacing->interval > XSIXEL_FAST_FRAME_MS && ++pacing->recovery_frames == 8) {
        pacing->interval -= 4;
        if (pacing->interval < XSIXEL_FAST_FRAME_MS)
            pacing->interval = XSIXEL_FAST_FRAME_MS;
        pacing->recovery_frames = 0;
    }
    if (!feedback)
        return 0;

    if (++pacing->sequence > XSIXEL_MAX_FRAME_ID)
        pacing->sequence = 1;
    unsigned slot = pacing->outstanding++;
    pacing->inflight[slot].id = pacing->sequence;
    pacing->inflight[slot].started = now;
    pacing->inflight[slot].bytes = 0;
    return pacing->sequence;
}

void
xsixel_record_frame_bytes(struct xsixel_pacing *pacing, size_t bytes)
{
    if (pacing->outstanding)
        pacing->inflight[pacing->outstanding - 1].bytes = bytes;
}
