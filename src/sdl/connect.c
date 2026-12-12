/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "connect.h"

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { HOST, USER, PORT, IDENTITY, KNOWN_HOSTS, COMMAND, XSIXEL, CONNECT };
enum { FORM_WIDTH = 680, FORM_HEIGHT = 530, MIN_WIDTH = 550, MIN_HEIGHT = 516 };
static const SDL_Color background = {17, 22, 27, 255};
static const SDL_Color field_bg = {24, 31, 37, 255};
static const SDL_Color border = {72, 87, 99, 255};
static const SDL_Color ink = {236, 242, 245, 255};
static const SDL_Color muted = {157, 175, 188, 255};
static const SDL_Color accent = {135, 223, 195, 255};
static const SDL_Color accent_hover = {169, 240, 216, 255};
static const SDL_Color accent_pressed = {110, 199, 171, 255};
static const SDL_Color selection = {46, 80, 77, 255};
static const SDL_Color error_ink = {255, 170, 155, 255};

typedef struct {
    const char *label, *hint;
    char *value;
    size_t capacity;
} field;

typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    TTF_Font *heading, *label, *input;
    field fields[XSIXEL];
    SDL_FRect controls[CONNECT + 1];
    st_connect_form *form;
    size_t cursor, anchor;
    int focus;
    float x, y, width, scale;
    const char *message;
    bool error, pressed;
} prompt;

void st_connect_defaults(st_connect_form *form)
{
    *form = (st_connect_form){0};
    strcpy(form->port, "22");
    strcpy(form->identity, "~/.ssh/id_ed25519");
    strcpy(form->known_hosts, "~/.ssh/known_hosts");
}

static bool readable_path(const char *entry, char *path)
{
    if (entry[0] == '~' && (entry[1] == '/' || entry[1] == '\\')) {
        const char *home = SDL_GetUserFolder(SDL_FOLDER_HOME);
        if (!home) return false;
        int length = snprintf(path, ST_CONNECT_PATH_CAPACITY, "%s%s", home, entry + 2);
        if (length < 0 || length >= ST_CONNECT_PATH_CAPACITY) return false;
    } else {
        SDL_strlcpy(path, entry, ST_CONNECT_PATH_CAPACITY);
    }
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path, &info) || info.type != SDL_PATHTYPE_FILE) return false;
    SDL_IOStream *file = SDL_IOFromFile(path, "rb");
    return file && SDL_CloseIO(file);
}

static const char *validate(st_connect_form *form, int *invalid)
{
    *invalid = HOST;
    if (!form->host[0] || strpbrk(form->host, " \t@/[]"))
        return "Enter a hostname or an IP address.";
    *invalid = USER;
    if (!form->user[0] || strpbrk(form->user, " \t@"))
        return "Enter the remote SSH username.";
    *invalid = PORT;
    char *end;
    long port = strtol(form->port, &end, 10);
    if (end == form->port || *end || port < 1 || port > 65535 ||
        strspn(form->port, "0123456789") != strlen(form->port))
        return "Enter a port from 1 to 65535.";
    *invalid = IDENTITY;
    if (!readable_path(form->identity, form->identity_path)) return "Enter a readable private key file.";
    *invalid = KNOWN_HOSTS;
    if (!readable_path(form->known_hosts, form->known_hosts_path)) return "Enter a readable known_hosts file.";
    *invalid = COMMAND;
    if (form->xsixel && !st_ssh_xsixel_valid_manager(form->window_manager))
        return "Enter a window manager executable name, such as wmaker or openbox.";
    return NULL;
}

static bool color(SDL_Renderer *renderer, SDL_Color value)
{
    return SDL_SetRenderDrawColor(renderer, value.r, value.g, value.b, value.a);
}

static bool box(SDL_Renderer *renderer, SDL_FRect rect, SDL_Color fill, SDL_Color edge)
{
    return color(renderer, fill) && SDL_RenderFillRect(renderer, &rect) &&
           color(renderer, edge) && SDL_RenderRect(renderer, &rect);
}

