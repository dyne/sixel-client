/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sdl/connect.h"
#include "sdl/frontend.h"
#include "ssh/session.h"
#include <SDL3/SDL_main.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef SIXEL_BUNDLED_X11_LOCALE
#include <unistd.h>
#endif

typedef struct {
    const char *replay, *replies, *record, *report, *xsixel_log;
    int width, height;
    bool sixel_plus;
    st_ssh_config ssh;
    const st_connect_form *form;
} launch_options;

typedef struct {
    FILE *file;
    st_ssh *ssh;
    bool failed;
} destination;

typedef struct {
    st_window *window;
    destination *dest;
    FILE *record;
    FILE *log;
    int ssh_state;
    bool failed, log_failed, resize_failed, busy;
} live_input;

enum { RESOLVING, RESOLVED, DISCARDED };

typedef struct {
    SDL_Thread *thread;
    SDL_AtomicInt state;
    st_connect_form values;
    st_ssh_config config;
    st_ssh *session;
} connection_attempt;

static int SDLCALL prepare_connection(void *user)
{
    connection_attempt *attempt = user;
    attempt->session = st_ssh_create(&attempt->config);
    if (!SDL_CompareAndSwapAtomicInt(&attempt->state, RESOLVING, RESOLVED)) {
        st_ssh_destroy(attempt->session);
        free(attempt);
    }
    return 0;
}

static connection_attempt *start_connection(st_ssh_config config, const st_connect_form *form)
{
    connection_attempt *attempt = calloc(1, sizeof(*attempt));
    if (!attempt) return NULL;
    attempt->values = *form;
    config.host = attempt->values.host;
    config.user = attempt->values.user;
    config.identity = attempt->values.identity_path;
    config.known_hosts = attempt->values.known_hosts_path;
    config.command = config.command ? attempt->values.command : NULL;
    config.window_manager = config.window_manager ? attempt->values.window_manager : NULL;
    attempt->config = config;
    attempt->thread = SDL_CreateThread(prepare_connection, "SSH resolver", attempt);
    if (!attempt->thread) {
        free(attempt);
        return NULL;
    }
    return attempt;
}

static void release_connection(connection_attempt *attempt)
{
    if (!attempt) return;
    SDL_Thread *thread = attempt->thread;
    if (thread && SDL_CompareAndSwapAtomicInt(&attempt->state, RESOLVING, DISCARDED)) {
        /* Names and socket belong to the resolver until it notices cancellation. */
        SDL_DetachThread(thread);
        return;
    }
    if (thread) SDL_WaitThread(thread, NULL);
    st_ssh_destroy(attempt->session);
    free(attempt);
}

static void output(void *user, const void *bytes, size_t length)
{
    destination *d = user;
    if (d->file && (fwrite(bytes, 1, length, d->file) != length || fflush(d->file))) d->failed = true;
    if (d->ssh) st_ssh_output(d->ssh, bytes, length);
}

static void receive(void *user, const void *bytes, size_t length)
{
    live_input *input = user;
    if (input->record && (fwrite(bytes, 1, length, input->record) != length || fflush(input->record)))
        input->failed = true;
    if (st_window_feed(input->window, bytes, length)) input->failed = true;
}

static void receive_diagnostics(void *user, const void *bytes, size_t length)
{
    live_input *input = user;
    if (fwrite(bytes, 1, length, input->log) != length || fflush(input->log))
        input->log_failed = true;
}

static st_ssh_size terminal_pty_size(st_window *window)
{
    st_window_size size = st_window_pty_size(window);
    return (st_ssh_size){size.rows, size.columns, size.width, size.height};
}

static void advance_ssh(live_input *live)
{
    if (live->ssh_state != 1) return;
    bool busy = live->busy;
    live->busy = true;
    st_ssh *ssh = live->dest->ssh;
    st_ssh_resize(ssh, terminal_pty_size(live->window));
    live->ssh_state = st_ssh_step(ssh, receive, live);
    live->busy = busy;
}

