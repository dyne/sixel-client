/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/*
 * Fixture-only control envelope. This is not the product VT host: it positions
 * decoder calls in captured streams, tracks ASCII cursor motion and does not
 * paint text or generate terminal capability replies. */
#include "sixel/sixel.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    st_sixel *decoder;
    int row, column, wrap, saved_row, saved_column, saved_wrap, scrolled;
} host;

typedef struct {
    host main, alternate, *active;
    int state, params[16], count, private_mode;
} envelope;

static void cursor_get(void *user, int *row, int *column)
{
    host *h = user;
    *row = h->row;
    *column = h->column;
}

static void cursor_set(void *user, int row, int column)
{
    host *h = user;
    h->row = row;
    h->column = column;
    h->wrap = 0;
}

static void scrolled(void *user, int rows) { ((host *)user)->scrolled += rows; }

static void next_line(host *h)
{
    if (h->row == 19) { st_sixel_scroll(h->decoder, 1); ++h->scrolled; }
    else ++h->row;
    h->wrap = 0;
}

static void require(int result)
{
    if (result) { fprintf(stderr, "decoder result %d\n", result); exit(3); }
}

static void numeric(envelope *e, unsigned char c)
{
    int *p = &e->params[e->count];
    if (c >= '0' && c <= '9') {
        *p = *p > (INT_MAX - (c - '0')) / 10 ? INT_MAX : *p * 10 + c - '0';
    } else if (c == ';' && e->count < 15) ++e->count;
    else if (c == '?') e->private_mode = 1;
}

static void csi(envelope *e, unsigned char c)
{
    host *h = e->active;
    int first = e->params[0] ? e->params[0] : 1;
    if (c == 'H' || c == 'f') {
        h->row = first > 20 ? 19 : first - 1;
        h->column = e->params[1] > 50 ? 49 : e->params[1] ? e->params[1] - 1 : 0;
        h->wrap = 0;
    } else if (c == 'A') { h->row = first > h->row ? 0 : h->row - first; h->wrap = 0; }
    else if (c == 'G') { h->column = first > 50 ? 49 : first - 1; h->wrap = 0; }
    else if (c == 'J' && e->params[0] == 2) st_sixel_clear(h->decoder);
    else if (e->private_mode && (c == 'h' || c == 'l')) {
        for (int i = 0; i <= e->count; ++i) {
            int mode = e->params[i], enabled = c == 'h';
            if (mode == 1070) {
                st_sixel_set_private(e->main.decoder, enabled);
                st_sixel_set_private(e->alternate.decoder, enabled);
            } else if (mode == 80) {
                st_sixel_set_scrolling(e->main.decoder, !enabled);
                st_sixel_set_scrolling(e->alternate.decoder, !enabled);
            } else if (mode == 1049) {
                if (enabled) {
                    st_sixel_clear(e->alternate.decoder);
                    e->alternate.row = e->alternate.column = e->alternate.wrap = 0;
                    e->active = &e->alternate;
                } else e->active = &e->main;
            }
        }
    }
}