static bool draw_text(prompt *p, TTF_Font *font, const char *value, size_t length,
                      SDL_Color shade, float x, float y, int wrap)
{
    if (!*value) return true;
    SDL_Surface *surface = wrap ? TTF_RenderText_Blended_Wrapped(font, value, length, shade, wrap)
                                : TTF_RenderText_Blended(font, value, length, shade);
    if (!surface) return false;
    SDL_Texture *texture = SDL_CreateTextureFromSurface(p->renderer, surface);
    SDL_FRect rect = {x, y, surface->w / p->scale, surface->h / p->scale};
    SDL_DestroySurface(surface);
    if (!texture) return false;
    bool ok = SDL_RenderTexture(p->renderer, texture, NULL, &rect);
    SDL_DestroyTexture(texture);
    return ok;
}

static bool text(prompt *p, TTF_Font *font, const char *value, SDL_Color shade,
                 float x, float y, int wrap)
{
    return draw_text(p, font, value, 0, shade, x, y, wrap);
}

static float text_width(prompt *p, const char *value, size_t count)
{
    int width = 0, height;
    if (count) TTF_GetStringSize(p->input, value, count, &width, &height);
    return width / p->scale;
}

static void focus(prompt *p, int index)
{
    p->focus = index;
    p->cursor = index < XSIXEL ? strlen(p->fields[index].value) : 0;
    p->anchor = p->cursor;
}

static bool layout(prompt *p)
{
    int w, h, pixel_width, pixel_height;
    if (!SDL_GetWindowSize(p->window, &w, &h) ||
        !SDL_GetRenderOutputSize(p->renderer, &pixel_width, &pixel_height)) return false;
    if (w <= 0 || h <= 0 || pixel_width <= 0 || pixel_height <= 0) return true;
    float scale = (float)pixel_width / w;
    if (scale != p->scale) {
        if (!TTF_SetFontSize(p->heading, 26 * scale) ||
            !TTF_SetFontSize(p->label, 13 * scale) ||
            !TTF_SetFontSize(p->input, 15 * scale)) return false;
        p->scale = scale;
    }
    if (!SDL_SetRenderScale(p->renderer, scale, (float)pixel_height / h)) return false;
    p->width = SDL_clamp(w - 64.f, 300.f, 616.f);
    p->x = (w - p->width) / 2;
    p->y = SDL_max(20.f, (h - 478.f) / 2);
    float x = p->x, y = p->y + 90, width = p->width;
    p->controls[HOST] = (SDL_FRect){x, y, width, 36};
    p->controls[USER] = (SDL_FRect){x, y + 65, width - 106, 36};
    p->controls[PORT] = (SDL_FRect){x + width - 90, y + 65, 90, 36};
    for (int i = IDENTITY; i <= COMMAND; ++i)
        p->controls[i] = (SDL_FRect){x, y + (i - 1) * 65, width, 36};
    p->controls[XSIXEL] = (SDL_FRect){x, y + 305, 210, 26};
    p->controls[CONNECT] = (SDL_FRect){x + width - 116, y + 351, 116, 40};
    return true;
}

static size_t adjacent(const char *text, size_t index, bool forward);

