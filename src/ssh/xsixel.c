/* SPDX-License-Identifier: MIT */
#include "xsixel.h"
#include "incbin.h"
#include "xsixel-script.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

INCBIN(XsixelZstd, "xsixel-payload.zst");

#define DIRECTORY_PREFIX "/tmp/sixel-client."
#define DIRECTORY_TEMPLATE DIRECTORY_PREFIX "XXXXXXXXXX"
#define UPLOAD_SUFFIX "/upload/Xsixel"

/* Use a shell-safe SCP path into staging under the remote home directory.
 * The auxiliary channel owns staging and session files until disconnect. */
static const char prepare_command[] =
    "if [ \"$(uname -s):$(uname -m)\" != Linux:x86_64 ]; then printf 'platform\\n'; exit 1; fi; "
    "for tool in scp xauth xterm xkbcomp mkdir mktemp ln mv od tr cat rm sleep; do "
    "command -v \"$tool\" >/dev/null || { printf 'missing:%s\\n' \"$tool\"; exit 1; }; done; "
    "umask 077; install_dir=\"${HOME:?}/.local/lib/xsixel\"; mkdir -p -- \"$install_dir\" || exit 1; "
    "dir=$(mktemp -d " DIRECTORY_TEMPLATE ") || exit 1; upload=; "
    "trap 'rm -rf -- \"$dir\" ${upload:+\"$upload\"} || exit 1' EXIT; trap 'exit 1' HUP INT TERM; "
    "upload=$(mktemp -d \"$install_dir/.upload.XXXXXXXXXX\") || exit 1; "
    "ln -s -- \"$upload\" \"$dir/upload\" || exit 1; "
    "printf '%s\\n' \"$dir\"; cat >/dev/null";

enum phase {
    PREPARE_OPEN, PREPARE_EXEC, PREPARE_READ,
    SCP_OPEN, SCP_WRITE, SCP_END, SCP_ACK, SCP_EOF, SCP_WAIT_EOF, SCP_CLOSE, SCP_FREE,
    READY, RELEASE_WAIT_EOF, RELEASE_WAIT_CLOSE, RELEASED
};

struct st_xsixel {
    enum phase phase;
    LIBSSH2_CHANNEL *lease, *upload;
    unsigned char *payload;
    size_t size, offset, pending;
    char reply[64];
    size_t received;
    char path[sizeof(DIRECTORY_TEMPLATE UPLOAD_SUFFIX)];
    char command[sizeof(launch_script) + sizeof(DIRECTORY_TEMPLATE)];
    char error[128];
};

st_xsixel *st_xsixel_create(void)
{
    return calloc(1, sizeof(st_xsixel));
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

static int decompress(st_xsixel *x)
{
    unsigned long long size = ZSTD_getFrameContentSize(gXsixelZstdData, gXsixelZstdSize);
    if (size < 64 || size > 64u * 1024u * 1024u)
        return fail(x, "Invalid embedded Xsixel payload size");
    x->size = (size_t)size;
    x->payload = malloc(x->size);
    if (!x->payload) return fail(x, "Could not allocate the Xsixel payload");
    if (ZSTD_decompress(x->payload, x->size, gXsixelZstdData, gXsixelZstdSize) != x->size)
        return fail(x, "Could not decompress the embedded Xsixel payload");
    return 0;
}

static int read_directory(st_xsixel *x)
{
    static const char suffix_chars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    ssize_t n = libssh2_channel_read(x->lease, x->reply + x->received,
                                     sizeof(x->reply) - x->received - 1);
    if (n == LIBSSH2_ERROR_EAGAIN) return 1;
    if (n <= 0) return fail(x, "Could not prepare ~/.local/lib/xsixel on the SSH host");
    x->received += (size_t)n;
    char *end = memchr(x->reply, '\n', x->received);
    if (!end && x->received < sizeof(x->reply) - 1) return 1;
    if (!end || end != x->reply + x->received - 1 ||
        memchr(x->reply, '\0', x->received))
        return fail(x, "Invalid reply from Xsixel setup on the SSH host");
    *end = '\0';
    if (!strcmp(x->reply, "platform"))
        return fail(x, "The embedded Xsixel requires a Linux x86_64 SSH host");
    if (!strncmp(x->reply, "missing:", 8)) {
        const char *tool = x->reply + 8;
        if (*tool && strspn(tool, suffix_chars) == strlen(tool)) {
            snprintf(x->error, sizeof(x->error), "Xsixel requires %s on the SSH host", tool);
            return -1;
        }
    }
    /* libssh2 builds a shell command for SCP, so only accept our exact template. */
    const size_t prefix = sizeof(DIRECTORY_PREFIX) - 1;
    if ((size_t)(end - x->reply) != sizeof(DIRECTORY_TEMPLATE) - 1 ||
        memcmp(x->reply, DIRECTORY_PREFIX, prefix) ||
        strspn(x->reply + prefix, suffix_chars) != sizeof(DIRECTORY_TEMPLATE) - 1 - prefix)
        return fail(x, "Invalid upload directory from Xsixel setup on the SSH host");
    const size_t directory_length = sizeof(DIRECTORY_TEMPLATE) - 1;
    memcpy(x->path, x->reply, directory_length);
    memcpy(x->path + directory_length, UPLOAD_SUFFIX, sizeof(UPLOAD_SUFFIX));
    memcpy(x->command, launch_script, sizeof(launch_script) - 1);
    memcpy(x->command + sizeof(launch_script) - 1, x->reply, directory_length + 1);
    return 0;
}

int st_xsixel_step(st_xsixel *x, LIBSSH2_SESSION *session)
{
    static const char end_of_file = '\0';
    int rc = 0;
    switch (x->phase) {
    case PREPARE_OPEN:
        x->lease = libssh2_channel_open_session(session);
        rc = x->lease ? 0 : libssh2_session_last_errno(session);
        break;
    case PREPARE_EXEC:
        rc = libssh2_channel_exec(x->lease, prepare_command);
        break;
    case PREPARE_READ:
        rc = read_directory(x);
        if (rc) return rc;
        if (decompress(x)) return -1;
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
    case RELEASE_WAIT_EOF:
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

int st_xsixel_release(st_xsixel *x)
{
    if (x->phase == RELEASED) return 0;
    int rc;
    if (x->phase == READY) {
        rc = libssh2_channel_send_eof(x->lease);
    } else if (x->phase == RELEASE_WAIT_EOF) {
        rc = libssh2_channel_wait_eof(x->lease);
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
