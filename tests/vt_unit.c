/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "vt/vt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { fprintf(stderr,"line %d: %s\n",__LINE__,#x); exit(1); } } while (0)
typedef struct { char bytes[16384]; size_t length; } sink;
static void emit(void *u,const void *p,size_t n) { sink *s=u; CHECK(n<sizeof(s->bytes)-s->length);memcpy(s->bytes+s->length,p,n);s->length+=n;s->bytes[s->length]=0; }
static st_vt *create(sink *s) { st_sixel_config c={4,8,6,13,256,0,0,0};st_vt *t=st_vt_create(&c,emit,s);CHECK(t);return t; }
static void feed(st_vt *t,const char *s) { CHECK(st_vt_feed(t,s,strlen(s))==0); }
static st_vt_state state(st_vt *t) { st_vt_state s;st_vt_get_state(t,&s);return s; }
static void expect(sink *s,const char *v) { CHECK(s->length==strlen(v));CHECK(!memcmp(s->bytes,v,s->length));s->length=0;s->bytes[0]=0; }
static uint32_t cp(st_vt *t,int row,int col) { return st_vt_cell_at(t,row,col)->codepoint; }

typedef struct {
    int calls, width, height, x, y;
    uint32_t pixels[2];
} pointer_capture;

static void capture_pointer(void *user, int width, int height, int x, int y, const uint32_t *pixels)
{
    pointer_capture *capture = user;
    ++capture->calls;
    capture->width = width;
    capture->height = height;
    capture->x = x;
    capture->y = y;
    CHECK(width * height <= 2);
    if (width && height)
        memcpy(capture->pixels, pixels, (size_t)width * height * sizeof(*pixels));
}

static void pointer_packets(void)
{
    sink out = {0};
    st_vt *t = create(&out);
    pointer_capture cursor = {0};
    CHECK(!st_vt_set_pointer_handler(t, capture_pointer, &cursor));
    feed(t, "\033P=1;2;1;1;0p80ff");
    feed(t, "000000000000\033");
    CHECK(cursor.calls == 0);
    feed(t, "\\");
    CHECK(cursor.calls == 1 && cursor.width == 2 && cursor.height == 1 && cursor.x == 1 && cursor.y == 0);
    CHECK(cursor.pixels[0] == 0x80ff0000 && cursor.pixels[1] == 0);
    feed(t, "\033P=1;129;1;0;0p00000000\033\\"
            "\033P=1;1;1;1;0p00000000\033\\"
            "\033P=1;1;1;0;0pfffffffg\033\\"
            "\033P=1;1;1;0;0p00000000a\033\\"
            "\033P=1;1;1;0;0p00\033\\"
            "\033P=1;1;1;0;0p00000000\030");
    CHECK(cursor.calls == 1);
    feed(t, "\033P=1;0;0;0;0p\033\\");
    CHECK(cursor.calls == 2 && cursor.width == 0 && cursor.height == 0 && cursor.x == 0);
    feed(t, "\033P=1;0;0;1;0p\033\\Z");
    CHECK(cursor.calls == 3 && cursor.x == 1 && cp(t, 0, 0) == 'Z');
    st_vt_destroy(t);
}

static void xsixel_resize_packets(void)
{
    st_sixel_config config = {2, 4, 2, 3, 256, 24, 24, 1024 * 1024};
    st_vt *t = st_vt_create(&config, NULL, NULL);
    CHECK(t != NULL);
    feed(t, "\033[=1;8;6;4;2t"); /* Unmanaged terminals ignore the announcement. */
    CHECK(st_vt_xsixel_resize_state(t) == ST_VT_RESIZE_OFF);
    st_vt_enable_xsixel_resize(t);
    feed(t, "\033[=1;8;6;");
    CHECK(st_vt_xsixel_resize_state(t) == ST_VT_RESIZE_PROBE);
    feed(t, "4;2t");
    CHECK(st_vt_xsixel_resize_state(t) == ST_VT_RESIZE_READY);
    CHECK(st_vt_request_xsixel_resize(t, 9, 6) == ST_SIXEL_INVALID);
    CHECK(!st_vt_request_xsixel_resize(t, 4, 6));
    feed(t, "\033[=1;10;12;5;4t");
    CHECK(st_vt_xsixel_resize_state(t) == ST_VT_RESIZE_REQUESTED);
    feed(t, "\033[=1;12;12;6;4t");
    CHECK(st_vt_xsixel_resize_state(t) == ST_VT_RESIZE_REDRAW);
    feed(t, "\033[?80h\033[H\033Pq#1;2;100;0;0~\033\\");
    CHECK(st_vt_xsixel_resize_state(t) == ST_VT_RESIZE_REDRAW);
    feed(t, "\033[?80h\033[H\033Pq\"1;1;12;12#1;2;100;0;0!12~-!12~\033");
    CHECK(st_vt_xsixel_resize_state(t) == ST_VT_RESIZE_REDRAW);
    feed(t, "\\");
    CHECK(st_vt_xsixel_resize_state(t) == ST_VT_RESIZE_READY);
    uint8_t rgb[12 * 12 * 3];
    CHECK(!st_vt_render_rgb(t, rgb, 12 * 3, NULL, NULL));
    CHECK(rgb[sizeof(rgb)-3] == 255 && rgb[sizeof(rgb)-2] == 0 && rgb[sizeof(rgb)-1] == 0);
    st_vt_destroy(t);
}

