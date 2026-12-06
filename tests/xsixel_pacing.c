/* SPDX-License-Identifier: MIT */
#include "xsixel/pacing.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "line %d: %s\n", __LINE__, #condition); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

int main(void)
{
    struct xsixel_pacing pacing = {0};
    CHECK(!xsixel_frame_delay(&pacing, UINT32_MAX - 10));
    CHECK(!xsixel_begin_frame(&pacing, UINT32_MAX - 10, false));
    xsixel_record_frame_bytes(&pacing, XSIXEL_FRAME_BYTE_BUDGET);
    CHECK(xsixel_frame_delay(&pacing, 5) == 18);
    CHECK(!xsixel_frame_delay(&pacing, 23));
    CHECK(pacing.outstanding == 0);

    pacing = (struct xsixel_pacing){0};
    unsigned first = xsixel_begin_frame(&pacing, 0, true);
    xsixel_record_frame_bytes(&pacing, XSIXEL_FRAME_BYTE_BUDGET - 1);
    CHECK(xsixel_frame_delay(&pacing, 33) == 1);
    CHECK(!xsixel_frame_delay(&pacing, 34));
    unsigned second = xsixel_begin_frame(&pacing, 34, true);
    CHECK(first && second != first);
    CHECK(xsixel_frame_delay(&pacing, 68) == XSIXEL_ACK_TIMEOUT_MS - 68);
    CHECK(!xsixel_ack_frame(&pacing, second + 1));
    CHECK(xsixel_ack_frame(&pacing, first));
    CHECK(!xsixel_ack_frame(&pacing, first));
    CHECK(xsixel_frame_delay(&pacing, 68) == 33);
    CHECK(!xsixel_frame_delay(&pacing, 101));
    unsigned third = xsixel_begin_frame(&pacing, 101, true);
    CHECK(xsixel_ack_frame(&pacing, third));
    CHECK(pacing.outstanding == 0);

    uint32_t now = 101;
    for (unsigned i = 0; i < 80; ++i) {
        uint32_t delay = xsixel_frame_delay(&pacing, now);
        CHECK(delay >= XSIXEL_FAST_FRAME_MS && delay <= XSIXEL_SLOW_FRAME_MS);
        now += delay;
        CHECK(!xsixel_frame_delay(&pacing, now));
        CHECK(xsixel_ack_frame(&pacing, xsixel_begin_frame(&pacing, now, true)));
    }
    CHECK(xsixel_frame_delay(&pacing, now) == XSIXEL_FAST_FRAME_MS);

    pacing = (struct xsixel_pacing){0};
    first = xsixel_begin_frame(&pacing, 0, true);
    second = xsixel_begin_frame(&pacing, XSIXEL_FAST_FRAME_MS, true);
    CHECK(xsixel_frame_delay(&pacing, XSIXEL_ACK_TIMEOUT_MS - 1) == 1);
    CHECK(!xsixel_frame_delay(&pacing, XSIXEL_ACK_TIMEOUT_MS));
    CHECK(pacing.outstanding == 1 && !xsixel_ack_frame(&pacing, first));
    CHECK(xsixel_ack_frame(&pacing, second));

    pacing = (struct xsixel_pacing){0};
    first = xsixel_begin_frame(&pacing, 0, true);
    xsixel_record_frame_bytes(&pacing, XSIXEL_FRAME_BYTE_BUDGET);
    CHECK(xsixel_frame_delay(&pacing, XSIXEL_FAST_FRAME_MS) ==
          XSIXEL_ACK_TIMEOUT_MS - XSIXEL_FAST_FRAME_MS);
    CHECK(pacing.outstanding == 1);
    CHECK(xsixel_ack_frame(&pacing, first));
    CHECK(!xsixel_frame_delay(&pacing, XSIXEL_SLOW_FRAME_MS));
    second = xsixel_begin_frame(&pacing, XSIXEL_SLOW_FRAME_MS, true);
    CHECK(!xsixel_frame_delay(&pacing, 2 * XSIXEL_SLOW_FRAME_MS));
    CHECK(xsixel_ack_frame(&pacing, second));

    pacing = (struct xsixel_pacing){0};
    first = xsixel_begin_frame(&pacing, 0, true);
    xsixel_record_frame_bytes(&pacing, XSIXEL_FRAME_BYTE_BUDGET + 1);
    CHECK(xsixel_frame_delay(&pacing, XSIXEL_ACK_TIMEOUT_MS - 1) == 1);
    CHECK(!xsixel_frame_delay(&pacing, XSIXEL_ACK_TIMEOUT_MS));
    CHECK(pacing.outstanding == 0 && !xsixel_ack_frame(&pacing, first));
    second = xsixel_begin_frame(&pacing, XSIXEL_ACK_TIMEOUT_MS, true);
    CHECK(xsixel_ack_frame(&pacing, second));
    return 0;
}
