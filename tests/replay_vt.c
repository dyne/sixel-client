/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/* Test driver for the reusable product host. */
#include "vt/vt.h"
#include <stdio.h>
#include <stdlib.h>

static void output(void *u, const void *p, size_t n) { if (fwrite(p, 1, n, u) != n) exit(3); }
int main(int argc, char **argv)
{
    if (argc != 8) { fprintf(stderr, "HOST OUT_PREFIX REGISTERS CHUNK PREFIX_BYTES INPUT_ACTION QUERY\n"); return 2; }
    st_sixel_config cfg = {20,50,6,13,(unsigned)strtoul(argv[3],NULL,10),0,0,0};
    char name[4096];
    if (snprintf(name,sizeof(name),"%s.reply",argv[2]) >= (int)sizeof(name)) return 2;
    FILE *replies = fopen(name,"wb"), *input = fopen(argv[1],"rb");
    if (!replies || !input) return 2;
    st_vt *t = st_vt_create(&cfg,output,replies);
    if (!t) return 2;
    long limit = strtol(argv[5],NULL,10); size_t offset=0, chunk=strtoul(argv[4],NULL,10);
    unsigned char buf[4096];
    for (;;) {
        size_t n = chunk == 0 ? sizeof(buf) : chunk == 7 ? 1+offset%23 : chunk;
        if (n > sizeof(buf)) return 2;
        if (limit >= 0 && n > (size_t)limit-offset) n=(size_t)limit-offset;
        if (!n) break;
        n=fread(buf,1,n,input); if (!n) break;
        if (st_vt_feed(t,buf,n)) return 3;
        offset+=n;
    }
    if (ferror(input)) return 2;
    fclose(input);
    int action=atoi(argv[6]);
    if (action == 1) { st_vt_mouse(t,ST_VT_PRESS,0,0,30,65); st_vt_mouse(t,ST_VT_RELEASE,0,0,30,65); }
    if (action == 2) st_vt_text_input(t,"q",1);
    if (atoi(argv[7])) st_vt_feed(t,"\033[6n",4);
    if (fclose(replies)) return 2;
    snprintf(name,sizeof(name),"%s.json",argv[2]); FILE *meta=fopen(name,"w"); if(!meta)return 2;
    st_vt_state s; st_vt_get_state(t,&s); st_sixel_rect r; st_vt_take_damage(t,&r);
    fprintf(meta,"{\"row\":%d,\"column\":%d,\"alternate\":%d,\"scrolled\":%d,\"mouse_tracking\":%d,\"mouse_encoding\":%d,\"decsdm\":%d,\"dirty\":[%d,%d,%d,%d],\"grid\":[",s.row,s.column,s.alternate,s.scrolled,s.mouse_tracking,s.mouse_encoding,s.decsdm,r.x,r.y,r.width,r.height);
    for(int row=0;row<20;++row) {
        fprintf(meta,"%s[",row?",":"");
        for(int col=0;col<50;++col) fprintf(meta,"%s%u",col?",":"",st_vt_cell_at(t,row,col)->codepoint);
        fputc(']',meta);
    }
    fputs("]}\n",meta); if(fclose(meta))return 2;
    unsigned char *rgb=malloc(300u*260u*3); if(!rgb)return 2;
    if(st_vt_render_rgb(t,rgb,900,NULL,NULL))return 3;
    snprintf(name,sizeof(name),"%s.ppm",argv[2]);FILE *ppm=fopen(name,"wb");if(!ppm)return 2;
    fputs("P6\n300 260\n255\n",ppm);if(fwrite(rgb,3,300u*260u,ppm)!=300u*260u||fclose(ppm))return 2;
    free(rgb);st_vt_destroy(t);return 0;
}