static void xsixel_frame_acknowledgements(void)
{
    sink out = {0};
    st_vt *t = create(&out);
    const char *image = "\033Pq#1;2;100;0;0~\033\\";
    feed(t, image);
    feed(t, "\033[=1n");
    expect(&out, "");

    st_vt_enable_xsixel_frame_acks(t);
    feed(t, "\033Pq~\030\033[=2n");
    expect(&out, "");
    feed(t, image);
    feed(t, "\033[=0n\033[=1;2n\033[=1000000n\033[=");
    expect(&out, "");
    feed(t, "3n\033[=3n");
    expect(&out, "\033[=3n");
    st_vt_destroy(t);
}

static void xsixel_sixel_plus(void)
{
    sink out = {0};
    st_sixel_config config = {2, 3, 1, 1, 256, 24, 24, 1024 * 1024};
    st_vt *t = st_vt_create(&config, emit, &out);
    CHECK(t);
    pointer_capture cursor = {0};
    CHECK(!st_vt_set_pointer_handler(t, capture_pointer, &cursor));
    st_vt_enable_rgb24(t, 192);
    st_vt_enable_xsixel_resize(t);
    st_vt_enable_xsixel_frame_acks(t);
    feed(t, "\033[=1s");
    expect(&out, "");

    st_vt_enable_sixel_plus(t);
    feed(t, "\033[=2s\033[=1");
    expect(&out, "");
    feed(t, "s");
    expect(&out, "\033[=1;29;192s"); /* Scroll copies were disabled by the client. */
    const char *rgb = "\033P=1;0;0;3;2;26reJxjYGRiZmFlY+fg5OLm4eXjFxAEAAPbAJo\033\\";
    feed(t, "\033[=1;31s"); /* The server cannot select an unoffered feature. */
    feed(t, rgb);
    CHECK(!st_vt_rgb24_pixels(t));

    feed(t, "\033[=1;1s\033[=1;3;2;3;2t\033P=1;0;0;0;0p\033\\");
    CHECK(st_vt_xsixel_resize_state(t) == ST_VT_RESIZE_OFF && !cursor.calls);
    feed(t, rgb);
    CHECK(st_vt_rgb24_pixels(t) && st_vt_rgb24_pixels(t)[17] == 17);
    feed(t, "\033[=1n\033[=1w\033[=1u");
    expect(&out, "");
    st_vt_destroy(t);

    t = st_vt_create(&config, emit, &out);
    CHECK(t);
    st_vt_enable_rgb24_replay(t, 96);
    feed(t, "\033[=1s\033[=1;1s\033[=1;3;2;3;2t");
    feed(t, rgb);
    CHECK(st_vt_recorded_geometry(t) && st_vt_rgb24_pixels(t));
    CHECK(st_vt_rgb24_pixels(t)[17] == 17);
    expect(&out, "");
    st_vt_destroy(t);
}

