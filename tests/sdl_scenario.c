/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/* Exercises the production SDL frontend. */
#include "sdl/frontend.h"
#include <SDL3_ttf/SDL_ttf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {unsigned char data[16384];size_t size;} sink;
static void emit(void *u,const void *p,size_t n){sink *s=u;if(n>sizeof(s->data)-s->size)exit(3);memcpy(s->data+s->size,p,n);s->size+=n;}
static void require(bool ok){if(!ok){fprintf(stderr,"SDL scenario: %s\n",SDL_GetError());exit(3);}}
static void feed(st_window *w,const char *s){require(!st_window_feed(w,s,strlen(s)));}
static void pump(st_window *w){SDL_Event e;while(SDL_PollEvent(&e))require(st_window_event(w,&e));}
static void event(st_window *w,SDL_Event *e){require(SDL_PushEvent(e));pump(w);}
static void marker(const char *prefix,const char *suffix){char path[4096];snprintf(path,sizeof(path),"%s%s",prefix,suffix);FILE *f=fopen(path,"w");require(f!=NULL);require(!fclose(f));}
static void paused_io(st_window *w,sink *out,const char *prefix,bool append)
{
    st_window_stats before,after;st_window_stats_get(w,&before);require(before.presentation_suspended);
    st_vt_state cursor;st_vt_get_state(st_window_terminal(w),&cursor);size_t start=out->size;
    feed(w,"\033[");feed(w,"6n");
    SDL_Event e={0};e.type=SDL_EVENT_TEXT_INPUT;e.text.text="tiny";event(w,&e);
    SDL_zero(e);e.type=SDL_EVENT_KEY_DOWN;e.key.key=SDLK_RETURN;event(w,&e);
    require(st_window_present(w));st_window_stats_get(w,&after);require(after.presents==before.presents&&after.upload_pixels==before.upload_pixels);
    char expected[80];int n=snprintf(expected,sizeof(expected),"\033[%d;%dRtiny\r",cursor.row+1,cursor.column+1);
    require(n>0&&out->size-start==(size_t)n&&!memcmp(out->data+start,expected,(size_t)n));
    char path[4096];snprintf(path,sizeof(path),"%s.suspended-input.bin",prefix);FILE *f=fopen(path,append?"ab":"wb");require(f!=NULL);
    require(fwrite(out->data+start,1,out->size-start,f)==out->size-start);require(!fclose(f));out->size=start;
}
static void stats(FILE *f,const char *key,st_window *w){st_window_stats s;st_window_stats_get(w,&s);
    fprintf(f,"\"%s\":{\"drawable\":[%d,%d],\"window\":[%d,%d],\"grid\":[%d,%d],\"cell\":[%d,%d],\"origin\":[%d,%d],\"suspended\":%d,\"scale\":%.3f,\"density\":%.3f,\"uploads\":%llu,\"presents\":%llu,\"recreations\":%llu,\"host_bytes\":%llu,\"sixel_bytes\":%llu,\"pitch\":%d,\"last_upload\":[%d,%d,%d,%d]},\n",
    key,s.width,s.height,s.window_width,s.window_height,s.rows,s.columns,s.cell_width,s.cell_height,s.origin_x,s.origin_y,s.presentation_suspended,
    (double)s.display_scale,(double)s.pixel_density,(unsigned long long)s.upload_pixels,(unsigned long long)s.presents,
    (unsigned long long)s.texture_recreations,(unsigned long long)s.host_bytes,
    (unsigned long long)st_vt_sixel_bytes(st_window_terminal(w)),s.last_pitch,s.last_upload.x,s.last_upload.y,s.last_upload.w,s.last_upload.h);
}
static void xsixel_native_cursor(st_window *w)
{
    SDL_Window *native = st_window_native(w);
    require(SDL_RaiseWindow(native));
    SDL_WarpMouseInWindow(native, 120, 120);
    Uint64 deadline = SDL_GetTicks() + 2000;
    do {
        pump(w);
        if (SDL_GetMouseFocus() == native) break;
        if (SDL_GetTicks() >= deadline) require(SDL_SetError("X cursor test window did not receive mouse focus"));
        SDL_Delay(5);
    } while (true);

    SDL_Cursor *arrow = SDL_GetDefaultCursor();
    require(arrow != NULL);
    feed(w, "\033[?1003h\033P=1;2;2;1;1pffff00000000000000000000ffffffff\033\\");
    require(st_window_present(w));
    require(SDL_CursorVisible() && SDL_GetCursor() != arrow);
    feed(w, "\033P=1;0;0;0;0p\033\\");
    require(st_window_present(w));
    require(!SDL_CursorVisible());
    feed(w, "\033[?1003l");
    require(st_window_present(w));
    require(SDL_CursorVisible() && SDL_GetCursor() == arrow);
    puts("Native SDL installed the X11 cursor shape and restored the default");
}

