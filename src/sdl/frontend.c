/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "frontend.h"
#include "xsixel/rgb24.h"
#include <SDL3_ttf/SDL_ttf.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_SIXEL_WIDTH = 2048, MAX_SIXEL_HEIGHT = 1024, XSIZE_SETTLE_MS = 250 };

struct st_window {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    SDL_Cursor *remote_cursor;
    TTF_Font *font;
    st_vt *vt;
    uint8_t *rgb;
    st_window_stats stats;
    SDL_Rect dirty;
    SDL_FRect viewport;
    st_window_size pty_size;
    int drawable_width, drawable_height;
    Uint64 resize_after;
    bool xsixel, local_cursor_hidden, texture_ready;
    bool remote_cursor_mode, remote_cursor_invisible;
    bool refresh_hover;
    unsigned pressed_buttons;
    bool redraw, cursor_on, failed;
    float wheel_remainder;
};
static void mark(st_window *w, SDL_Rect r)
{
    SDL_Rect bounds={0,0,w->stats.width,w->stats.height},clipped;
    if (!SDL_GetRectIntersection(&bounds,&r,&clipped)) return;
    if (!w->dirty.w) w->dirty=clipped;
    else { SDL_Rect united; SDL_GetRectUnion(&w->dirty,&clipped,&united);w->dirty=united; }
    w->redraw=true;
}
static void full(st_window *w) { mark(w,(SDL_Rect){0,0,w->stats.width,w->stats.height}); }
static size_t encode(uint32_t cp,char *p)
{
    if(cp<0x80){p[0]=(char)cp;return 1;}
    if(cp<0x800){p[0]=(char)(0xc0|(cp>>6));p[1]=(char)(0x80|(cp&63));return 2;}
    if(cp<0x10000){p[0]=(char)(0xe0|(cp>>12));p[1]=(char)(0x80|((cp>>6)&63));p[2]=(char)(0x80|(cp&63));return 3;}
    p[0]=(char)(0xf0|(cp>>18));p[1]=(char)(0x80|((cp>>12)&63));p[2]=(char)(0x80|((cp>>6)&63));p[3]=(char)(0x80|(cp&63));return 4;
}
static void paint(void *user,const st_vt_cell *c,int x,int y,uint8_t *rgb,size_t stride)
{
    st_window *w=user;
    if(c->codepoint==' '&&!c->combining[0]&&!(c->attributes&ST_VT_UNDERLINE))return;
    char text[17];size_t n=encode(c->codepoint,text);
    for(int i=0;i<3&&c->combining[i];++i)n+=encode(c->combining[i],text+n);
    text[n]=0;
    int style=TTF_STYLE_NORMAL;
    if(c->attributes&ST_VT_BOLD)style|=TTF_STYLE_BOLD;
    if(c->attributes&ST_VT_UNDERLINE)style|=TTF_STYLE_UNDERLINE;
    TTF_SetFontStyle(w->font,style);
    SDL_Color color={(Uint8)(c->foreground>>16),(Uint8)(c->foreground>>8),(Uint8)c->foreground,255};
    SDL_Surface *glyph=TTF_RenderText_Blended(w->font,text,n,color);
    if(!glyph){w->failed=true;return;}
    SDL_Surface *rgba=SDL_ConvertSurface(glyph,SDL_PIXELFORMAT_RGBA32);SDL_DestroySurface(glyph);
    if(!rgba){w->failed=true;return;}
    int width=c->width*w->stats.cell_width;
    for(int dy=0;dy<rgba->h&&dy<w->stats.cell_height;++dy)for(int dx=0;dx<rgba->w&&dx<width;++dx){
        const Uint8 *s=(Uint8 *)rgba->pixels+(size_t)dy*rgba->pitch+dx*4;
        Uint8 *d=rgb+(size_t)(y+dy)*stride+(size_t)(x+dx)*3;
        for(int k=0;k<3;++k)d[k]=(Uint8)(((unsigned)s[k]*s[3]+(unsigned)d[k]*(255-s[3])+127)/255);
    }
    SDL_DestroySurface(rgba);
}
bool st_window_recreate(st_window *w)
{
    SDL_Texture *texture=SDL_CreateTexture(w->renderer,SDL_PIXELFORMAT_RGB24,SDL_TEXTUREACCESS_STREAMING,w->stats.width,w->stats.height);
    if(!texture)return false;
    if(!SDL_SetTextureScaleMode(texture,SDL_SCALEMODE_NEAREST)||!SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_NONE)){
        SDL_DestroyTexture(texture);return false;
    }
    SDL_DestroyTexture(w->texture);w->texture=texture;w->texture_ready=false;
    ++w->stats.texture_recreations;full(w);return true;
}

