/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "xsixel.h"
#include "session.h"
#include "incbin.h"
#include "xsixel-prepare.h"
#include "xsixel-start.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

#include "xsixel-payloads.h"

#define DIRECTORY_PREFIX "/tmp/sixel-desktop."
#define DIRECTORY_TEMPLATE DIRECTORY_PREFIX "XXXXXXXXXX"
#define UPLOAD_SUFFIX "/upload/Xsixel"

enum phase {
    PREPARE_OPEN, PREPARE_EXEC, PREPARE_ARCH, PREPARE_INSTALL, PREPARE_READ,
    SCP_OPEN, SCP_WRITE, SCP_END, SCP_ACK, SCP_EOF, SCP_WAIT_EOF, SCP_CLOSE, SCP_FREE,
    READY, RELEASE_EOF, RELEASE_DRAIN, RELEASE_WAIT_CLOSE, RELEASED
};

struct st_xsixel {
    enum phase phase;
    LIBSSH2_CHANNEL *lease, *upload;
    unsigned char *payload;
    size_t size, offset, pending;
    char reply[64];
    size_t received, control_sent;
    char path[sizeof(DIRECTORY_TEMPLATE UPLOAD_SUFFIX)];
    const char *manager;
    char prepare[sizeof(prepare_script) + ST_XSIXEL_MANAGER_CAPACITY];
    char command[sizeof(start_script) + sizeof(DIRECTORY_TEMPLATE) + ST_XSIXEL_MANAGER_CAPACITY];
    char error[128];
};

st_xsixel *st_xsixel_create(const char *manager)
{
    st_xsixel *x = calloc(1, sizeof(*x));
    if (!x) return NULL;
    x->manager = manager && *manager ? manager : "wmaker";
    /* The session accepts only ASCII executable names without shell metacharacters. */
    snprintf(x->prepare, sizeof(x->prepare), "%s%s", prepare_script, x->manager);
    return x;
}

const char *st_xsixel_architecture(size_t index)
{
    return index < sizeof(payloads) / sizeof(payloads[0]) ? payloads[index].arch : NULL;
}

void st_xsixel_destroy(st_xsixel *x)
{
    if (!x) return;
    free(x->payload);
    free(x);
}

const char *st_xsixel_error(const st_xsixel *x) { return x->error; }
const char *st_xsixel_command(const st_xsixel *x) { return x->command; }

static int fail(st_xsixel *x, const char *message)
{
    snprintf(x->error, sizeof(x->error), "%s", message);
    return -1;
}

static int decompress(st_xsixel *x, const unsigned char *data, size_t compressed_size)
{
    unsigned long long size = ZSTD_getFrameContentSize(data, compressed_size);
    if (size < 64 || size > 64u * 1024u * 1024u)
        return fail(x, "Invalid embedded Xsixel payload size");
    x->size = (size_t)size;
    x->payload = malloc(x->size);
    if (!x->payload) return fail(x, "Could not allocate the Xsixel payload");
    if (ZSTD_decompress(x->payload, x->size, data, compressed_size) != x->size)
        return fail(x, "Could not decompress the embedded Xsixel payload");
    return 0;
}

static int read_reply(st_xsixel *x)
{
    ssize_t n = libssh2_channel_read(x->lease, x->reply + x->received,
                                     sizeof(x->reply) - x->received - 1);
    if (n == LIBSSH2_ERROR_EAGAIN) return 1;
    if (n <= 0) return fail(x, "The SSH host closed the Xsixel setup channel");
    x->received += (size_t)n;
    char *end = memchr(x->reply, '\n', x->received);
    if (!end && x->received < sizeof(x->reply) - 1) return 1;
    if (!end || end != x->reply + x->received - 1 ||
        memchr(x->reply, '\0', x->received))
        return fail(x, "Invalid reply from Xsixel setup on the SSH host");
    *end = '\0';
    x->received = 0;
    return 0;
}

