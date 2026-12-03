/* SPDX-License-Identifier: MIT */
#ifndef ST_SSH_SESSION_H
#define ST_SSH_SESSION_H
#include <stddef.h>
typedef struct st_ssh st_ssh;
typedef struct { int rows, columns, width, height; } st_ssh_size;
typedef struct {size_t reads, writes, short_writes, write_would_block;} st_ssh_stats;
typedef struct {
    const char *host, *user, *identity, *known_hosts;
    int port, compression;
    st_ssh_size size;
    const char *command; /* NULL opens a shell, otherwise send an SSH exec request. */
    int xsixel; /* Start the bundled X11 server instead of running command or a shell. */
    void (*diagnostics)(void *, const void *, size_t);
    void *diagnostics_user;
} st_ssh_config;
int st_ssh_xsixel_available(void);
/* Creation resolves DNS synchronously and may run on a worker. After handoff,
 * all operations are nonblocking and belong to the stepping thread. Config
 * strings must live until destruction. No credentials or host files are modified. */
st_ssh *st_ssh_create(const st_ssh_config *config);
void st_ssh_destroy(st_ssh *session);
/* Step consumes at most 16 KiB per stream. Returns 1 while active, 0 at EOF, -1 on error. */
int st_ssh_step(st_ssh *session, void (*receive)(void *, const void *, size_t), void *user);
void st_ssh_output(void *session, const void *bytes, size_t length);
void st_ssh_resize(st_ssh *session, st_ssh_size size);
const char *st_ssh_error(const st_ssh *session);
int st_ssh_ready(const st_ssh *session);
int st_ssh_exit_status(const st_ssh *session);
const char *st_ssh_compression(st_ssh *session, int outbound);
void st_ssh_stats_get(const st_ssh *session, st_ssh_stats *stats);
#endif