static bool SDLCALL watch_live_resize(void *user, SDL_Event *event)
{
    if (event->type != SDL_EVENT_WINDOW_EXPOSED || event->window.data1 != 1 || !SDL_IsMainThread())
        return true;
    live_input *live = user;
    if (live->busy || live->resize_failed || live->failed || live->log_failed ||
        !live->dest->ssh || !st_ssh_ready(live->dest->ssh) || live->ssh_state != 1 ||
        event->window.windowID != SDL_GetWindowID(st_window_native(live->window)))
        return true;

    /* SDL posts these expose ticks from Windows' modal move/resize loop,
     * where the ordinary event loop cannot deliver the debounced PTY size. */
    live->busy = true;
    if (st_window_event(live->window, event)) {
        advance_ssh(live);
        if (!live->failed && !st_window_present(live->window)) live->resize_failed = true;
    } else {
        live->resize_failed = true;
    }
    live->busy = false;
    return true;
}

static int session_error(char *message, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    if (message) vsnprintf(message, 256, format, args);
    else {
        vfprintf(stderr, format, args);
        fputc('\n', stderr);
    }
    va_end(args);
    return 1;
}

static bool write_report(const char *path, st_window *window, st_ssh *session)
{
    FILE *report = fopen(path, "w");
    if (!report) return false;
    st_window_stats stats;
    st_ssh_stats ssh;
    st_window_stats_get(window, &stats);
    st_ssh_stats_get(session, &ssh);
    fprintf(report, "{\"drawable\":[%d,%d],\"grid\":[%d,%d],\"cell\":[%d,%d],\"host_bytes\":%llu,\"sixel_bytes\":%llu,\"upload_pixels\":%llu,\"presents\":%llu,\"write_calls\":%zu,\"short_writes\":%zu,\"write_eagain\":%zu,\"compression_outbound\":\"%s\",\"compression_inbound\":\"%s\"}\n",
        stats.width, stats.height, stats.rows, stats.columns, stats.cell_width, stats.cell_height,
        (unsigned long long)stats.host_bytes, (unsigned long long)st_vt_sixel_bytes(st_window_terminal(window)),
        (unsigned long long)stats.upload_pixels, (unsigned long long)stats.presents, ssh.writes, ssh.short_writes, ssh.write_would_block,
        st_ssh_compression(session, 1), st_ssh_compression(session, 0));
    bool ok = !ferror(report);
    return fclose(report) == 0 && ok;
}