static int select_payload(st_xsixel *x)
{
    if (!strcmp(x->reply, "platform"))
        return fail(x, "Xsixel requires a supported Linux SSH host");
    if (strspn(x->reply, "abcdefghijklmnopqrstuvwxyz0123456789_") != strlen(x->reply))
        return fail(x, "Invalid architecture reply from the SSH host");
    for (size_t i = 0; i < sizeof(payloads) / sizeof(payloads[0]); ++i) {
        if (!strcmp(x->reply, payloads[i].arch))
            return decompress(x, payloads[i].data, *payloads[i].size);
    }
    snprintf(x->error, sizeof(x->error), "No embedded Xsixel for SSH host architecture %.32s",
             x->reply);
    return -1;
}

static int read_directory(st_xsixel *x)
{
    static const char suffix_chars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    int rc = read_reply(x);
    if (rc) return rc;
    if (!strcmp(x->reply, "missing-manager")) {
        snprintf(x->error, sizeof(x->error), "Xsixel requires %s on the SSH host", x->manager);
        return -1;
    }
    if (!strncmp(x->reply, "missing:", 8)) {
        const char *tool = x->reply + 8;
        if (*tool && strspn(tool, suffix_chars) == strlen(tool)) {
            snprintf(x->error, sizeof(x->error), "Xsixel requires %s on the SSH host", tool);
            return -1;
        }
    }
    /* libssh2 builds a shell command for SCP, so only accept our exact template. */
    const size_t prefix = sizeof(DIRECTORY_PREFIX) - 1;
    if (strlen(x->reply) != sizeof(DIRECTORY_TEMPLATE) - 1 ||
        memcmp(x->reply, DIRECTORY_PREFIX, prefix) ||
        strspn(x->reply + prefix, suffix_chars) != sizeof(DIRECTORY_TEMPLATE) - 1 - prefix)
        return fail(x, "Invalid upload directory from Xsixel setup on the SSH host");
    const size_t directory_length = sizeof(DIRECTORY_TEMPLATE) - 1;
    memcpy(x->path, x->reply, directory_length);
    memcpy(x->path + directory_length, UPLOAD_SUFFIX, sizeof(UPLOAD_SUFFIX));
    snprintf(x->command, sizeof(x->command), "%s%s %s", start_script, x->reply, x->manager);
    return 0;
}

/* Keep the same pointer and length when libssh2 asks us to retry. */
static int send_control(st_xsixel *x, const char *message, size_t size)
{
    ssize_t n = libssh2_channel_write(x->lease, message + x->control_sent, size - x->control_sent);
    if (n == LIBSSH2_ERROR_EAGAIN || n == 0) return 1;
    if (n < 0) return fail(x, "Could not write to the Xsixel setup channel");
    x->control_sent += (size_t)n;
    if (x->control_sent != size) return 1;
    x->control_sent = 0;
    return 0;
}