static SDL_FRect fit_viewport(int width, int height, int canvas_width, int canvas_height)
{
    int fitted_width = width, fitted_height = height;
    if ((int64_t)width * canvas_height > (int64_t)height * canvas_width)
        fitted_width = SDL_max(1, (int)((int64_t)height * canvas_width / canvas_height));
    else
        fitted_height = SDL_max(1, (int)((int64_t)width * canvas_height / canvas_width));
    return (SDL_FRect){(width - fitted_width) / 2, (height - fitted_height) / 2,
                       fitted_width, fitted_height};
}

static st_window_size xsixel_size(int width, int height, int cw, int ch, bool rgb)
{
    int max_width = rgb ? XSIXEL_RGB_LIMIT : MAX_SIXEL_WIDTH;
    int max_height = rgb ? XSIXEL_RGB_LIMIT : MAX_SIXEL_HEIGHT;
    if (width > max_width || height > max_height) {
        SDL_FRect bounds = fit_viewport(max_width, max_height, width, height);
        width = (int)bounds.w;
        height = (int)bounds.h;
    }
    return (st_window_size){width / cw * cw, height / ch * ch, height / ch, width / cw};
}

static SDL_FRect desktop_viewport(int width, int height, int canvas_width, int canvas_height,
                                  int cw, int ch)
{
    /* Whole terminal cells can leave a narrow border. Keep each X pixel on
     * one drawable pixel once the canvas fits, including that final cell. */
    if (width >= canvas_width && width - canvas_width < cw &&
        height >= canvas_height && height - canvas_height < ch)
        return (SDL_FRect){(width - canvas_width) / 2, (height - canvas_height) / 2,
                           canvas_width, canvas_height};
    return fit_viewport(width, height, canvas_width, canvas_height);
}

