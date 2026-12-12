/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SIXEL_CONNECT_H
#define SIXEL_CONNECT_H

#include <stdbool.h>
#include "ssh/session.h"

enum { ST_CONNECT_PATH_CAPACITY = 4096 };

typedef struct {
    char host[1024], user[256], port[6];
    char identity[ST_CONNECT_PATH_CAPACITY], known_hosts[ST_CONNECT_PATH_CAPACITY], command[4096];
    char window_manager[ST_XSIXEL_MANAGER_CAPACITY];
    char identity_path[ST_CONNECT_PATH_CAPACITY], known_hosts_path[ST_CONNECT_PATH_CAPACITY];
    bool xsixel_available, xsixel;
} st_connect_form;

void st_connect_defaults(st_connect_form *form);
/* Returns 1 with validated fields, 0 when closed, or -1 on an SDL error. */
int st_connect_prompt(st_connect_form *form, const char *font, const char *message, bool error);

#endif