static void xsixel_resize(st_window *w)
{
    SDL_Window *native = st_window_native(w);
    st_window_stats before, waiting;
    st_window_stats_get(w, &before);
    char sequence[128];
    snprintf(sequence, sizeof(sequence), "\033[=1;%d;%d;%d;%dt", before.width, before.height,
             before.columns, before.rows);
    feed(w, sequence);

    require(SDL_SetWindowSize(native, before.window_width + 40, before.window_height + 25));
    require(SDL_SyncWindow(native));
    pump(w);
    require(st_window_pty_size(w).width == before.width);
    require(SDL_SetWindowSize(native, before.window_width + 90, before.window_height + 50));
    require(SDL_SyncWindow(native));
    pump(w);
    require(st_window_pty_size(w).width == before.width);
    Uint64 deadline = SDL_GetTicks() + 2000;
    st_window_size size;
    do {
        pump(w);
        size = st_window_pty_size(w);
        if (size.width != before.width) break;
        if (SDL_GetTicks() >= deadline) require(SDL_SetError("Settled Xsixel size was not requested"));
        SDL_Delay(5);
    } while (true);

    snprintf(sequence, sizeof(sequence), "\033[=1;%d;%d;%d;%dt\033[?80h\033[H\033Pq\"1;1;%d;%d#1;2;100;0;0",
             size.width, size.height, size.columns, size.rows, size.width, size.height);
    feed(w, sequence);
    snprintf(sequence, sizeof(sequence), "!%d~-", size.width);
    for (int y = 0; y + 6 < size.height; y += 6) feed(w, sequence);
    snprintf(sequence, sizeof(sequence), "!%d~", size.width);
    feed(w, sequence);
    require(st_window_present(w));
    st_window_stats_get(w, &waiting);
    require(waiting.width == before.width && waiting.height == before.height &&
            waiting.upload_pixels == before.upload_pixels);
    feed(w, "\033\\");
    require(st_window_present(w));
    st_window_stats_get(w, &waiting);
    require(waiting.width == size.width && waiting.height == size.height &&
            waiting.last_upload.w == size.width && waiting.last_upload.h == size.height);
    puts("SDL kept the old canvas until the settled size arrived with a complete frame");
}

static int xsixel_patch(const char *font)
{
    require(SDL_Init(SDL_INIT_VIDEO));
    require(TTF_Init());
    st_window *w = st_window_create(800, 600, font, NULL, NULL, true);
    require(w != NULL);
    pump(w);
    feed(w, "\033[?25l\033[?80h\033[H\033Pq\"1;1;24;12#2;2;0;100;0!24~-!24~\033\\");
    require(st_window_present(w));
    st_window_stats before, after;
    st_window_stats_get(w, &before);

    /* A positioned update can span multiple SSH reads, even within its terminator. */
    feed(w, "\033[?80l\033[1;1H\033Pq\"1;1;24;12#1;2;100;0;0!24~-");
    require(st_window_present(w));
    st_window_stats_get(w, &after);
    if (after.upload_pixels != before.upload_pixels)
        require(SDL_SetError("Incomplete Xsixel patch was presented"));
    SDL_Event expose = {.type = SDL_EVENT_WINDOW_EXPOSED};
    event(w, &expose);
    require(st_window_present(w));
    st_window_stats_get(w, &after);
    require(after.presents == before.presents + 1 && after.upload_pixels == before.upload_pixels);
    feed(w, "!24~\033");
    require(st_window_present(w));
    st_window_stats_get(w, &after);
    require(after.upload_pixels == before.upload_pixels);
    feed(w, "\\");
    require(st_window_present(w));
    st_window_stats_get(w, &after);
    require(after.upload_pixels - before.upload_pixels == 24 * 12);
    if (strcmp(SDL_GetCurrentVideoDriver(), "dummy"))
        xsixel_native_cursor(w);
    xsixel_resize(w);
    st_window_destroy(w);
    TTF_Quit();
    SDL_Quit();
    return 0;
}