static void feed(envelope *e, const unsigned char *data, size_t size)
{
    for (size_t i = 0; i < size; ++i) {
        unsigned char c = data[i];
        host *h = e->active;
        switch (e->state) {
        case 0:
            if (c == 27) e->state = 1;
            else if (c == '\r') { h->column = 0; h->wrap = 0; }
            else if (c == '\n') next_line(h);
            else if (c >= 32 && c <= 126) {
                if (h->wrap) { h->column = 0; next_line(h); }
                if (h->column == 49) h->wrap = 1;
                else ++h->column;
            }
            break;
        case 1:
            e->state = 0;
            if (c == '[' || c == 'P') {
                e->state = c == '[' ? 2 : 3;
                memset(e->params, 0, sizeof(e->params));
                e->count = e->private_mode = 0;
            } else if (c == '(' || c == ')') e->state = 6;
            else if (c == '7') {
                h->saved_row = h->row; h->saved_column = h->column; h->saved_wrap = h->wrap;
            } else if (c == '8') {
                h->row = h->saved_row; h->column = h->saved_column; h->wrap = h->saved_wrap;
            }
            break;
        case 2:
            if (c >= 0x40 && c <= 0x7e) { csi(e, c); e->state = 0; }
            else numeric(e, c);
            break;
        case 3:
            if (c == 'q') {
                require(st_sixel_begin(h->decoder, e->params[0], e->params[1], e->params[2]));
                e->state = 4;
            } else numeric(e, c);
            break;
        case 4:
            if (c == 27) e->state = 5;
            else if (c == 24 || c == 26) { st_sixel_cancel(h->decoder); e->state = 0; }
            else if (c == 0x9c) { require(st_sixel_finish(h->decoder)); e->state = 0; }
            else {
                size_t start = i;
                while (i + 1 < size && data[i + 1] != 27 && data[i + 1] != 24 &&
                       data[i + 1] != 26 && data[i + 1] != 0x9c) ++i;
                require(st_sixel_feed(h->decoder, data + start, i + 1 - start));
            }
            break;
        case 5:
            if (c == '\\') require(st_sixel_finish(h->decoder));
            else st_sixel_cancel(h->decoder);
            e->state = 0;
            break;
        case 6: e->state = 0; break;
        }
    }
}

int main(int argc, char **argv)
{
    envelope e = {0};
    st_sixel_config config = {20, 50, 6, 13, 256, 0, 0, 0};
    unsigned char *data, *rgb;
    long length, limit;
    size_t chunk, offset = 0;
    FILE *f;
    st_sixel_rect dirty;
    if (argc != 7) { fprintf(stderr, "HOST PPM META REGISTERS CHUNK PREFIX_BYTES\n"); return 2; }
    config.registers = (unsigned)strtoul(argv[4], NULL, 10);
    chunk = (size_t)strtoul(argv[5], NULL, 10);
    limit = strtol(argv[6], NULL, 10);
    f = fopen(argv[1], "rb");
    if (!f || fseek(f, 0, SEEK_END) || (length = ftell(f)) < 0 || length > 8 * 1024 * 1024) return 2;
    rewind(f);
    if (limit >= 0 && limit < length) length = limit;
    data = malloc((size_t)length + 1);
    if (!data || fread(data, 1, (size_t)length, f) != (size_t)length) return 2;
    fclose(f);
    st_sixel_host ops = {&e.main, cursor_get, cursor_set, scrolled, NULL};
    e.main.decoder = st_sixel_create(&config, &ops);
    ops.user = &e.alternate;
    e.alternate.decoder = st_sixel_create(&config, &ops);
    if (!e.main.decoder || !e.alternate.decoder) return 2;
    e.active = &e.main;
    while (offset < (size_t)length) {
        size_t n = chunk == 0 ? (size_t)length : chunk == 7 ? 1 + offset % 23 : chunk;
        if (n > (size_t)length - offset) n = (size_t)length - offset;
        feed(&e, data + offset, n);
        offset += n;
    }
    rgb = calloc(300u * 260u, 3);
    if (!rgb) return 2;
    require(st_sixel_render_rgb(e.active->decoder, rgb, 900));
    f = fopen(argv[2], "wb");
    if (!f) return 2;
    fprintf(f, "P6\n300 260\n255\n");
    if (fwrite(rgb, 3, 300u * 260u, f) != 300u * 260u || fclose(f)) return 2;
    st_sixel_take_damage(e.active->decoder, &dirty);
    f = fopen(argv[3], "w");
    if (!f) return 2;
    fprintf(f, "{\"row\":%d,\"column\":%d,\"scrolled\":%d,\"dirty\":[%d,%d,%d,%d]}\n",
            e.active->row, e.active->column, e.active->scrolled, dirty.x, dirty.y, dirty.width, dirty.height);
    if (fclose(f)) return 2;
    free(data);
    free(rgb);
    st_sixel_destroy(e.main.decoder);
    st_sixel_destroy(e.alternate.decoder);
    return 0;
}
