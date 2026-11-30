/* SPDX-License-Identifier: MIT */
#include "sdl/frontend.h"
#include <SDL3_ttf/SDL_ttf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void output(void *user,const void *bytes,size_t length)
{
    FILE *f=user;if(f&&fwrite(bytes,1,length,f)!=length)SDL_Log("Cannot write reply stream");
}
int main(int argc,char **argv)
{
    char installed_font[4096];
    const char *base=SDL_GetBasePath();
    if(!base||snprintf(installed_font,sizeof(installed_font),"%s../share/sixel-term/fonts/DejaVuSansMono.ttf",base)>=(int)sizeof(installed_font))return 1;
    FILE *font_probe=fopen(installed_font,"rb");
    const char *path=NULL,*font=font_probe?installed_font:SIXEL_FONT_PATH,*replies=NULL;int width=800,height=600;
    if(font_probe)fclose(font_probe);
    for(int i=1;i<argc;++i){
        if(!strcmp(argv[i],"--replay")&&i+1<argc)path=argv[++i];
        else if(!strcmp(argv[i],"--font")&&i+1<argc)font=argv[++i];
        else if(!strcmp(argv[i],"--replies")&&i+1<argc)replies=argv[++i];
        else if(!strcmp(argv[i],"--size")&&i+1<argc){if(sscanf(argv[++i],"%dx%d",&width,&height)!=2)return 2;}
        else {fprintf(stderr,"Usage: sixel-term --replay FILE [--size 800x600] [--font FILE] [--replies FILE]\n");return 2;}
    }
    if(!path||width<64||height<64||width>8192||height>8192)return 2;
    FILE *input=fopen(path,"rb"),*reply=replies?fopen(replies,"wb"):NULL;
    if(!input||(replies&&!reply)){perror("replay file");if(input)fclose(input);return 1;}
    if(!SDL_Init(SDL_INIT_VIDEO)||!TTF_Init()){fprintf(stderr,"SDL: %s\n",SDL_GetError());return 1;}
    st_window *w=st_window_create(width,height,font,output,reply);
    if(!w){fprintf(stderr,"Window: %s\n",SDL_GetError());return 1;}
    bool done=false,eof=false,failed=false;Uint64 blink=SDL_GetTicks();
    while(!done){
        SDL_Event e;while(SDL_PollEvent(&e)){
            if(e.type==SDL_EVENT_QUIT||e.type==SDL_EVENT_WINDOW_CLOSE_REQUESTED)done=true;
            else if(!st_window_event(w,&e)){failed=true;done=true;}
        }
        /* Bounded reads keep window events responsive without dropping a byte.
         * CPU parsing progresses independently of window presentation. */
        if(!eof){unsigned char bytes[4096];size_t n=fread(bytes,1,sizeof(bytes),input);
            if(n&&st_window_feed(w,bytes,n)){failed=true;done=true;}
            if(n<sizeof(bytes)){if(ferror(input)){failed=true;done=true;}eof=true;}
        }
        if(SDL_GetTicks()-blink>=500){st_window_blink(w);blink=SDL_GetTicks();}
        if(!st_window_present(w)){failed=true;done=true;}
        SDL_Delay(8);
    }
    if(failed)fprintf(stderr,"Replay: %s\n",SDL_GetError());
    st_window_destroy(w);TTF_Quit();SDL_Quit();fclose(input);if(reply&&fclose(reply))failed=true;
    return failed?1:0;
}