static void xsixel_rgb24(void)
{
    sink out = {0};
    st_sixel_config config = {2, 3, 1, 1, 256, 24, 24, 1024 * 1024};
    st_vt *t = st_vt_create(&config, emit, &out);
    CHECK(t);
    const char *frame = "\033P=1;0;0;3;2;26reJxjYGRiZmFlY+fg5OLm4eXjFxAEAAPbAJo\033\\";
    const char *patch = "\033P=1;2;1;1;1;11reJz71/gBAATvAnA\033\\";
    feed(t, "\033[=1u");
    feed(t, frame);
    expect(&out, "");
    CHECK(!st_vt_rgb24_pixels(t));
    st_vt_enable_rgb24(t, 192);
    st_vt_enable_xsixel_frame_acks(t);
    st_vt_enable_sixel_plus(t);
    feed(t, "\033[=1u");
    expect(&out, "\033[=1;192u");
    feed(t, patch);  /* A patch needs a full framebuffer at the current size. */
    CHECK(!st_vt_rgb24_pixels(t));
    for (size_t i = 0; frame[i]; ++i) CHECK(!st_vt_feed(t, frame + i, 1));
    feed(t, "\033[=7n");
    expect(&out, "\033[=7n");
    unsigned char pixels[18];
    CHECK(!st_vt_render_rgb(t, pixels, 9, NULL, NULL));
    for (unsigned i = 0; i < sizeof(pixels); ++i) CHECK(pixels[i] == i);
    st_sixel_rect r;
    CHECK(st_vt_take_damage(t, &r));
    CHECK(!st_vt_feed(t, patch, strlen(patch) - 1));
    CHECK(st_vt_sixel_in_progress(t));
    CHECK(st_vt_rgb24_pixels(t)[15] == 15 && !st_vt_take_damage(t, &r));
    feed(t, "\\");
    CHECK(st_vt_take_damage(t, &r) && r.x == 2 && r.y == 1 && r.width == 1 && r.height == 1);
    CHECK(!memcmp(st_vt_rgb24_pixels(t), pixels, 15));
    CHECK(!memcmp(st_vt_rgb24_pixels(t) + 15, "\xfe\x81\xf0", 3));
    feed(t, "\033P=1;0;0;1;1;11reJz71/\030\033[=8n"); /* Cancel. */
    feed(t, "\033P=1;0;0;1;1;11reJz71/gBAATvAnB\033\\\033[=9n"); /* Invalid padding bits. */
    feed(t, "\033P=1;0;0;1;1;11reJz71/gBAATvAAA\033\\\033[=10n"); /* Invalid checksum. */
    feed(t, "\033P=1;3;1;1;1;11reJz71/gBAATvAnA\033\\\033[=11n"); /* Outside viewport. */
    expect(&out, "");
    CHECK(!st_vt_take_damage(t, &r));
    /* A valid stream of stored DEFLATE blocks exceeds stock zlib's encoder
     * bound. Other zlib implementations can also produce larger streams. */
    feed(t, "\033P=1;0;0;1;1;34reAEAAAD//wAAAP//AAAA//8AAAD//wEDAPz//oHwBO8CcA\033\\");
    CHECK(!memcmp(st_vt_rgb24_pixels(t), "\xfe\x81\xf0", 3));
    st_vt_destroy(t);
}