int st_xsixel_step(st_xsixel *x, LIBSSH2_SESSION *session)
{
    static const char install[] = "install\n";
    static const char end_of_file = '\0';
    int rc = 0;
    switch (x->phase) {
    case PREPARE_OPEN:
        x->lease = libssh2_channel_open_session(session);
        rc = x->lease ? 0 : libssh2_session_last_errno(session);
        break;
    case PREPARE_EXEC:
        rc = libssh2_channel_exec(x->lease, x->prepare);
        break;
    case PREPARE_ARCH:
        rc = read_reply(x);
        if (rc) return rc;
        if (select_payload(x)) return -1;
        break;
    case PREPARE_INSTALL:
        rc = send_control(x, install, sizeof(install) - 1);
        if (rc) return rc;
        break;
    case PREPARE_READ:
        rc = read_directory(x);
        if (rc) return rc;
        break;
    case SCP_OPEN:
        x->upload = libssh2_scp_send64(session, x->path, 0700, (libssh2_int64_t)x->size, 0, 0);
        rc = x->upload ? 0 : libssh2_session_last_errno(session);
        break;
    case SCP_WRITE: {
        /* Keep the buffer and length stable across EAGAIN. Yield after each write. */
        if (!x->pending) {
            x->pending = x->size - x->offset;
            if (x->pending > 32768) x->pending = 32768;
        }
        ssize_t n = libssh2_channel_write(x->upload, (const char *)x->payload + x->offset, x->pending);
        if (n == LIBSSH2_ERROR_EAGAIN || n == 0) return 1;
        if (n < 0) return fail(x, "Could not upload Xsixel over SCP");
        x->offset += (size_t)n;
        x->pending = 0;
        if (x->offset < x->size) return 1;
        break;
    }
    case SCP_END: {
        ssize_t n = libssh2_channel_write(x->upload, &end_of_file, 1);
        if (n == LIBSSH2_ERROR_EAGAIN || n == 0) return 1;
        if (n != 1) return fail(x, "Could not finish the Xsixel SCP transfer");
        break;
    }
    case SCP_ACK: {
        char reply;
        ssize_t n = libssh2_channel_read(x->upload, &reply, 1);
        if (n == LIBSSH2_ERROR_EAGAIN) return 1;
        if (n != 1 || reply != 0) return fail(x, "The SSH host did not accept the Xsixel upload");
        break;
    }
    case SCP_EOF:
        rc = libssh2_channel_send_eof(x->upload);
        break;
    case SCP_WAIT_EOF:
        rc = libssh2_channel_wait_eof(x->upload);
        break;
    case SCP_CLOSE:
        rc = libssh2_channel_wait_closed(x->upload);
        if (!rc && libssh2_channel_get_exit_status(x->upload))
            return fail(x, "The remote SCP process failed to install Xsixel");
        break;
    case SCP_FREE:
        rc = libssh2_channel_free(x->upload);
        if (!rc) {
            x->upload = NULL;
            free(x->payload);
            x->payload = NULL;
        }
        break;
    case READY:
    case RELEASE_EOF:
    case RELEASE_DRAIN:
    case RELEASE_WAIT_CLOSE:
    case RELEASED:
        return 0;
    }
    if (rc == LIBSSH2_ERROR_EAGAIN) return 1;
    if (rc) {
        const char *operation = x->phase < SCP_OPEN ? "prepare Xsixel on the SSH host"
                               : x->phase == SCP_OPEN ? "start SCP for Xsixel"
                               : "close the Xsixel SCP transfer";
        snprintf(x->error, sizeof(x->error), "Could not %s (libssh2 %d)", operation, rc);
        return -1;
    }
    ++x->phase;
    return 1;
}

/* Return 0 only after reading all buffered log bytes and reaching EOF. */
int st_xsixel_read_log(st_xsixel *x, st_xsixel_log receive, void *user)
{
    for (int i = 0; i < 4; ++i) {
        char bytes[4096];
        ssize_t n = libssh2_channel_read(x->lease, bytes, sizeof(bytes));
        if (n < 0 && n != LIBSSH2_ERROR_EAGAIN)
            return fail(x, "Could not read the Xsixel log stream");
        if (n <= 0) return libssh2_channel_eof(x->lease) ? 0 : 1;
        if (receive) receive(user, bytes, (size_t)n);
    }
    return 1;
}

int st_xsixel_release(st_xsixel *x, st_xsixel_log receive, void *user)
{
    static const char done[] = "done\n";
    if (x->phase == RELEASED) return 0;

    int rc;
    if (x->phase == READY) {
        rc = send_control(x, done, sizeof(done) - 1);
        if (rc) return rc;
    } else if (x->phase == RELEASE_EOF) {
        rc = libssh2_channel_send_eof(x->lease);
    } else if (x->phase == RELEASE_DRAIN) {
        rc = st_xsixel_read_log(x, receive, user);
        if (rc) return rc;
    } else {
        rc = libssh2_channel_wait_closed(x->lease);
    }
    if (rc == LIBSSH2_ERROR_EAGAIN) return 1;
    if (rc) return fail(x, "The Xsixel setup channel did not close cleanly");
    ++x->phase;
    if (x->phase == RELEASED && libssh2_channel_get_exit_status(x->lease))
        return fail(x, "The SSH host could not remove the Xsixel session files");
    return x->phase == RELEASED ? 0 : 1;
}