static bool draw_field(prompt *p, int index, SDL_FPoint mouse)
{
    SDL_FRect rect = p->controls[index];
    const field *f = &p->fields[index];
    bool focused = p->focus == index;
    SDL_Color outline = focused ? accent : SDL_PointInRectFloat(&mouse, &rect) ? muted : border;
    if (!text(p, p->label, f->label, ink, rect.x, rect.y - 20, 0) ||
        !box(p->renderer, rect, field_bg, outline)) return false;

    const float inset = 11;
    SDL_Rect clip = {(int)(rect.x + inset), (int)(rect.y + 2), (int)(rect.w - 2 * inset), (int)(rect.h - 4)};
    if (!SDL_SetRenderClipRect(p->renderer, &clip)) return false;
    bool ok = true;
    /* Render a bounded span so a pasted command cannot exceed a GPU texture's width. */
    int columns = (int)(clip.w / SDL_max(1.f, text_width(p, "M", 1))) + 2;
    size_t first = focused ? p->cursor : 0;
    for (int i = 0; i < columns && first; ++i) first = adjacent(f->value, first, false);
    if (!focused && (index == IDENTITY || index == KNOWN_HOSTS)) {
        first = strlen(f->value);
        for (int i = 0; i < columns - 5 && first; ++i) first = adjacent(f->value, first, false);
    }
    size_t last = first;
    for (int i = 0; i < columns * 2 && f->value[last]; ++i) last = adjacent(f->value, last, true);
    float caret = focused ? text_width(p, f->value + first, p->cursor - first) : 0;
    float offset = SDL_max(0.f, caret - clip.w + 2);
    float x = rect.x + inset - offset;
    if (!focused && first) {
        ok = text(p, p->input, "...", muted, x, rect.y + 8, 0);
        x += text_width(p, "...", 3);
    }
    if (focused && p->anchor != p->cursor) {
        size_t visible_anchor = SDL_clamp(p->anchor, first, last);
        float anchor = text_width(p, f->value + first, visible_anchor - first);
        SDL_FRect highlight = {x + SDL_min(caret, anchor), rect.y + 6, SDL_fabsf(anchor - caret), rect.h - 12};
        ok = color(p->renderer, selection) && SDL_RenderFillRect(p->renderer, &highlight);
    }
    if (ok && *f->value) ok = draw_text(p, p->input, f->value + first, last - first, ink, x, rect.y + 8, 0);
    else if (ok) ok = text(p, p->input, f->hint, muted, x, rect.y + 8, 0);
    if (ok && focused && (SDL_GetWindowFlags(p->window) & SDL_WINDOW_INPUT_FOCUS)) {
        SDL_FRect line = {x + caret, rect.y + 7, 1, rect.h - 14};
        ok = color(p->renderer, accent) && SDL_RenderFillRect(p->renderer, &line);
    }
    return SDL_SetRenderClipRect(p->renderer, NULL) && ok;
}

static bool render(prompt *p)
{
    if (!layout(p)) return false;
    SDL_FPoint mouse;
    SDL_GetMouseState(&mouse.x, &mouse.y);
    if (!color(p->renderer, background) || !SDL_RenderClear(p->renderer) ||
        !text(p, p->heading, "Connect to a host", ink, p->x, p->y, 0) ||
        !text(p, p->label, "Use a private key and a verified host entry.", muted, p->x, p->y + 35, 0)) return false;
    if (p->form->xsixel)
        p->fields[COMMAND] = (field){"Window manager", "wmaker (Window Maker)",
                                     p->form->window_manager, sizeof(p->form->window_manager)};
    else
        p->fields[COMMAND] = (field){"Command (optional)", "Leave empty for an interactive shell",
                                     p->form->command, sizeof(p->form->command)};
    for (int i = 0; i < XSIXEL; ++i)
        if (!draw_field(p, i, mouse)) return false;
    if (p->form->xsixel_available) {
        SDL_FRect option = p->controls[XSIXEL];
        SDL_FRect check = {option.x, option.y + 4, 17, 17};
        SDL_Color edge = p->focus == XSIXEL || SDL_PointInRectFloat(&mouse, &option) ? accent : border;
        if (!box(p->renderer, check, p->form->xsixel ? accent : field_bg, edge) ||
            (p->form->xsixel && !text(p, p->label, "x", background, check.x + 5, check.y, 0)) ||
            !text(p, p->label, "Start an Xsixel X11 session", ink, option.x + 26, option.y + 5, 0))
            return false;
    }
    SDL_FRect button = p->controls[CONNECT];
    if (p->focus == CONNECT) {
        SDL_FRect ring = {button.x - 3, button.y - 3, button.w + 6, button.h + 6};
        if (!color(p->renderer, accent) || !SDL_RenderRect(p->renderer, &ring)) return false;
    }
    bool hovered = SDL_PointInRectFloat(&mouse, &button);
    SDL_Color action = hovered ? (p->pressed ? accent_pressed : accent_hover) : accent;
    if (!box(p->renderer, button, action, action) ||
        !text(p, p->input, "Connect", background, button.x + 27, button.y + 10, 0)) return false;
    if (p->message && !text(p, p->label, p->message, p->error ? error_ink : muted,
                            p->x, button.y + 1, (int)((p->width - 138) * p->scale))) return false;
    return SDL_RenderPresent(p->renderer);
}

