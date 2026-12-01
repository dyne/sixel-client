/* SPDX-License-Identifier: MIT */
#ifndef ST_SSH_XSIXEL_H
#define ST_SSH_XSIXEL_H

#include <libssh2.h>

typedef struct st_xsixel st_xsixel;

st_xsixel *st_xsixel_create(void);
void st_xsixel_destroy(st_xsixel *xsixel);
const char *st_xsixel_error(const st_xsixel *xsixel);
const char *st_xsixel_command(const st_xsixel *xsixel);
/* Returns 1 while active, 0 when ready for a PTY exec, and -1 on failure. */
int st_xsixel_step(st_xsixel *xsixel, LIBSSH2_SESSION *session);
/* Finish the remote directory lease after the PTY command exits. */
int st_xsixel_release(st_xsixel *xsixel);

#endif
