/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <libssh2.h>
#include <stdio.h>
#include <string.h>

static int supports_compression(LIBSSH2_SESSION *session, int direction)
{
    const char **algorithms;
    int count = libssh2_session_supported_algs(session, direction, &algorithms);
    if (count < 0)
        return 0;
    int supported = 0;
    for (int i = 0; i < count; ++i)
        if (!strcmp(algorithms[i], "zlib@openssh.com"))
            supported = 1;
    libssh2_free(session, algorithms);
    return supported;
}

int main(void)
{
    if (libssh2_init(0))
        return 1;
    LIBSSH2_SESSION *session = libssh2_session_init();
    int usable = session && !libssh2_session_flag(session, LIBSSH2_FLAG_COMPRESS, 1) &&
        supports_compression(session, LIBSSH2_METHOD_COMP_CS) &&
        supports_compression(session, LIBSSH2_METHOD_COMP_SC);
    if (session)
        libssh2_session_free(session);
    libssh2_exit();
    if (!usable)
        fputs("libssh2 lacks zlib@openssh.com in one or both directions\n", stderr);
    return !usable;
}