int main(int argc,char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--xsixel-patch")) return xsixel_patch(argv[2]);
    if(argc!=8){fprintf(stderr,"HOST PREFIX WIDTH HEIGHT DELAY SCENARIO FONT\n");return 2;}
    const char *prefix=argv[2];int width=atoi(argv[3]),height=atoi(argv[4]),delayed=atoi(argv[5]);
    require(SDL_Init(SDL_INIT_VIDEO));require(TTF_Init());sink out={0};
    st_window *w=st_window_create(width,height,argv[7],emit,&out,false);require(w!=NULL);
    SDL_Delay(50);pump(w);require(st_window_present(w));
    char name[4096];snprintf(name,sizeof(name),"%s.json",prefix);FILE *meta=fopen(name,"w");require(meta!=NULL);fputs("{\n",meta);stats(meta,"initial",w);
    if(!strcmp(argv[6],"patches")){
        st_window_stats s;st_window_stats_get(w,&s);int gw=s.columns*s.cell_width,gh=s.rows*s.cell_height;
        char command[256];feed(w,"\033[?25l\033[?80h\033[H\033Pq");
        snprintf(command,sizeof(command),"\"1;1;%d;%d#1;2;100;0;0#2;2;0;0;100",gw,gh);feed(w,command);
        for(int row=0;row<gh;row+=6){snprintf(command,sizeof(command),"#1!%d~#2!%d~-",gw/2,gw-gw/2);feed(w,command);}
        feed(w,"\033\\\033[c\033[14t\033[16t");require(st_window_present(w));stats(meta,"full_frame",w);
        feed(w,"\033[?80l");
        for(int i=0;i<100;++i){
            int row=2+i%10,col=2+(i*7)%(s.columns-5);
            snprintf(command,sizeof(command),"\033[%d;%dH\033P0;1q\"1;1;8;6#3;2;%d;100;0#3!8~\033\\",row,col,i%2?100:0);
            feed(w,command);if(!delayed)require(st_window_present(w));
        }
        require(st_window_present(w));stats(meta,"patches",w);
    }else{
        FILE *host=fopen(argv[1],"rb");require(host!=NULL);unsigned char bytes[4096];size_t n;
        while((n=fread(bytes,1,sizeof(bytes),host))){require(!st_window_feed(w,bytes,n));if(!delayed)require(st_window_present(w));}
        require(!ferror(host));fclose(host);require(st_window_present(w));stats(meta,"replayed",w);
    }
    snprintf(name,sizeof(name),"%s-before.ppm",prefix);require(st_window_capture(w,name,false));
    /* Expose redraws the retained texture without an unnecessary CPU upload. */
    SDL_Event e={0};e.type=SDL_EVENT_WINDOW_EXPOSED;event(w,&e);require(st_window_present(w));stats(meta,"expose",w);
    SDL_zero(e);e.type=SDL_EVENT_RENDER_TARGETS_RESET;event(w,&e);require(st_window_present(w));stats(meta,"recreate",w);
    st_window_stats original;st_window_stats_get(w,&original);
    require(SDL_SetWindowSize(st_window_native(w),width+40,height+30));
    Uint64 deadline=SDL_GetTicks()+2000;
    for(;;){pump(w);st_window_stats s;st_window_stats_get(w,&s);if(s.width==width+40&&s.height==height+30)break;require(SDL_GetTicks()<deadline);SDL_Delay(5);}
    require(st_window_present(w));stats(meta,"resize",w);
    require(SDL_SetWindowSize(st_window_native(w),width,height));deadline=SDL_GetTicks()+2000;
    for(;;){pump(w);st_window_stats s;st_window_stats_get(w,&s);if(s.width==width&&s.height==height)break;require(SDL_GetTicks()<deadline);SDL_Delay(5);}
    require(st_window_present(w));stats(meta,"restored",w);
    SDL_zero(e);e.type=SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED;event(w,&e);require(st_window_present(w));stats(meta,"remeasured",w);
    st_vt_state pause_cursor;st_vt_get_state(st_window_terminal(w),&pause_cursor);
    fprintf(meta,"\"pause_cursor\":[%d,%d],\n",pause_cursor.row,pause_cursor.column);
    marker(prefix,".tiny-ready");deadline=SDL_GetTicks()+3000;
    for(;;){pump(w);st_window_stats s;st_window_stats_get(w,&s);if(s.presentation_suspended)break;require(SDL_GetTicks()<deadline);SDL_Delay(5);}
    if(!strcmp(argv[6],"text")){
        char update[80];snprintf(update,sizeof(update),"\0337\033[%d;%dHV\0338",original.rows,original.columns);feed(w,update);
    }
    paused_io(w,&out,prefix,false);stats(meta,"paused_native",w);marker(prefix,".tiny-observed");deadline=SDL_GetTicks()+3000;
    for(;;){pump(w);st_window_stats s;st_window_stats_get(w,&s);if(!s.presentation_suspended&&s.width==width&&s.height==height)break;require(SDL_GetTicks()<deadline);SDL_Delay(5);}
    require(st_window_present(w));stats(meta,"resumed_native",w);
    SDL_zero(e);e.type=SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;e.window.data1=0;e.window.data2=0;event(w,&e);
    paused_io(w,&out,prefix,true);stats(meta,"paused_zero",w);
    SDL_zero(e);e.type=SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;e.window.data1=width;e.window.data2=height;event(w,&e);require(st_window_present(w));stats(meta,"resumed_zero",w);
    SDL_zero(e);e.type=SDL_EVENT_WINDOW_MINIMIZED;event(w,&e);paused_io(w,&out,prefix,true);stats(meta,"paused_minimized",w);
    SDL_zero(e);e.type=SDL_EVENT_WINDOW_RESTORED;event(w,&e);require(st_window_present(w));stats(meta,"resumed_minimized",w);
    st_vt_state resumed_cursor;st_vt_get_state(st_window_terminal(w),&resumed_cursor);
    require(resumed_cursor.row==pause_cursor.row&&resumed_cursor.column==pause_cursor.column&&resumed_cursor.wrap_pending==pause_cursor.wrap_pending);
    feed(w,"\033[?25h");require(st_window_present(w));stats(meta,"blink_start",w);
    st_window_blink(w);require(st_window_present(w));st_window_blink(w);require(st_window_present(w));stats(meta,"blink_end",w);
    feed(w,"\033[?25l");require(st_window_present(w));
    /* All injected SDL input traverses the production event conversion path.
     * Printable KEY_DOWN must not duplicate the TEXT_INPUT commit. */
    snprintf(name,sizeof(name),"%s.reply.bin",prefix);FILE *replies=fopen(name,"wb");require(replies!=NULL);
    require(fwrite(out.data,1,out.size,replies)==out.size);require(!fclose(replies));out.size=0;
    SDL_zero(e);e.type=SDL_EVENT_KEY_DOWN;e.key.key=SDLK_E;event(w,&e);
    SDL_zero(e);e.type=SDL_EVENT_TEXT_INPUT;e.text.text="\xc3\xa9";event(w,&e);
    SDL_zero(e);e.type=SDL_EVENT_KEY_DOWN;e.key.key=SDLK_UP;event(w,&e);
    feed(w,"\033[?1003h\033[?1016h");SDL_SetModState(SDL_KMOD_NONE);
    for(int i=0;i<3;++i){SDL_zero(e);e.type=SDL_EVENT_MOUSE_MOTION;e.motion.x=(float)(original.origin_x+10+i);e.motion.y=(float)(original.origin_y+10+i);event(w,&e);}
    SDL_zero(e);e.type=SDL_EVENT_MOUSE_BUTTON_DOWN;e.button.button=SDL_BUTTON_LEFT;e.button.x=(float)(original.origin_x+20);e.button.y=(float)(original.origin_y+20);event(w,&e);
    SDL_zero(e);e.type=SDL_EVENT_MOUSE_MOTION;e.motion.state=SDL_BUTTON_LMASK;e.motion.x=(float)(original.origin_x+21);e.motion.y=(float)(original.origin_y+21);event(w,&e);
    SDL_zero(e);e.type=SDL_EVENT_MOUSE_BUTTON_UP;e.button.button=SDL_BUTTON_LEFT;e.button.x=(float)(original.origin_x+22);e.button.y=(float)(original.origin_y+22);event(w,&e);
    for(int i=0;i<4;++i){SDL_zero(e);e.type=SDL_EVENT_MOUSE_WHEEL;e.wheel.y=.25f;e.wheel.mouse_x=(float)(original.origin_x+23);e.wheel.mouse_y=(float)(original.origin_y+23);event(w,&e);}
    feed(w,"\033[?1002h\033[?1006h");
    SDL_zero(e);e.type=SDL_EVENT_MOUSE_BUTTON_DOWN;e.button.button=SDL_BUTTON_LEFT;e.button.x=(float)(original.origin_x+30);e.button.y=(float)(original.origin_y+65);event(w,&e);
    e.type=SDL_EVENT_MOUSE_BUTTON_UP;event(w,&e);
    snprintf(name,sizeof(name),"%s.input.bin",prefix);FILE *input=fopen(name,"wb");require(input!=NULL);require(fwrite(out.data,1,out.size,input)==out.size);require(!fclose(input));
    feed(w,"\033[?1002l\033[?1006l");require(st_window_present(w));
    st_vt_state state;st_vt_get_state(st_window_terminal(w),&state);
    fprintf(meta,"\"suspended_text_update\":%u,\n",st_vt_cell_at(st_window_terminal(w),original.rows-1,original.columns-1)->codepoint);
    fputs("\"first_row\":[",meta);for(int col=0;col<original.columns;++col)fprintf(meta,"%s%u",col?",":"",st_vt_cell_at(st_window_terminal(w),0,col)->codepoint);fputs("],\n",meta);
    fprintf(meta,"\"cursor\":[%d,%d],\"alternate\":%d,\"video_driver\":\"%s\",\"renderer\":\"%s\",\"input_bytes\":%zu,\"remaining_events\":%d}\n",
        state.row,state.column,state.alternate,SDL_GetCurrentVideoDriver(),SDL_GetRendererName(SDL_GetRenderer(st_window_native(w))),out.size,SDL_HasEvents(SDL_EVENT_FIRST,SDL_EVENT_LAST)?1:0);
    require(!fclose(meta));
    snprintf(name,sizeof(name),"%s.ppm",prefix);require(st_window_capture(w,name,false));
    snprintf(name,sizeof(name),"%s-render.ppm",prefix);require(st_window_capture(w,name,true));
    snprintf(name,sizeof(name),"%s.ready",prefix);FILE *ready=fopen(name,"w");require(ready!=NULL);fclose(ready);
    /* External XGetImage capture/controller releases this owned process. */
    snprintf(name,sizeof(name),"%s.release",prefix);deadline=SDL_GetTicks()+15000;
    for(;;){FILE *release=fopen(name,"r");if(release){fclose(release);break;}require(SDL_GetTicks()<deadline);SDL_Delay(10);}
    st_window_destroy(w);TTF_Quit();SDL_Quit();puts("SDL scenario passed");return 0;
}