static int run_terminal(const launch_options *options, const char *font, char *message)
{
    const bool gui = message != NULL;
    st_ssh_config config = options->ssh;
    st_window *window = NULL;
    connection_attempt *attempt = NULL;
    destination dest = {0};
    live_input live = {.dest = &dest, .ssh_state = 1};
    FILE *input = NULL;
    int result = 0;
    bool connected = false, eof = false, watching_resize = false;

    if (config.xsixel) {
        char *directory = gui ? SDL_GetPrefPath("dyne", "sixel-desktop") : NULL;
        char *path = NULL;
        if (directory) SDL_asprintf(&path, "%sxsixel.log", directory);
        const char *log_path = gui ? path : options->xsixel_log;
        live.log = log_path ? fopen(log_path, "ab") : gui ? NULL : stderr;
        SDL_free(path);
        SDL_free(directory);
        if (!live.log) {
            result = session_error(message, "Could not open the Xsixel diagnostic log.");
            goto cleanup;
        }
        config.diagnostics = receive_diagnostics;
        config.diagnostics_user = &live;
    }

    if (!gui && config.host) {
        dest.ssh = st_ssh_create(&config);
        if (!dest.ssh || *st_ssh_error(dest.ssh)) {
            result = session_error(message, "SSH: %s", st_ssh_error(dest.ssh));
            goto cleanup;
        }
    }
    if (options->replay) input = fopen(options->replay, "rb");
    if (options->replies) dest.file = fopen(options->replies, "wb");
    if ((options->replay && !input) || (options->replies && !dest.file)) {
        perror("replay file");
        result = 1;
        goto cleanup;
    }
    window = st_window_create(options->width, options->height, font, output, &dest,
                              config.xsixel || options->sixel_plus);
    if (!window) {
        result = session_error(message, "Window: %s", SDL_GetError());
        goto cleanup;
    }
    SDL_Window *native = st_window_native(window);
    if (input) st_window_enable_replay(window);
    if (gui) {
        SDL_SetWindowTitle(native, "sixel-desktop | Resolving host");
        if (!st_window_present(window)) {
            result = session_error(message, "Window: %s", SDL_GetError());
            goto cleanup;
        }
        config.size = terminal_pty_size(window);
        attempt = start_connection(config, options->form);
        if (!attempt) {
            result = session_error(message, "Could not start SSH connection.");
            goto cleanup;
        }
    }
    live.window = window;
    if (options->record && !(live.record = fopen(options->record, "wb"))) {
        perror("host recording");
        result = 1;
        goto cleanup;
    }
    if (config.xsixel) {
        watching_resize = SDL_AddEventWatch(watch_live_resize, &live);
        if (!watching_resize) {
            result = session_error(message, "Window: %s", SDL_GetError());
            goto cleanup;
        }
    }
    Uint64 blink = SDL_GetTicks();
    bool closed = false;
    while (!closed) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT ||
                (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(native))) {
                closed = true;
                break;
            }
            SDL_Window *target = SDL_GetWindowFromEvent(&event);
            if (target && target != native) continue;
            if (!st_window_event(window, &event)) {
                result = session_error(message, "Window: %s", SDL_GetError());
                break;
            }
        }
        if (closed || result) break;
        if (live.resize_failed) {
            result = session_error(message, "Could not redraw the Xsixel window during resize.");
            break;
        }
        if (attempt && attempt->thread && SDL_GetAtomicInt(&attempt->state) == RESOLVED) {
            SDL_WaitThread(attempt->thread, NULL);
            attempt->thread = NULL;
            dest.ssh = attempt->session;
            attempt->session = NULL;
            if (!dest.ssh || *st_ssh_error(dest.ssh)) {
                result = session_error(message, "SSH: %s", st_ssh_error(dest.ssh));
                break;
            }
            SDL_SetWindowTitle(native, "sixel-desktop | Connecting");
        }
        if (dest.ssh) {
            advance_ssh(&live);
            int step = live.ssh_state;
            if (step < 0) result = session_error(message, "SSH: %s", st_ssh_error(dest.ssh));
            else if (live.log_failed) result = session_error(message, "Could not write the Xsixel diagnostic log.");
            else if (live.failed) result = session_error(message, "Could not render or record the SSH stream.");
            else if (step == 0) {
                if (config.command || config.xsixel) {
                    int exit_status = st_ssh_exit_status(dest.ssh);
                    if (gui && config.xsixel && exit_status == 0) {
                        snprintf(message, 256, "Xsixel session ended.");
                        closed = true;
                    } else if (gui) {
                        snprintf(message, 256, "%s finished with exit status %d.",
                                 config.xsixel ? "Xsixel" : "Command", exit_status);
                        SDL_SetWindowTitle(native, message);
                        st_ssh_destroy(dest.ssh);
                        dest.ssh = NULL;
                    } else {
                        result = exit_status;
                        closed = true;
                    }
                } else {
                    if (gui) snprintf(message, 256, "SSH session ended.");
                    closed = true;
                }
            } else if (gui && !connected && st_ssh_ready(dest.ssh)) {
                connected = true;
                char title[384];
                snprintf(title, sizeof(title), "sixel-desktop | %s%s@%s",
                         config.xsixel ? "Xsixel | " : "", config.user, config.host);
                SDL_SetWindowTitle(native, title);
            }
        } else if (input && !eof) {
            unsigned char bytes[4096];
            size_t n = fread(bytes, 1, sizeof(bytes), input);
            if ((n && st_window_feed(window, bytes, n)) || ferror(input))
                result = session_error(message, "Could not read or render the replay.");
            eof = n < sizeof(bytes);
        }
        if (SDL_GetTicks() - blink >= 500) {
            st_window_blink(window);
            blink = SDL_GetTicks();
        }
        if (dest.failed) result = session_error(message, "Could not write terminal replies.");
        live.busy = true;
        if (!st_window_present(window) && !result)
            result = session_error(message, "Window: %s", SDL_GetError());
        live.busy = false;
        if (result) break;
        SDL_Delay(8);
    }

    if (options->report && !write_report(options->report, window, dest.ssh)) {
        perror("session report");
        result = 1;
    }