static void xsixel_scroll(void)
{
    const char *full = "\033P=1;0;0;3;4;44reJxjYGRiZmFlY+fg5OLm4eXjFxAUEhYRFROXkJSSlpGVk1dQVFIGAB5+Anc\033\\";
    const char *bottom = "\033P=1;0;3;3;1;17reJyzsbWzd3B0cnYBAAsNAkE\033\\";
    const char *top = "\033P=1;0;0;3;1;17reJyLio6JjYtPSEwCABBTA08\033\\";
    const char *up = "\033[=1;1;0;0;3;4;0;3;1v";
    const char *down = "\033[=1;2;0;0;3;4;1;3;0v";
    st_sixel_config config = {4, 3, 1, 1, 256, 24, 24, 1024 * 1024};
    sink out = {0};
    st_vt *t = st_vt_create(&config, emit, &out);
    CHECK(t);
    st_vt_enable_rgb24(t, 96);
    st_vt_enable_xsixel_frame_acks(t);
    st_vt_enable_xsixel_scroll(t);
    feed(t, "\033[=1u\033[=1w");
    expect(&out, "\033[=1;1w\033[=1;96u");
    feed(t, full);
    CHECK(!st_vt_rgb24_pixels(t) && st_vt_sixel_in_progress(t));
    feed(t, "\033[=1n");
    expect(&out, "\033[=1n");
    feed(t, up);
    feed(t, bottom);
    CHECK(st_vt_sixel_in_progress(t) && st_vt_rgb24_pixels(t)[0] == 0);
    feed(t, "\033[=2n");
    expect(&out, "\033[=2n");
    for (int i = 0; i < 27; ++i) CHECK(st_vt_rgb24_pixels(t)[i] == i + 9);
    CHECK(st_vt_rgb24_pixels(t)[35] == 68);
    feed(t, down);
    feed(t, top);
    feed(t, "\033[=3n");
    expect(&out, "\033[=3n");
    CHECK(st_vt_rgb24_pixels(t)[0] == 90);
    for (int i = 9; i < 36; ++i) CHECK(st_vt_rgb24_pixels(t)[i] == i);

    feed(t, up); /* Stale frame 1. */
    feed(t, bottom);
    feed(t, "\033[=4n");
    expect(&out, "\033[=4x");
    CHECK(st_vt_rgb24_pixels(t)[0] == 90 && st_vt_rgb24_pixels(t)[35] == 35);
    feed(t, top); /* Partial RGB cannot restore a bad reference. */
    feed(t, "\033[=5n");
    expect(&out, "\033[=5x");
    feed(t, full);
    feed(t, "\033[=6n");
    expect(&out, "\033[=6n");
    CHECK(st_vt_rgb24_pixels(t)[0] == 0);
    feed(t, "\033[=1;6;0;0;3;4;1;4;0v");
    feed(t, top);
    feed(t, "\033[=7n");
    expect(&out, "\033[=7x");
    CHECK(st_vt_rgb24_pixels(t)[0] == 0);
    CHECK(!st_vt_resize(t, 4, 3, 1, 1));
    feed(t, up);
    feed(t, bottom);
    feed(t, "\033[=8n");
    expect(&out, "\033[=8x");
    CHECK(!st_vt_rgb24_pixels(t));

    feed(t, full);
    feed(t, "\033[=9n");
    expect(&out, "\033[=9n");
    feed(t, "\033[=1;9;0;0;3;4;0;3;1v");
    feed(t, bottom);
    CHECK(st_vt_sixel_in_progress(t));
    feed(t, "\033Pq#1;2;100;0;0~\033\\");
    CHECK(!st_vt_rgb24_pixels(t) && !st_vt_sixel_in_progress(t));
    unsigned char sixel[36];
    CHECK(!st_vt_render_rgb(t, sixel, 9, NULL, NULL));
    CHECK(sixel[0] == 255 && !sixel[1] && !sixel[2]);
    feed(t, "\033[=10n");
    expect(&out, "\033[=10n");
    feed(t, top);
    feed(t, "\033[=11n");
    expect(&out, "\033[=11x");
    CHECK(!st_vt_rgb24_pixels(t));
    feed(t, full);
    feed(t, "\033[=12n");
    expect(&out, "\033[=12n");
    feed(t, "\033[=1;12;0;0;3;4;0;3;1v");
    feed(t, bottom);
    feed(t, "\033[=13n");
    expect(&out, "\033[=13n");
    CHECK(st_vt_rgb24_pixels(t)[0] == 9 && st_vt_rgb24_pixels(t)[35] == 68);
    st_vt_destroy(t);

    t = st_vt_create(&config, emit, &out);
    CHECK(t);
    st_vt_enable_rgb24_replay(t, 96);
    feed(t, "\033[=1u\033[=1w");
    expect(&out, "\033[=1;96u");
    feed(t, up);
    feed(t, bottom);
    feed(t, "\033[=9n");
    CHECK(!st_vt_rgb24_pixels(t)); /* Replay may start mid-reference. */
    feed(t, full);
    feed(t, "\033[=1n");
    feed(t, up);
    feed(t, bottom);
    feed(t, "\033[=2n");
    CHECK(st_vt_rgb24_pixels(t)[0] == 9 && st_vt_rgb24_pixels(t)[35] == 68);
    expect(&out, "");
    st_vt_destroy(t);
}

