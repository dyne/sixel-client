/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "ssh/session.h"
#include "vt/vt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
typedef struct {st_ssh *ssh;st_vt *vt;FILE *capture;char markers[256];size_t used,received;int shell,echo,size,resize,resize_busy,mouse,bulk,failed;} probe;
static void receive(void *user,const void *bytes,size_t length)
{
    probe *p=user;
    p->received+=length;
    if(fwrite(bytes,1,length,p->capture)!=length||st_vt_feed(p->vt,bytes,length))p->failed=1;
    /* Markers are short ASCII lines; scan independently of SSH read boundaries. */
    const unsigned char *b=bytes;
    for(size_t i=0;i<length;++i){
        if(b[i]=='\n'){
            p->markers[p->used]=0;
            if(strstr(p->markers,"SHELL"))p->shell=1;
            if(strstr(p->markers,"ECHO:shell echo"))p->echo=1;
            if(strstr(p->markers,"SIZE 46 114 800 600"))p->size=1;
            if(strstr(p->markers,"RESIZED 51 101 707 663"))p->resize=1;
            if(strstr(p->markers,"RESIZED_BUSY"))p->resize_busy=1;
            if(strstr(p->markers,"MOUSE"))p->mouse=1;
            if(strstr(p->markers,"BULK"))p->bulk=1;
            p->used=0;
        }else if(p->used<sizeof(p->markers)-1)p->markers[p->used++]=(char)b[i];
        else p->used=0;
    }
}
int main(int argc,char **argv)
{
    if(argc!=8)return 2;
    st_ssh_config cfg={argv[1],argv[2],argv[4],argv[5],atoi(argv[3]),atoi(argv[6]),{46,114,800,600},NULL};
    probe p={0};p.ssh=st_ssh_create(&cfg);if(!p.ssh)return 3;
    st_sixel_config geometry={46,114,7,13,256,2048,1024,128u*1024u*1024u};
    p.vt=st_vt_create(&geometry,st_ssh_output,p.ssh);p.capture=fopen(argv[7],"w+b");
    if(!p.vt||!p.capture)return 3;
    struct timespec began,now,pause={0,1000000};clock_gettime(CLOCK_MONOTONIC,&began);
    int rc=1,sized=0,moused=0,bulk=0,reported=0,shelled=0,resized_busy=0;size_t steps=0,boundary=0;
    while(rc>0&&!p.failed){
        rc=st_ssh_step(p.ssh,receive,&p);++steps;
        if(st_ssh_ready(p.ssh)&&!reported){
            printf("compression outbound=%s inbound=%s\n",st_ssh_compression(p.ssh,1),st_ssh_compression(p.ssh,0));reported=1;
        }
        if(p.shell&&!shelled){st_ssh_output(p.ssh,"shell echo\n",11);shelled=1;}
        if(p.size&&!sized){st_ssh_resize(p.ssh,(st_ssh_size){51,101,707,663});
            if(st_vt_resize(p.vt,51,101,7,13))p.failed=1;
            boundary=p.received;st_ssh_output(p.ssh,"RESIZE\n",7);sized=1;}
        if(p.mouse&&!moused){st_vt_mouse(p.vt,ST_VT_PRESS,0,0,24,36);moused=1;}
        if(p.bulk&&!bulk){
            unsigned char bytes[131072];for(size_t i=0;i<sizeof(bytes);++i)bytes[i]=(unsigned char)('a'+i%26);
            st_ssh_output(p.ssh,bytes,sizeof(bytes));bulk=1;
        }
        st_ssh_stats progress;st_ssh_stats_get(p.ssh,&progress);
        if(bulk&&!resized_busy&&(progress.short_writes||progress.write_would_block)){
            st_ssh_resize(p.ssh,(st_ssh_size){52,102,714,676});resized_busy=1;
        }
        clock_gettime(CLOCK_MONOTONIC,&now);
        if(now.tv_sec-began.tv_sec>15){fprintf(stderr,"probe timeout\n");rc=-1;break;}
        nanosleep(&pause,NULL);
    }
    if(rc<0)fprintf(stderr,"%s\n",st_ssh_error(p.ssh));
    int replay=0;
    if(rc==0&&sized){
        st_vt *offline=st_vt_create(&geometry,NULL,NULL);rewind(p.capture);
        unsigned char bytes[31];size_t offset=0,n;
        while(offset<boundary){n=boundary-offset;if(n>sizeof(bytes))n=sizeof(bytes);
            if(fread(bytes,1,n,p.capture)!=n||st_vt_feed(offline,bytes,n)){p.failed=1;break;}offset+=n;}
        if(st_vt_resize(offline,51,101,7,13))p.failed=1;
        while((n=fread(bytes,1,sizeof(bytes),p.capture)))if(st_vt_feed(offline,bytes,n))p.failed=1;
        size_t length=707u*663u*3u;unsigned char *a=malloc(length),*b=malloc(length);
        if(!a||!b||st_vt_render_rgb(p.vt,a,707*3,NULL,NULL)||st_vt_render_rgb(offline,b,707*3,NULL,NULL)||memcmp(a,b,length))p.failed=1;
        for(int row=0;row<51;++row)for(int col=0;col<101;++col)
            if(memcmp(st_vt_cell_at(p.vt,row,col),st_vt_cell_at(offline,row,col),sizeof(st_vt_cell)))p.failed=1;
        st_vt_state astate,bstate;st_vt_get_state(p.vt,&astate);st_vt_get_state(offline,&bstate);
        if(memcmp(&astate,&bstate,sizeof(astate)))p.failed=1;
        free(a);free(b);st_vt_destroy(offline);replay=!p.failed;
    }
    st_ssh_stats stats;st_ssh_stats_get(p.ssh,&stats);
    printf("steps=%zu geometry=%d resize=%d mouse=%d bulk=%d echo=%d\n",steps,p.size,p.resize,moused,bulk,p.echo);
    printf("offline_match=%d short_writes=%zu write_eagain=%zu resize_busy=%d\n",replay,stats.short_writes,stats.write_would_block,p.resize_busy);
    st_vt_destroy(p.vt);fclose(p.capture);st_ssh_destroy(p.ssh);
    return rc<0||p.failed?1:0;
}