cleanup:
    if (watching_resize) SDL_RemoveEventWatch(watch_live_resize, &live);
    if (live.record && fclose(live.record)) result = 1;
    if (live.log && live.log != stderr && fclose(live.log)) result = 1;
    st_ssh_destroy(dest.ssh);
    release_connection(attempt);
    st_window_destroy(window);
    if (input) fclose(input);
    if (dest.file && fclose(dest.file)) result = 1;
    return result;
}

static int connect_gui(const char *font)
{
    st_connect_form form;
    st_connect_defaults(&form);
    form.xsixel_available = st_ssh_xsixel_available() != 0;
#if defined(_WIN32) || defined(__APPLE__)
    form.xsixel = form.xsixel_available;
#endif
    char message[256] = "";
    bool error = false;
    for (;;) {
        int picked = st_connect_prompt(&form, font, message, error);
        if (picked <= 0) return picked == 0 ? 0 : session_error(NULL, "Connection form: %s", SDL_GetError());
        launch_options options = {.width = 800, .height = 600, .form = &form, .ssh = {
            .host = form.host, .user = form.user, .port = atoi(form.port),
            .compression = 1,
            .identity = form.identity_path, .known_hosts = form.known_hosts_path,
            .command = !form.xsixel && form.command[0] ? form.command : NULL,
            .xsixel = form.xsixel, .window_manager = form.xsixel ? form.window_manager : NULL
        }};
        message[0] = 0;
        error = run_terminal(&options, font, message) != 0;
    }
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--version")) {
        puts("sixel-desktop " SIXEL_VERSION);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--xsixel-architectures")) {
        const char *arch;
        for (size_t i = 0; (arch = st_ssh_xsixel_architecture(i)); ++i)
            puts(arch);
        return 0;
    }
    char installed_font[4096];
    const char *base = SDL_GetBasePath();
#ifdef __APPLE__
    const char *font_relative = "fonts/DejaVuSansMono.ttf";
#else
    const char *font_relative = "../share/sixel-desktop/fonts/DejaVuSansMono.ttf";
#endif
    if (!base || snprintf(installed_font, sizeof(installed_font), "%s%s", base, font_relative) >= (int)sizeof(installed_font)) return 1;
#ifdef SIXEL_BUNDLED_X11_LOCALE
    char locale[4096];
    int locale_length = snprintf(locale, sizeof(locale), "%s../share/sixel-desktop/x11-locale", base);
    if (locale_length > 0 && (size_t)locale_length < sizeof(locale) && access(locale, R_OK) == 0)
        SDL_setenv_unsafe("XLOCALEDIR", locale, 0);
#endif
#ifdef __APPLE__
    const char *font = installed_font;
#else
    SDL_IOStream *font_probe = SDL_IOFromFile(installed_font, "rb");
    const char *font = font_probe ? installed_font : SIXEL_FONT_PATH;
    if (font_probe) SDL_CloseIO(font_probe);