static size_t adjacent(const char *text, size_t index, bool forward)
{
    if (forward) {
        if (text[index]) {
            ++index;
            while (((unsigned char)text[index] & 0xC0) == 0x80) ++index;
        }
    } else if (index) {
        --index;
        while (index && ((unsigned char)text[index] & 0xC0) == 0x80) --index;
    }
    return index;
}

static void replace(prompt *p, const char *insert)
{
    field *f = &p->fields[p->focus];
    size_t start = SDL_min(p->anchor, p->cursor), end = SDL_max(p->anchor, p->cursor);
    size_t length = strlen(f->value), added = strlen(insert);
    for (size_t i = 0; i < added; ++i)
        if ((unsigned char)insert[i] < 32 || insert[i] == 127) {
            p->message = "Use a single line of text.";
            p->error = true;
            return;
        }
    if (length - (end - start) + added >= f->capacity) {
        p->message = "This field is too long.";
        p->error = true;
        return;
    }
    memmove(f->value + start + added, f->value + end, length - end + 1);
    memcpy(f->value + start, insert, added);
    p->cursor = p->anchor = start + added;
    p->message = NULL;
}

static void edit_key(prompt *p, SDL_KeyboardEvent key)
{
    const char *value = p->fields[p->focus].value;
    bool shifted = (key.mod & SDL_KMOD_SHIFT) != 0;
    if (key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) {
        if (key.key == SDLK_A) {
            p->anchor = 0;
            p->cursor = strlen(value);
        } else if (key.key == SDLK_V) {
            char *clipboard = SDL_GetClipboardText();
            if (clipboard && *clipboard) replace(p, clipboard);
            SDL_free(clipboard);
        } else if ((key.key == SDLK_C || key.key == SDLK_X) && p->cursor != p->anchor) {
            size_t start = SDL_min(p->cursor, p->anchor), end = SDL_max(p->cursor, p->anchor);
            char *copy = SDL_strndup(value + start, end - start);
            if (copy && SDL_SetClipboardText(copy) && key.key == SDLK_X) replace(p, "");
            SDL_free(copy);
        }
        return;
    }
    switch (key.key) {
    case SDLK_LEFT: case SDLK_RIGHT: {
        bool forward = key.key == SDLK_RIGHT;
        if (!shifted && p->cursor != p->anchor)
            p->cursor = forward ? SDL_max(p->anchor, p->cursor) : SDL_min(p->anchor, p->cursor);
        else p->cursor = adjacent(value, p->cursor, forward);
        break;
    }
    case SDLK_HOME: p->cursor = 0; break;
    case SDLK_END: p->cursor = strlen(value); break;
    case SDLK_BACKSPACE: case SDLK_DELETE:
        if (p->anchor == p->cursor)
            p->anchor = adjacent(value, p->cursor, key.key == SDLK_DELETE);
        replace(p, "");
        return;
    default: return;
    }
    if (!shifted) p->anchor = p->cursor;
}