int main(void)
{
    xsixel_sixel_plus();
    xsixel_rgb24();
    xsixel_scroll();
    pointer_packets();
    xsixel_resize_packets();
    xsixel_frame_acknowledgements();
    sink out={0};st_vt *t=create(&out);
    feed(t,"12345678");CHECK(state(t).wrap_pending);CHECK(state(t).row==0);
    feed(t,"X");CHECK(state(t).row==1);CHECK(cp(t,1,0)=='X');
    feed(t,"\rA\nB");CHECK(cp(t,1,0)=='A');CHECK(cp(t,2,1)=='B');
    feed(t,"\033[1;1H\033[31;44;1;4;7mZ\0337\033[0m\033[4;8H\0338Q");
    CHECK(cp(t,0,0)=='Z');CHECK(cp(t,0,1)=='Q');CHECK(st_vt_cell_at(t,0,1)->foreground==0xcd0000);
    CHECK(st_vt_cell_at(t,0,1)->attributes==7);
    feed(t,"\033[0m\033[2J\033[Hcaf\xc3\xa9\xe7\x95\x8c" "e\xcc\x81");
    CHECK(cp(t,0,3)==0xe9);CHECK(cp(t,0,4)==0x754c);CHECK(st_vt_cell_at(t,0,4)->width==2);
    CHECK(st_vt_cell_at(t,0,5)->width==0);CHECK(st_vt_cell_at(t,0,6)->combining[0]==0x301);
    feed(t,"\033[1;6HX");CHECK(cp(t,0,4)==' ');CHECK(cp(t,0,5)=='X');
    feed(t,"\033[2J\033[H\xf0\x80\x80\x80" "A\xc2" "B");CHECK(cp(t,0,0)==0xfffd);CHECK(cp(t,0,1)=='A');CHECK(cp(t,0,2)==0xfffd);CHECK(cp(t,0,3)=='B');
    feed(t,"\033[2J\033[Hmain\033[?1049hALT\033[?1049l!");CHECK(cp(t,0,0)=='m');CHECK(cp(t,0,4)=='!');CHECK(!state(t).alternate);
    feed(t,"\033[?1049h");CHECK(cp(t,0,0)==' ');feed(t,"\033[?1049l");
    feed(t,"\033[?80s\033[?80h\033[?80$p\033[?80r\033[?80$p\033[?999$p\033[c\033[14t\033[16t\033[6n");
    expect(&out,"\033[?80;1$y\033[?80;2$y\033[?999;0$y\033[?63;4c\033[4;52;48t\033[6;13;6t\033[1;6R");
    feed(t,"\033[?1000h\033[?1002h\033[?1015h\033[?1006h");
    CHECK(state(t).mouse_tracking==1002);CHECK(state(t).mouse_encoding==1006);
    CHECK(st_vt_mouse(t,ST_VT_PRESS,0,0,30,39));CHECK(st_vt_mouse(t,ST_VT_RELEASE,0,0,30,39));
    CHECK(!st_vt_mouse(t,ST_VT_MOTION,3,0,31,40));CHECK(st_vt_mouse(t,ST_VT_MOTION,0,ST_VT_CTRL,36,40));
    CHECK(!st_vt_mouse(t,ST_VT_MOTION,0,ST_VT_CTRL,37,41));
    expect(&out,"\033[<0;6;4M\033[<0;6;4m\033[<48;7;4M");
    feed(t,"\033[?1003h\033[?1016h");CHECK(st_vt_mouse(t,ST_VT_MOTION,3,0,1,1));CHECK(st_vt_mouse(t,ST_VT_MOTION,3,0,2,2));
    CHECK(st_vt_mouse(t,ST_VT_WHEEL_UP,3,ST_VT_SHIFT,47,51));CHECK(!st_vt_mouse(t,ST_VT_PRESS,0,0,48,0));
    expect(&out,"\033[<35;2;2M\033[<35;3;3M\033[<68;48;52M");
    feed(t,"\033[?1016l\033[?1003l");CHECK(!st_vt_mouse(t,ST_VT_PRESS,0,0,0,0));
    st_vt_text_input(t,"\xc3\xa9",2);st_vt_key(t,ST_VT_UP);feed(t,"\033[?1h");st_vt_key(t,ST_VT_LEFT);st_vt_key(t,ST_VT_ENTER);
    expect(&out,"\xc3\xa9\033[A\033OD\r");
    feed(t,"\033[2J\033[H\033]0;hidden\007\033P1$pignored\033\\\033_hidden\033\\\033^hidden\033\\OK");
    CHECK(cp(t,0,0)=='O');CHECK(cp(t,0,1)=='K');CHECK(cp(t,0,2)==' ');
    feed(t,"\033Pq#1;2;100;0;0!8~\030\033\\\033Pq#2;2;0;0;100!3~\033\\");
    unsigned char rgb[48*52*3];CHECK(st_vt_render_rgb(t,rgb,48*3,NULL,NULL)==0);
    feed(t,"\033[2J\033[H\033[2;4r\033[4;1HX\nY");CHECK(cp(t,2,0)=='X');CHECK(cp(t,3,1)=='Y');
    CHECK(state(t).scrolled>0);feed(t,"\033[?6h\033[1;1H\033[6n");expect(&out,"\033[1;1R");
    feed(t,"\033[?6l\033[r\033[2J\033[H\033[?80h\033Pq#1;2;100;0;0!8~\033\\");
    CHECK(state(t).row==0);CHECK(st_vt_render_rgb(t,rgb,48*3,NULL,NULL)==0);CHECK(rgb[0]==255&&rgb[1]==0);
    feed(t," ");CHECK(st_vt_render_rgb(t,rgb,48*3,NULL,NULL)==0);CHECK(rgb[0]==0);CHECK(rgb[6*3]==255);
    st_sixel_rect r;CHECK(st_vt_take_damage(t,&r));CHECK(!st_vt_take_damage(t,&r));
    feed(t,"\033[1;2H\033P0;1q#2;2;0;0;100@\033\\");CHECK(st_vt_take_damage(t,&r));CHECK(r.x>=0&&r.width<=48);
    /* Every split yields identical cells, cursor and replies, including UTF-8,
     * ESC/ST boundaries, cancellation, unsupported strings and overflowing CSI. */
    const char *stream="\033[c\033[2J\033[H\xc3\xa9\0337\033[2;2H\033Pq#1;2;100;0;0~\033\\\0338Z\033]ignored\007\033[999999999999999999999999A\033[6n";
    for(size_t split=0;split<=strlen(stream);++split) {
        sink a={0},b={0};st_vt *x=create(&a),*y=create(&b);
        feed(x,stream);CHECK(!st_vt_feed(y,stream,split));CHECK(!st_vt_feed(y,stream+split,strlen(stream)-split));
        CHECK(a.length==b.length&&!memcmp(a.bytes,b.bytes,a.length));
        st_vt_state sx=state(x),sy=state(y);CHECK(sx.row==sy.row&&sx.column==sy.column);
        for(int row=0;row<4;++row)for(int col=0;col<8;++col)CHECK(!memcmp(st_vt_cell_at(x,row,col),st_vt_cell_at(y,row,col),sizeof(st_vt_cell)));
        unsigned char xr[48*52*3],yr[48*52*3];
        CHECK(!st_vt_render_rgb(x,xr,48*3,NULL,NULL));CHECK(!st_vt_render_rgb(y,yr,48*3,NULL,NULL));
        CHECK(!memcmp(xr,yr,sizeof(xr)));
        st_vt_destroy(x);st_vt_destroy(y);
    }
    feed(t,"\033[2J\033[H\033[?25l");st_vt_take_damage(t,&r);
    feed(t,"\033Pq#1;2;100;0;0@\033\\");CHECK(st_vt_take_damage(t,&r));
    CHECK(r.x==0&&r.y==0&&r.width==1&&r.height==1);
    const char *oversized="\033Pq\"1;1;4097;1~";
    CHECK(st_vt_feed(t,oversized,strlen(oversized))==ST_SIXEL_LIMIT);
    feed(t,"ignored\033\\OK");CHECK(cp(t,0,0)=='O');
    /* Unsupported strings have constant parser storage, including huge input. */
    feed(t,"\033]title;");char junk[4096];memset(junk,'x',sizeof(junk));
    for(int i=0;i<32;++i)CHECK(!st_vt_feed(t,junk,sizeof(junk)));
    feed(t,"\007Z");CHECK(cp(t,0,2)=='Z');
    feed(t,"\033[2J\033[Hsaved\0337\033[?1049hALT");
    CHECK(!st_vt_resize(t,6,10,7,19));CHECK(state(t).alternate);CHECK(cp(t,0,0)=='A');
    feed(t,"\033[?1049l");CHECK(cp(t,0,0)=='s');CHECK(state(t).column==5);
    CHECK(!st_vt_resize(t,2,2,7,19));CHECK(state(t).column==1);CHECK(cp(t,0,1)=='a');
    CHECK(st_vt_resize(t,0,2,7,19)==ST_SIXEL_INVALID);CHECK(cp(t,0,0)=='s');
    feed(t,"\033[14t\033[16t");expect(&out,"\033[4;38;14t\033[6;19;7t");
    CHECK(st_vt_take_damage(t,&r));CHECK(r.width==14&&r.height==38);
    st_vt_destroy(t);printf("vt unit: %u checks passed, 0 failed, 0 skipped\n",checks);return 0;
}