#endif

    const bool gui = argc == 1;
    launch_options options = {.width = 800, .height = 600, .ssh = {.port = 22, .compression = 1}};
    const char *remote = NULL;
    char target[1024];
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--replay") && i + 1 < argc) options.replay = argv[++i];
        else if (!strcmp(argv[i], "--font") && i + 1 < argc) font = argv[++i];
        else if (!strcmp(argv[i], "--replies") && i + 1 < argc) options.replies = argv[++i];
        else if (!strcmp(argv[i], "--identity") && i + 1 < argc) options.ssh.identity = argv[++i];
        else if (!strcmp(argv[i], "--known-hosts") && i + 1 < argc) options.ssh.known_hosts = argv[++i];
        else if (!strcmp(argv[i], "--port") && i + 1 < argc) {
            char *end;
            long port = strtol(argv[++i], &end, 10);
            if (*end || port < 1 || port > 65535) return 2;
            options.ssh.port = (int)port;
        } else if (!strcmp(argv[i], "--compress")) options.ssh.compression = 1;
        else if (!strcmp(argv[i], "--no-compress")) options.ssh.compression = 0;
        else if (!strcmp(argv[i], "--record-host") && i + 1 < argc) options.record = argv[++i];
        else if (!strcmp(argv[i], "--session-report") && i + 1 < argc) options.report = argv[++i];
        else if (!strcmp(argv[i], "--command") && i + 1 < argc) options.ssh.command = argv[++i];
        else if (!strcmp(argv[i], "--xsixel")) options.ssh.xsixel = 1;
        else if (!strcmp(argv[i], "--sixel-plus")) options.sixel_plus = true;
        else if (!strcmp(argv[i], "--window-manager") && i + 1 < argc) options.ssh.window_manager = argv[++i];
        else if (!strcmp(argv[i], "--xsixel-log") && i + 1 < argc) options.xsixel_log = argv[++i];
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            if (sscanf(argv[++i], "%dx%d", &options.width, &options.height) != 2) return 2;
        } else if (argv[i][0] != '-' && !remote) remote = argv[i];
        else {
            fputs("Usage: sixel-desktop [--replay FILE [--replies FILE] | user@host --identity FILE --known-hosts FILE [--port N] [--no-compress] [--command STRING | --xsixel]]\n"
                  "Common: [--size 800x600] [--font FILE]\n"
                  "Xsixel: [--window-manager NAME] [--xsixel-log FILE]\n"
                  "Manual Xsixel: --sixel-plus with --command STRING\n", stderr);
            return 2;
        }
    }
    if (!gui && ((!options.replay && !remote) || (options.replay && remote) ||
        (!remote && (options.record || options.report || options.ssh.command || options.ssh.xsixel ||
                     options.ssh.window_manager)) ||
        options.width < 64 || options.height < 64 || options.width > 8192 || options.height > 8192)) return 2;
    if (options.ssh.xsixel && options.ssh.command) {
        fputs("--xsixel and --command cannot be combined.\n", stderr);
        return 2;
    }
    if (options.sixel_plus && !options.ssh.command) {
        fputs("--sixel-plus requires an SSH --command that runs Xsixel.\n", stderr);
        return 2;
    }
    if (options.xsixel_log && !options.ssh.xsixel) {
        fputs("--xsixel-log requires --xsixel.\n", stderr);
        return 2;
    }
    if (options.ssh.window_manager && (!options.ssh.xsixel ||
        !st_ssh_xsixel_valid_manager(options.ssh.window_manager))) {
        fputs("--window-manager requires --xsixel and a remote executable name.\n", stderr);
        return 2;
    }
    if (options.ssh.xsixel && !st_ssh_xsixel_available()) {
        fputs("This build has no embedded Xsixel. Configure SIXEL_XSIXEL_BINARIES to enable it.\n", stderr);
        return 2;
    }
    if (remote) {
        if (strlen(remote) >= sizeof(target) || !options.ssh.identity || !options.ssh.known_hosts) return 2;
        strcpy(target, remote);
        char *at = strrchr(target, '@');
        if (!at || at == target || !at[1]) return 2;
        *at = 0;
        options.ssh.user = target;
        options.ssh.host = at + 1;
    }
    if (gui) SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
    if (!SDL_Init(SDL_INIT_VIDEO) || !TTF_Init()) {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        TTF_Quit();
        SDL_Quit();
        return 1;
    }
    int result = gui ? connect_gui(font) : run_terminal(&options, font, NULL);
    TTF_Quit();
    SDL_Quit();
    return result;
}
