/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ST_SSH_XSIXEL_H
#define ST_SSH_XSIXEL_H

#include <libssh2.h>
#include <stddef.h>

typedef struct st_xsixel st_xsixel;
typedef void (*st_xsixel_log)(void *, const void *, size_t);

st_xsixel *st_xsixel_create(const char *manager);
const char *st_xsixel_architecture(size_t index);
void st_xsixel_destroy(st_xsixel *xsixel);
const char *st_xsixel_error(const st_xsixel *xsixel);
const char *st_xsixel_command(const st_xsixel *xsixel);
/* Returns 1 while active, 0 when ready for a PTY exec, and -1 on failure. */
int st_xsixel_step(st_xsixel *xsixel, LIBSSH2_SESSION *session);
int st_xsixel_read_log(st_xsixel *xsixel, st_xsixel_log receive, void *user);
/* Finish the remote directory lease after the PTY command exits. */
int st_xsixel_release(st_xsixel *xsixel, st_xsixel_log receive, void *user);

#endif