static bool geometry(st_window *w,bool unavailable)
{
    int width,height,cw,ch;
    if(!SDL_GetWindowSizeInPixels(w->window,&width,&height))return false;
    if(unavailable||width==0||height==0){
        if(!w->vt)return SDL_SetError("Initial window has no drawable");
        w->stats.presentation_suspended=1;return true;
    }
    if(width<0||height<0)return SDL_SetError("Drawable outside supported range");
    if(w->xsixel && w->vt){
        if (width != w->drawable_width || height != w->drawable_height || w->stats.presentation_suspended)
            w->resize_after = SDL_GetTicks() + XSIZE_SETTLE_MS;
        w->drawable_width = width;
        w->drawable_height = height;
        /* Fit the old canvas while the server is still drawing at its old size. */
        w->viewport = desktop_viewport(width, height, w->stats.width, w->stats.height,
                                       w->stats.cell_width, w->stats.cell_height);
        SDL_GetWindowSize(w->window,&w->stats.window_width,&w->stats.window_height);
        w->stats.pixel_density=SDL_GetWindowPixelDensity(w->window);
        w->stats.presentation_suspended=0;
        w->redraw=true;
        return true;
    }
    if(width>8192||height>8192)return SDL_SetError("Drawable outside supported range");
    float scale=SDL_GetWindowDisplayScale(w->window);if(scale<=0)return false;
    if(width==w->stats.width&&height==w->stats.height&&scale==w->stats.display_scale){
        bool resume=w->stats.presentation_suspended!=0;w->stats.presentation_suspended=0;
        if(resume)full(w);
        return true;
    }
    float old_size=TTF_GetFontSize(w->font);int old_style=TTF_GetFontStyle(w->font);
    TTF_SetFontStyle(w->font,TTF_STYLE_NORMAL);
    if(!TTF_SetFontSize(w->font,10.5f*scale)||!TTF_GetStringSize(w->font,"M",1,&cw,&ch))return false;
    if(cw<1||ch<1||cw>128||ch>128)return SDL_SetError("Font cell outside supported range");
    w->drawable_width = width;
    w->drawable_height = height;
    st_window_size size = w->xsixel ? xsixel_size(width, height, cw, ch, false) :
                                     (st_window_size){width, height, height/ch, width/cw};
    int cols=size.columns,rows=size.rows;
    if(cols<1||rows<1){
        /* Transient native resizes can bypass window-manager minimum hints.
         * Keep the last valid terminal, font metrics, framebuffer and texture;
         * only presentation pauses. VT and keyboard/text input still progress. */
        if(!w->vt)return SDL_SetError("Initial window is smaller than one text cell");
        if(!TTF_SetFontSize(w->font,old_size))return false;
        TTF_SetFontStyle(w->font,old_style);w->stats.presentation_suspended=1;return true;
    }
    if (w->xsixel) {
        width = size.width;
        height = size.height;
        w->pty_size = size;
        w->viewport = desktop_viewport(w->drawable_width, w->drawable_height, width, height, cw, ch);
    }
    Uint8 *rgb=calloc((size_t)width*height,3);if(!rgb)return SDL_SetError("Framebuffer allocation failed");
    st_sixel_config config={rows,cols,cw,ch,256,0,0,0};
    if(w->vt){if(st_vt_resize(w->vt,rows,cols,cw,ch)){free(rgb);return SDL_SetError("Terminal resize failed");}}
    /* vt is created by create() after the initial font measurement. */
    free(w->rgb);w->rgb=rgb;
    w->stats.width=width;w->stats.height=height;w->stats.rows=config.rows;w->stats.columns=config.columns;
    w->stats.cell_width=cw;w->stats.cell_height=ch;w->stats.display_scale=scale;
    w->stats.origin_x=(width-cols*cw)/2;w->stats.origin_y=(height-rows*ch)/2;
    SDL_GetWindowSize(w->window,&w->stats.window_width,&w->stats.window_height);
    w->stats.pixel_density=SDL_GetWindowPixelDensity(w->window);
    w->stats.presentation_suspended=0;
    w->dirty=(SDL_Rect){0};return st_window_recreate(w);
}
static void set_remote_cursor(void *user, int width, int height, int hot_x, int hot_y, const uint32_t *pixels)
{
    st_window *w = user;
    SDL_Cursor *cursor = NULL;
    if (width && height) {
        SDL_Surface *surface = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_ARGB8888,
                                                     (void *)pixels, width * (int)sizeof(*pixels));
        if (surface) {
            cursor = SDL_CreateColorCursor(surface, hot_x, hot_y);
            SDL_DestroySurface(surface);
        }
    }
    if (w->remote_cursor && SDL_GetCursor() == w->remote_cursor)
        SDL_SetCursor(cursor ? cursor : SDL_GetDefaultCursor());
    SDL_DestroyCursor(w->remote_cursor);
    w->remote_cursor = cursor;
    w->remote_cursor_mode = true;
    w->remote_cursor_invisible = !width && hot_x == 0;
}

