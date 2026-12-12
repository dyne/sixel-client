/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SIXEL_TERM_FRONTEND_H
#define SIXEL_TERM_FRONTEND_H
#include "vt/vt.h"
#include <SDL3/SDL.h>
typedef struct st_window st_window;
typedef struct { int width, height, rows, columns; } st_window_size;
typedef struct {
    int width, height, window_width, window_height, rows, columns;
    int cell_width, cell_height, origin_x, origin_y;
    int presentation_suspended;
    float display_scale, pixel_density;
    Uint64 upload_pixels, presents, texture_recreations, host_bytes;
    int last_pitch;
    SDL_Rect last_upload;
} st_window_stats;
/* All operations, including destruction, run on the SDL main thread.
 * SDL/TTF initialization belongs to the caller. Font is opened privately. */
st_window *st_window_create(int width, int height, const char *font, st_vt_output output, void *user,
                            bool xsixel);
void st_window_destroy(st_window *window);
void st_window_enable_replay(st_window *window);
int st_window_feed(st_window *window, const void *bytes, size_t length);
bool st_window_event(st_window *window, SDL_Event *event);
bool st_window_present(st_window *window);
bool st_window_recreate(st_window *window);
void st_window_blink(st_window *window);
void st_window_stats_get(st_window *window, st_window_stats *stats);
/* The next PTY size, debounced until the client window settles for Xsixel. */
st_window_size st_window_pty_size(st_window *window);
const st_vt *st_window_terminal(st_window *window);
SDL_Window *st_window_native(st_window *window);
/* CPU and renderer captures for regression tools; no presentation side effect. */
bool st_window_capture(st_window *window, const char *ppm_path, bool renderer);
#endif