int st_connect_prompt(st_connect_form *form, const char *font, const char *message, bool error)
{
    prompt p = {.fields = {
        {"Host", "server.example", form->host, sizeof(form->host)},
        {"User", "SSH username", form->user, sizeof(form->user)},
        {"Port", "22", form->port, sizeof(form->port)},
        {"Private key", "Path to your SSH private key", form->identity, sizeof(form->identity)},
        {"Known hosts", "Path to your known_hosts file", form->known_hosts, sizeof(form->known_hosts)}
    }, .form = form, .message = message, .error = error};
    int result = -1;
    p.window = SDL_CreateWindow("sixel-desktop | Connect", FORM_WIDTH, FORM_HEIGHT,
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
    if (!p.window || !SDL_SetWindowMinimumSize(p.window, MIN_WIDTH, MIN_HEIGHT)) goto cleanup;
    p.renderer = SDL_CreateRenderer(p.window, NULL);
    p.heading = TTF_OpenFont(font, 26);
    p.label = TTF_OpenFont(font, 13);
    p.input = TTF_OpenFont(font, 15);
    if (!p.renderer || !p.heading || !p.label || !p.input) goto cleanup;
    TTF_SetFontStyle(p.heading, TTF_STYLE_BOLD);
    if (!SDL_ShowWindow(p.window) || !SDL_StartTextInput(p.window)) goto cleanup;
    focus(&p, HOST);

    for (;;) {
        if (!render(&p)) break;
        SDL_Event event;
        if (!SDL_WaitEvent(&event)) break;
        SDL_WindowID id = SDL_GetWindowID(p.window);
        if (event.type == SDL_EVENT_QUIT || (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == id)) {
            result = 0;
            break;
        }
        bool submit = false;
        if (event.type == SDL_EVENT_KEY_DOWN && event.key.windowID == id) {
            SDL_KeyboardEvent key = event.key;
            if (key.key == SDLK_TAB) {
                int direction = key.mod & SDL_KMOD_SHIFT ? CONNECT : 1;
                int next = (p.focus + direction) % (CONNECT + 1);
                if (next == XSIXEL && !form->xsixel_available)
                    next = (next + direction) % (CONNECT + 1);
                focus(&p, next);
            } else if (p.focus == XSIXEL && key.key == SDLK_SPACE) {
                if (!key.repeat) form->xsixel = !form->xsixel;
            } else if (key.key == SDLK_RETURN || key.key == SDLK_KP_ENTER) submit = !key.repeat;
            else if (key.key == SDLK_ESCAPE) {
                result = 0;
                break;
            } else if (p.focus < XSIXEL) edit_key(&p, key);
        } else if (event.type == SDL_EVENT_TEXT_INPUT && event.text.windowID == id && p.focus < XSIXEL) {
            replace(&p, event.text.text);
        } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.windowID == id && event.button.button == SDL_BUTTON_LEFT) {
            SDL_FPoint click = {event.button.x, event.button.y};
            for (int i = 0; i <= CONNECT; ++i) {
                if (i == XSIXEL && !form->xsixel_available) continue;
                if (!SDL_PointInRectFloat(&click, &p.controls[i])) continue;
                focus(&p, i);
                if (i == XSIXEL) form->xsixel = !form->xsixel;
                p.pressed = i == CONNECT;
                break;
            }
        } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.windowID == id && event.button.button == SDL_BUTTON_LEFT) {
            SDL_FPoint release = {event.button.x, event.button.y};
            submit = p.pressed && SDL_PointInRectFloat(&release, &p.controls[CONNECT]);
            p.pressed = false;
        } else if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST && event.window.windowID == id) {
            p.pressed = false;
        }
        if (submit) {
            int invalid;
            p.message = validate(form, &invalid);
            if (!p.message) {
                result = 1;
                break;
            }
            p.error = true;
            focus(&p, invalid);
        }
    }
cleanup:
    if (p.window) SDL_StopTextInput(p.window);
    TTF_CloseFont(p.input);
    TTF_CloseFont(p.label);
    TTF_CloseFont(p.heading);
    SDL_DestroyRenderer(p.renderer);
    SDL_DestroyWindow(p.window);
    return result;
}