st_window *st_window_create(int width,int height,const char *font,st_vt_output output,void *user,bool xsixel)
{
    st_window *w=calloc(1,sizeof(*w));if(!w)return NULL;
    w->xsixel=xsixel;
    w->cursor_on=true;
    w->window=SDL_CreateWindow("sixel-desktop",width,height,SDL_WINDOW_RESIZABLE|SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if(!w->window)goto fail;
    w->renderer=SDL_CreateRenderer(w->window,NULL);if(!w->renderer)goto fail;
    w->font=TTF_OpenFont(font,10.5f);if(!w->font)goto fail;
    if(!geometry(w,false))goto fail;
    st_sixel_config cfg={w->stats.rows,w->stats.columns,w->stats.cell_width,w->stats.cell_height,
                         256,MAX_SIXEL_WIDTH,MAX_SIXEL_HEIGHT,128u*1024u*1024u};
    w->vt=st_vt_create(&cfg,output,user);if(!w->vt)goto fail;
    if(xsixel && st_vt_set_pointer_handler(w->vt, set_remote_cursor, w)){
        SDL_SetError("Could not allocate Xsixel cursor state");
        goto fail;
    }
    if(xsixel){
        st_vt_enable_rgb24(w->vt, (int)lroundf(96.f * w->stats.display_scale));
        st_vt_enable_xsixel_resize(w->vt);
        st_vt_enable_xsixel_frame_acks(w->vt);
        const char *scroll = getenv("SIXEL_SCROLL_COPY");
        if (!scroll || strcmp(scroll, "0"))
            st_vt_enable_xsixel_scroll(w->vt);
        st_vt_enable_sixel_plus(w->vt);
    }
    if(!SDL_StartTextInput(w->window))goto fail;
    return w;
fail:
    st_window_destroy(w);return NULL;
}
void st_window_destroy(st_window *w)
{
    if(!w)return;
    SDL_DestroyCursor(w->remote_cursor);
    if(w->local_cursor_hidden)SDL_ShowCursor();
    st_vt_destroy(w->vt);free(w->rgb);TTF_CloseFont(w->font);
    SDL_DestroyTexture(w->texture);SDL_DestroyRenderer(w->renderer);SDL_DestroyWindow(w->window);free(w);
}
static bool canvas_resize_pending(const st_window *w)
{
    return w->pty_size.width != w->stats.width || w->pty_size.height != w->stats.height;
}

void st_window_enable_replay(st_window *w)
{
    st_vt_enable_rgb24_replay(w->vt, (int)lroundf(96.f * w->stats.display_scale));
}

st_window_size st_window_pty_size(st_window *w)
{
    if (!w->xsixel)
        return (st_window_size){w->stats.width, w->stats.height, w->stats.rows, w->stats.columns};
    if (!canvas_resize_pending(w) && !w->stats.presentation_suspended && !w->pressed_buttons &&
        st_vt_xsixel_resize_state(w->vt) == ST_VT_RESIZE_READY && SDL_GetTicks() >= w->resize_after) {
        st_window_size size = xsixel_size(w->drawable_width, w->drawable_height,
                                         w->stats.cell_width, w->stats.cell_height, st_vt_rgb24_pixels(w->vt) != NULL);
        if ((size.width != w->stats.width || size.height != w->stats.height) &&
            !st_vt_request_xsixel_resize(w->vt, size.rows, size.columns))
            w->pty_size = size;
    }
    return w->pty_size;
}

int st_window_feed(st_window *w,const void *bytes,size_t length)
{
    if(!w)return ST_SIXEL_INVALID;
    w->stats.host_bytes += length;
    int result = st_vt_feed(w->vt, bytes, length);
    const st_sixel_config *recorded = st_vt_recorded_geometry(w->vt);
    if (recorded) {
        if (!w->xsixel)
            w->viewport = desktop_viewport(w->drawable_width, w->drawable_height,
                                           w->stats.width, w->stats.height,
                                           w->stats.cell_width, w->stats.cell_height);
        w->xsixel = true;
        w->pty_size = (st_window_size){recorded->columns * recorded->cell_width,
                                      recorded->rows * recorded->cell_height,
                                      recorded->rows, recorded->columns};
    }
    bool new_grid = recorded && (w->stats.rows != recorded->rows || w->stats.columns != recorded->columns ||
                                 w->stats.origin_x || w->stats.origin_y);
    if (result || !w->xsixel || (!canvas_resize_pending(w) && !new_grid) ||
        st_vt_xsixel_resize_state(w->vt) != ST_VT_RESIZE_READY || st_vt_sixel_in_progress(w->vt))
        return result;

    st_window_size size = w->pty_size;
    uint8_t *pixels = calloc((size_t)size.width * size.height, 3);
    if (!pixels) return ST_SIXEL_NOMEM;
    free(w->rgb);
    w->rgb = pixels;
    w->stats.width = size.width;
    w->stats.height = size.height;
    w->stats.rows = size.rows;
    w->stats.columns = size.columns;
    w->stats.cell_width = size.width / size.columns;
    w->stats.cell_height = size.height / size.rows;
    w->stats.origin_x = w->stats.origin_y = 0;
    w->viewport = desktop_viewport(w->drawable_width, w->drawable_height, size.width, size.height,
                                   w->stats.cell_width, w->stats.cell_height);
    w->dirty = (SDL_Rect){0};
    w->refresh_hover = true;
    return st_window_recreate(w) ? ST_SIXEL_OK : ST_SIXEL_NOMEM;
}
static unsigned modifiers(SDL_Keymod mod)
{
    return ((mod&SDL_KMOD_SHIFT)?ST_VT_SHIFT:0)|((mod&SDL_KMOD_ALT)?ST_VT_ALT:0)|((mod&SDL_KMOD_CTRL)?ST_VT_CTRL:0);
}

static bool over_desktop(const st_window *w, float x, float y)
{
    return x >= w->viewport.x && y >= w->viewport.y &&
           x < w->viewport.x + w->viewport.w && y < w->viewport.y + w->viewport.h;
}

static void forward_mouse(st_window *w, int action, int button, float x, float y)
{
    unsigned mod = modifiers(SDL_GetModState());
    if (!w->xsixel) {
        st_vt_mouse(w->vt, action, button, mod,
                    (int)floorf(x) - w->stats.origin_x, (int)floorf(y) - w->stats.origin_y);
        return;
    }
    if (canvas_resize_pending(w)) return;
    unsigned mask = 1u << button;
    bool held = (w->pressed_buttons & mask) != 0;
    if (action == ST_VT_RELEASE && !held) return;
    if (!over_desktop(w, x, y) && !(held && (action == ST_VT_MOTION || action == ST_VT_RELEASE)))
        return;
    /* A drag that leaves the desktop still reaches its edge and releases. */
    if (action == ST_VT_MOTION && !held) button = 3;
    float canvas_x = (x - w->viewport.x) * w->stats.width / w->viewport.w;
    float canvas_y = (y - w->viewport.y) * w->stats.height / w->viewport.h;
    int px = (int)SDL_clamp(canvas_x, 0.f, (float)(w->stats.width - 1));
    int py = (int)SDL_clamp(canvas_y, 0.f, (float)(w->stats.height - 1));
    if (st_vt_mouse(w->vt, action, button, mod, px, py) && action == ST_VT_PRESS)
        w->pressed_buttons |= mask;
    if (action == ST_VT_RELEASE) w->pressed_buttons &= ~mask;
}

static bool update_local_cursor(st_window *w)
{
    bool over = false;
    if (!w->stats.presentation_suspended && SDL_GetMouseFocus() == w->window) {
        st_vt_state state;
        st_vt_get_state(w->vt, &state);
        if (state.mouse_tracking) {
            float x, y;
            SDL_GetMouseState(&x, &y);
            if (!SDL_RenderCoordinatesFromWindow(w->renderer, x, y, &x, &y)) return false;
            over = over_desktop(w, x, y);
            if (over && w->refresh_hover) forward_mouse(w, ST_VT_MOTION, 3, x, y);
        }
    }
    w->refresh_hover = false;
    SDL_Cursor *cursor = over && w->remote_cursor ? w->remote_cursor : SDL_GetDefaultCursor();
    if (cursor && cursor != SDL_GetCursor() && !SDL_SetCursor(cursor)) {
        if (cursor != w->remote_cursor) return false;
        /* A backend that rejects the custom shape can still provide its arrow. */
        SDL_DestroyCursor(w->remote_cursor);
        w->remote_cursor = NULL;
    }
    bool hide = over && (!w->remote_cursor_mode || w->remote_cursor_invisible);
    if (hide == w->local_cursor_hidden) return true;
    if (!(hide ? SDL_HideCursor() : SDL_ShowCursor())) return false;
    w->local_cursor_hidden = hide;
    return true;
}

bool st_window_event(st_window *w,SDL_Event *e)
{
    if(!w||!e)return false;
    switch(e->type){
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        return geometry(w,e->window.data1==0||e->window.data2==0);
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
    case SDL_EVENT_WINDOW_RESTORED:case SDL_EVENT_WINDOW_MAXIMIZED:case SDL_EVENT_WINDOW_SHOWN:
        return geometry(w,false);
    case SDL_EVENT_WINDOW_MINIMIZED:return geometry(w,true);
    }
    /* Renderer uses physical pixels (no logical size or additional scale).
     * SDL owns the one conversion from window event coordinates. */
    if(e->type==SDL_EVENT_MOUSE_MOTION||e->type==SDL_EVENT_MOUSE_BUTTON_DOWN||
       e->type==SDL_EVENT_MOUSE_BUTTON_UP||e->type==SDL_EVENT_MOUSE_WHEEL){
        if(w->stats.presentation_suspended)return true;
        if(!SDL_ConvertEventToRenderCoordinates(w->renderer,e))return false;
    }
    switch(e->type){
    case SDL_EVENT_WINDOW_EXPOSED:
        if (w->xsixel && e->window.data1 == 1) return geometry(w,false);
        w->redraw=true;break;
    case SDL_EVENT_RENDER_DEVICE_RESET:case SDL_EVENT_RENDER_TARGETS_RESET:return st_window_recreate(w);
    case SDL_EVENT_TEXT_INPUT:st_vt_text_input(w->vt,e->text.text,strlen(e->text.text));break;
    case SDL_EVENT_KEY_DOWN:{
        int key=-1;
        switch(e->key.key){
        case SDLK_UP:key=ST_VT_UP;break;case SDLK_DOWN:key=ST_VT_DOWN;break;case SDLK_RIGHT:key=ST_VT_RIGHT;break;
        case SDLK_LEFT:key=ST_VT_LEFT;break;case SDLK_HOME:key=ST_VT_HOME;break;case SDLK_END:key=ST_VT_END;break;
        case SDLK_RETURN:case SDLK_KP_ENTER:key=ST_VT_ENTER;break;case SDLK_BACKSPACE:key=ST_VT_BACKSPACE;break;
        case SDLK_TAB:key=ST_VT_TAB;break;case SDLK_ESCAPE:key=ST_VT_ESCAPE;break;case SDLK_DELETE:key=ST_VT_DELETE;break;
        }
        if(key>=0)st_vt_key(w->vt,key);
        else if((e->key.mod&SDL_KMOD_CTRL)&&e->key.key>=SDLK_A&&e->key.key<=SDLK_Z){char c=(char)(e->key.key-SDLK_A+1);st_vt_text_input(w->vt,&c,1);}
        break;
    }
    case SDL_EVENT_MOUSE_MOTION:{
        int button=e->motion.state&SDL_BUTTON_LMASK?0:e->motion.state&SDL_BUTTON_MMASK?1:e->motion.state&SDL_BUTTON_RMASK?2:3;
        forward_mouse(w,ST_VT_MOTION,button,e->motion.x,e->motion.y);break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:case SDL_EVENT_MOUSE_BUTTON_UP:{
        int button=e->button.button==SDL_BUTTON_LEFT?0:e->button.button==SDL_BUTTON_MIDDLE?1:e->button.button==SDL_BUTTON_RIGHT?2:3;
        if(button==3)break;
        forward_mouse(w,e->type==SDL_EVENT_MOUSE_BUTTON_DOWN?ST_VT_PRESS:ST_VT_RELEASE,
                      button,e->button.x,e->button.y);break;
    }
    case SDL_EVENT_MOUSE_WHEEL:{
        float dy=e->wheel.direction==SDL_MOUSEWHEEL_FLIPPED?-e->wheel.y:e->wheel.y;
        if(!isfinite(dy))break;
        w->wheel_remainder+=dy;
        int steps=(int)fminf(fabsf(w->wheel_remainder),100.0f);
        int up=w->wheel_remainder>0;
        w->wheel_remainder+=(up?-1.0f:1.0f)*steps;
        for(int i=0;i<steps;++i)forward_mouse(w,up?ST_VT_WHEEL_UP:ST_VT_WHEEL_DOWN,3,
                                             e->wheel.mouse_x,e->wheel.mouse_y);
        break;
    }
    }
    return true;
}
static bool compose(st_window *w)
{
    size_t stride=(size_t)w->stats.width*3;
    const uint8_t *pixels = st_vt_rgb24_pixels(w->vt);
    if (pixels && w->xsixel) {
        SDL_Rect r = w->dirty;
        for (int y = r.y; y < r.y + r.h; ++y) {
            size_t offset = (size_t)y * stride + r.x * 3;
            memcpy(w->rgb + offset, pixels + offset, (size_t)r.w * 3);
        }
        return true;
    }
    if(st_vt_render_rgb(w->vt,w->rgb+(size_t)w->stats.origin_y*stride+w->stats.origin_x*3,stride,paint,w)||w->failed)return false;
    st_vt_state state;st_vt_get_state(w->vt,&state);
    if(state.cursor_visible&&w->cursor_on){
        int x=w->stats.origin_x+state.column*w->stats.cell_width,y=w->stats.origin_y+state.row*w->stats.cell_height;
        for(int dy=0;dy<w->stats.cell_height;++dy)for(int dx=0;dx<w->stats.cell_width;++dx)
            for(int k=0;k<3;++k)w->rgb[(size_t)(y+dy)*stride+(x+dx)*3+k]^=255;
    }
    return true;
}
static bool render_texture(st_window *w)
{
    return SDL_SetRenderDrawColor(w->renderer,0,0,0,255) && SDL_RenderClear(w->renderer) &&
           SDL_RenderTexture(w->renderer,w->texture,NULL,w->xsixel ? &w->viewport : NULL);
}

bool st_window_present(st_window *w)
{
    if(w->xsixel && !update_local_cursor(w))return false;
    /* Do not consume pending VT damage while the native drawable is unusable. */
    if(w->stats.presentation_suspended)return true;
    /* Leave the preceding desktop frame visible until the next complete
     * rectangle arrives. Incomplete SIXEL bands can flash their background. */
    bool incomplete = w->xsixel && (st_vt_sixel_in_progress(w->vt) ||
        st_vt_xsixel_resize_state(w->vt) == ST_VT_RESIZE_REDRAW ||
        (canvas_resize_pending(w) && st_vt_xsixel_resize_state(w->vt) != ST_VT_RESIZE_REQUESTED));
    st_sixel_rect dirty;
    if(!incomplete&&st_vt_take_damage(w->vt,&dirty))
        mark(w,(SDL_Rect){dirty.x+w->stats.origin_x,dirty.y+w->stats.origin_y,dirty.width,dirty.height});
    if(!w->redraw)return true;
    if(w->dirty.w&&!incomplete){
        if(!compose(w))return false;
        void *pixels;int pitch;SDL_Rect r=w->dirty;
        if(!SDL_LockTexture(w->texture,&r,&pixels,&pitch))return false;
        if(pitch<r.w*3){SDL_UnlockTexture(w->texture);return SDL_SetError("Invalid texture row pitch");}
        for(int row=0;row<r.h;++row)memcpy((Uint8 *)pixels+(size_t)row*pitch,
            w->rgb+((size_t)(r.y+row)*w->stats.width+r.x)*3,(size_t)r.w*3);
        SDL_UnlockTexture(w->texture);w->stats.upload_pixels+=(Uint64)r.w*r.h;
        w->stats.last_pitch=pitch;w->stats.last_upload=r;w->dirty=(SDL_Rect){0};
        w->texture_ready=true;
    }
    if(!w->texture_ready)return true;
    if(!render_texture(w)||!SDL_RenderPresent(w->renderer))return false;
    ++w->stats.presents;w->redraw=false;return true;
}
void st_window_blink(st_window *w)
{
    if (st_vt_rgb24_pixels(w->vt)) return;
    st_vt_state s;st_vt_get_state(w->vt,&s);w->cursor_on=!w->cursor_on;
    if(s.cursor_visible)mark(w,(SDL_Rect){w->stats.origin_x+s.column*w->stats.cell_width,w->stats.origin_y+s.row*w->stats.cell_height,w->stats.cell_width,w->stats.cell_height});
}
void st_window_stats_get(st_window *w,st_window_stats *s){*s=w->stats;}
const st_vt *st_window_terminal(st_window *w){return w->vt;}
SDL_Window *st_window_native(st_window *w){return w->window;}
bool st_window_capture(st_window *w,const char *path,bool renderer)
{
    SDL_Surface *surface=NULL,*rgb=NULL;const Uint8 *pixels=w->rgb;int pitch=w->stats.width*3;
    int width=w->stats.width,height=w->stats.height;
    if(renderer){
        /* Read the current renderer backbuffer after rendering its persistent
         * texture again; does not upload or present. */
        if(!render_texture(w))return false;
        surface=SDL_RenderReadPixels(w->renderer,NULL);if(!surface)return false;
        rgb=SDL_ConvertSurface(surface,SDL_PIXELFORMAT_RGB24);SDL_DestroySurface(surface);if(!rgb)return false;
        pixels=rgb->pixels;pitch=rgb->pitch;width=rgb->w;height=rgb->h;
    }
    FILE *f=fopen(path,"wb");bool ok=f!=NULL;
    if(f){fprintf(f,"P6\n%d %d\n255\n",width,height);
        for(int row=0;row<height;++row)if(fwrite(pixels+(size_t)row*pitch,3,(size_t)width,f)!=(size_t)width)ok=false;
        if(fclose(f))ok=false;
    }
    SDL_DestroySurface(rgb);return ok;
}
