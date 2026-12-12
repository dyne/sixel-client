/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sixel/sixel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks;
#define CHECK(expression) do { ++checks; if (!(expression)) { \
    fprintf(stderr, "check failed at line %d: %s\n", __LINE__, #expression); return 1; } } while (0)

typedef struct { int row, column, scrolls, damage_calls; } host;
static void get(void *user, int *row, int *column)
{ host *h = user; *row = h->row; *column = h->column; }
static void set(void *user, int row, int column)
{ host *h = user; h->row = row; h->column = column; }
static void scroll(void *user, int rows) { ((host *)user)->scrolls += rows; }
static void damaged(void *user, st_sixel_rect rectangle)
{ (void)rectangle; ++((host *)user)->damage_calls; }
static st_sixel *create(host *h, size_t budget)
{
    st_sixel_config config = {20, 50, 6, 13, 256, 1000, 1000, budget};
    st_sixel_host ops = {h, get, set, scroll, damaged};
    return st_sixel_create(&config, &ops);
}
static int body(st_sixel *s, const char *data)
{ return st_sixel_feed(s, data, strlen(data)); }

int main(void)
{
    host a = {2, 3, 0, 0}, b = {0};
    st_sixel *first = create(&a, 0), *second = create(&b, 0);
    st_sixel_image image;
    st_sixel_rect dirty;
    CHECK(first && second);
    CHECK(st_sixel_begin(first, 0, 1, 0) == 0);
    CHECK(body(first, "#1;2;100;0;0#1!8~") == 0);
    CHECK(st_sixel_last_image(first, &image));
    CHECK(image.width == 8 && image.height == 6 && image.indices[0] == 1);
    CHECK(image.indices[8] == ST_SIXEL_HOLE && image.palette[1][0] == 100);
    CHECK(st_sixel_take_damage(first, &dirty));
    CHECK(dirty.x == 18 && dirty.y == 26 && dirty.width == 8 && dirty.height == 6);
    CHECK(!st_sixel_take_damage(first, &dirty));
    CHECK(a.damage_calls > 0);
    CHECK(st_sixel_finish(first) == 0 && a.row == 2 && a.column == 3);

    /* Two parsers interleave while inside different numeric/operator states. */
    st_sixel_clear(first);
    a.row = a.column = 0;
    CHECK(st_sixel_begin(first, 0, 1, 0) == 0 && st_sixel_begin(second, 0, 1, 0) == 0);
    const char *red = "#1;2;100;0;0#1!13~", *blue = "#2;2;0;0;100#2!7~";
    size_t red_size = strlen(red), blue_size = strlen(blue);
    for (size_t i = 0; i < red_size || i < blue_size; ++i) {
        if (i < red_size) CHECK(st_sixel_feed(first, red + i, 1) == 0);
        if (i < blue_size) CHECK(st_sixel_feed(second, blue + i, 1) == 0);
    }
    CHECK(st_sixel_finish(first) == 0 && st_sixel_finish(second) == 0);
    CHECK(st_sixel_last_image(first, &image) && image.width == 13 && image.indices[0] == 1 && image.palette[1][0] == 100);
    CHECK(st_sixel_last_image(second, &image) && image.width == 7 && image.indices[0] == 2 && image.palette[2][2] == 100);

    /* Cancel incomplete numeric/raster/repeat state, then start a valid image. */
    const char *incomplete[] = {"#1;2;12", "\"1;1;8;", "!123", "#"};
    for (unsigned i = 0; i < sizeof(incomplete) / sizeof(incomplete[0]); ++i) {
        CHECK(st_sixel_begin(first, 0, 1, 0) == 0);
        CHECK(body(first, incomplete[i]) == 0);
        st_sixel_cancel(first);
        CHECK(st_sixel_begin(first, 0, 1, 0) == 0 && body(first, red) == 0);
        CHECK(st_sixel_finish(first) == 0);
        CHECK(st_sixel_last_image(first, &image) && image.width == 13);
    }
    /* Explicit rejection leaves the next DCS usable, with no huge allocation. */
    CHECK(st_sixel_begin(first, 0, 1, 0) == 0);
    CHECK(body(first, "\"1;1;1001;12#1~") == ST_SIXEL_LIMIT);
    CHECK(st_sixel_finish(first) == ST_SIXEL_LIMIT);
    CHECK(st_sixel_begin(first, 0, 1, 0) == 0 && body(first, red) == 0);
    CHECK(st_sixel_finish(first) == 0);
    st_sixel *limited = create(&b, 1);
    CHECK(limited && st_sixel_begin(limited, 0, 0, 0) == ST_SIXEL_LIMIT);
    st_sixel_destroy(limited);

    /* Numeric overflow and enormous repeats remain bounded and recoverable. */
    CHECK(st_sixel_begin(first, 0, 1, 0) == 0);
    CHECK(body(first, "!999999999999999999999999999?~") == 0);
    CHECK(st_sixel_finish(first) == 0);
    CHECK(st_sixel_last_image(first, &image) && image.width == 0);

    /* Right-edge clipping bounds damage without truncating indexed storage. */
    st_sixel_clear(second);
    st_sixel_take_damage(second, &dirty);
    b.row = 0; b.column = 49;
    CHECK(st_sixel_begin(second, 0, 1, 0) == 0 && body(second, red) == 0);
    CHECK(st_sixel_finish(second) == 0);
    CHECK(st_sixel_take_damage(second, &dirty) && dirty.x == 294 && dirty.width == 6 && dirty.height == 6);
    CHECK(st_sixel_last_image(second, &image) && image.width == 13);

    st_sixel_clear(second);
    b.row = b.column = 0;
    st_sixel_set_scrolls_right(second, 1);
    CHECK(st_sixel_begin(second, 0, 1, 0) == 0 && body(second, red) == 0);
    CHECK(st_sixel_finish(second) == 0 && b.row == 0 && b.column == 3);
    st_sixel_set_scrolling(second, 0);
    b.row = 7; b.column = 9;
    CHECK(st_sixel_begin(second, 0, 1, 0) == 0 && body(second, blue) == 0);
    CHECK(st_sixel_finish(second) == 0 && b.row == 7 && b.column == 9);
    CHECK(st_sixel_last_image(second, &image) && image.row == 0 && image.column == 0);

    /* A sixel crossing the allocation's bottom still damages its written rows. */
    host clipped_host = {0};
    st_sixel_config clipped_config = {20, 50, 6, 13, 256, 8, 5, 1024};
    st_sixel_host clipped_ops = {&clipped_host, get, set, scroll, damaged};
    st_sixel *clipped = st_sixel_create(&clipped_config, &clipped_ops);
    CHECK(clipped && st_sixel_begin(clipped, 0, 1, 0) == 0 && body(clipped, "#1~") == 0);
    CHECK(st_sixel_take_damage(clipped, &dirty) && dirty.width == 1 && dirty.height == 5);
    CHECK(st_sixel_last_image(clipped, &image) && image.height == 5 && image.indices[4 * image.stride] == 1);
    st_sixel_destroy(clipped);

    /* Fully offscreen images need no unbounded scrollback coordinates. */
    for (unsigned i = 0; i < 10000; ++i) st_sixel_scroll(first, 8192);
    CHECK(st_sixel_last_image(first, &image) && image.row < 0 && image.row >= -1001);

    /* "Shared" registers are shared by images, never by separate sessions. */
    st_sixel_clear(first);
    st_sixel_clear(second);
    a.row = a.column = b.row = b.column = 0;
    st_sixel_set_private(first, 0);
    st_sixel_set_private(second, 0);
    CHECK(st_sixel_begin(first, 0, 1, 0) == 0 && st_sixel_begin(second, 0, 1, 0) == 0);
    CHECK(body(first, "#1;2;100;0;0#1~") == 0);
    CHECK(body(second, "#1;2;0;0;100#1~") == 0);
    CHECK(st_sixel_finish(first) == 0 && st_sixel_finish(second) == 0);
    CHECK(st_sixel_last_image(first, &image) && image.palette[1][0] == 100 && image.palette[1][2] == 0);
    CHECK(st_sixel_last_image(second, &image) && image.palette[1][0] == 0 && image.palette[1][2] == 100);

    /* The sixteen-slot policy can recycle repeatedly inside a fixed budget. */
    for (unsigned i = 0; i < 40; ++i) {
        CHECK(st_sixel_begin(first, 0, 1, 0) == 0);
        CHECK(body(first, "#1~") == 0 && st_sixel_finish(first) == 0);
    }
    st_sixel_clear(second);
    st_sixel_set_scrolling(second, 1);
    st_sixel_set_scrolls_right(second, 0);
    b.row = 18; b.column = b.scrolls = 0;
    CHECK(st_sixel_begin(second, 0, 1, 0) == 0);
    CHECK(body(second, "\"1;1;24;48#1!24~-!24~-!24~-!24~-!24~-!24~-!24~-!24~-") == 0);
    CHECK(st_sixel_finish(second) == 0 && b.scrolls == 3 && b.row == 18 && b.column == 0);
    st_sixel_destroy(first);
    st_sixel_destroy(second);
    printf("decoder unit: %u checks passed (indices, palettes, dirty bounds, cursor, interleaving, cancellation, limits)\n", checks);
    return 0;
}
