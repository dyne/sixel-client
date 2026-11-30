/* SPDX-License-Identifier: MIT */
#include "sdl/frontend.h"
#include "ssh/session.h"
#include <SDL3/SDL_main.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef SIXEL_BUNDLED_X11_LOCALE
#include <unistd.h>
#endif

typedef struct {FILE *file;st_ssh *ssh;bool failed;} destination;
typedef struct {st_window *window;FILE *record;bool failed;} live_input;
static void output(void *user,const void *bytes,size_t length)
{
    destination *d=user;
    if(d->file&&(fwrite(bytes,1,length,d->file)!=length||fflush(d->file)))d->failed=true;
    if(d->ssh)st_ssh_output(d->ssh,bytes,length);
}
static void receive(void *user,const void *bytes,size_t length)
{
    live_input *input=user;
    if(input->record&&(fwrite(bytes,1,length,input->record)!=length||fflush(input->record)))input->failed=true;
    if(st_window_feed(input->window,bytes,length))input->failed=true;
}
int main(int argc,char **argv)
{
    if(argc == 2 && !strcmp(argv[1], "--version")) {
        puts("sixel-client " SIXEL_VERSION);
        return 0;
    }
    char installed_font[4096];
    const char *base=SDL_GetBasePath();
    if(!base||snprintf(installed_font,sizeof(installed_font),"%s../share/sixel-client/fonts/DejaVuSansMono.ttf",base)>=(int)sizeof(installed_font))return 1;
#ifdef SIXEL_BUNDLED_X11_LOCALE
    char locale[4096];
    int locale_length = snprintf(locale, sizeof(locale), "%s../share/sixel-client/x11-locale", base);
    if (locale_length > 0 && (size_t)locale_length < sizeof(locale) && access(locale, R_OK) == 0)
        SDL_setenv_unsafe("XLOCALEDIR", locale, 0);
#endif
    SDL_IOStream *font_probe=SDL_IOFromFile(installed_font,"rb");
    const char *path=NULL,*font=font_probe?installed_font:SIXEL_FONT_PATH,*replies=NULL,*remote=NULL,*record_path=NULL,*report_path=NULL;
    int width=800,height=600;st_ssh_config config={0};config.port=22;
    if(font_probe)SDL_CloseIO(font_probe);
    for(int i=1;i<argc;++i){
        if(!strcmp(argv[i],"--replay")&&i+1<argc)path=argv[++i];
        else if(!strcmp(argv[i],"--font")&&i+1<argc)font=argv[++i];
        else if(!strcmp(argv[i],"--replies")&&i+1<argc)replies=argv[++i];
        else if(!strcmp(argv[i],"--identity")&&i+1<argc)config.identity=argv[++i];
        else if(!strcmp(argv[i],"--known-hosts")&&i+1<argc)config.known_hosts=argv[++i];
        else if(!strcmp(argv[i],"--port")&&i+1<argc){char *end;long port=strtol(argv[++i],&end,10);if(*end||port<1||port>65535)return 2;config.port=(int)port;}
        else if(!strcmp(argv[i],"--compress"))config.compression=1;
        else if(!strcmp(argv[i],"--record-host")&&i+1<argc)record_path=argv[++i];
        else if(!strcmp(argv[i],"--session-report")&&i+1<argc)report_path=argv[++i];
        else if(!strcmp(argv[i],"--size")&&i+1<argc){if(sscanf(argv[++i],"%dx%d",&width,&height)!=2)return 2;}
        else if(argv[i][0]!='-'&&!remote)remote=argv[i];
        else {fprintf(stderr,"Usage: sixel-client --replay FILE [--replies FILE] | user@host --identity FILE --known-hosts FILE [--port N] [--compress]\nCommon: [--size 800x600] [--font FILE]\n");return 2;}
    }
    if((!path&&!remote)||(path&&remote)||(!remote&&(record_path||report_path))||width<64||height<64||width>8192||height>8192)return 2;
    char target[1024];destination dest={0};
    if(remote){
        if(strlen(remote)>=sizeof(target)||!config.identity||!config.known_hosts)return 2;
        strcpy(target,remote);char *at=strrchr(target,'@');if(!at||at==target||!at[1])return 2;
        *at=0;config.user=target;config.host=at+1;
        dest.ssh=st_ssh_create(&config);
        if(!dest.ssh||*st_ssh_error(dest.ssh)){fprintf(stderr,"SSH: %s\n",st_ssh_error(dest.ssh));st_ssh_destroy(dest.ssh);return 1;}
    }
    FILE *input=path?fopen(path,"rb"):NULL,*reply=replies?fopen(replies,"wb"):NULL;dest.file=reply;
    if((path&&!input)||(replies&&!reply)){perror("replay file");if(input)fclose(input);st_ssh_destroy(dest.ssh);return 1;}
    if(!SDL_Init(SDL_INIT_VIDEO)||!TTF_Init()){
        fprintf(stderr,"SDL: %s\n",SDL_GetError());st_ssh_destroy(dest.ssh);
        if(input)fclose(input);if(reply)fclose(reply);TTF_Quit();SDL_Quit();return 1;
    }
    st_window *w=st_window_create(width,height,font,output,&dest);
    if(!w){fprintf(stderr,"Window: %s\n",SDL_GetError());st_ssh_destroy(dest.ssh);
        if(input)fclose(input);if(reply)fclose(reply);TTF_Quit();SDL_Quit();return 1;}
    FILE *record=record_path?fopen(record_path,"wb"):NULL;
    if(record_path&&!record){perror("host recording");st_ssh_destroy(dest.ssh);st_window_destroy(w);TTF_Quit();SDL_Quit();return 1;}
    live_input live={w,record,false};
    bool done=false,eof=false,failed=false;Uint64 blink=SDL_GetTicks();
    while(!done){
        SDL_Event e;while(SDL_PollEvent(&e)){
            if(e.type==SDL_EVENT_QUIT||e.type==SDL_EVENT_WINDOW_CLOSE_REQUESTED)done=true;
            else if(!st_window_event(w,&e)){failed=true;done=true;}
        }
        if(done)break;
        /* Bounded reads keep window events responsive without dropping a byte.
         * CPU parsing progresses independently of window presentation. */
        if(dest.ssh){
            st_window_stats size;st_window_stats_get(w,&size);
            st_ssh_resize(dest.ssh,(st_ssh_size){size.rows,size.columns,size.width,size.height});
            int rc=st_ssh_step(dest.ssh,receive,&live);
            if(live.failed){failed=true;done=true;}
            if(rc<=0){failed=failed||rc<0;done=true;if(rc<0)fprintf(stderr,"SSH: %s\n",st_ssh_error(dest.ssh));}
        }
        else if(!eof){unsigned char bytes[4096];size_t n=fread(bytes,1,sizeof(bytes),input);
            if(n&&st_window_feed(w,bytes,n)){failed=true;done=true;}
            if(n<sizeof(bytes)){if(ferror(input)){failed=true;done=true;}eof=true;}
        }
        if(SDL_GetTicks()-blink>=500){st_window_blink(w);blink=SDL_GetTicks();}
        if(dest.failed){failed=true;done=true;}
        if(!st_window_present(w)){failed=true;done=true;}
        SDL_Delay(8);
    }
    if(failed)fprintf(stderr,"Terminal: %s\n",SDL_GetError());
    if(report_path){
        FILE *report=fopen(report_path,"w");
        if(!report){perror("session report");failed=true;}
        else{
            st_window_stats stats;st_ssh_stats ssh;st_window_stats_get(w,&stats);st_ssh_stats_get(dest.ssh,&ssh);
            fprintf(report,"{\"drawable\":[%d,%d],\"grid\":[%d,%d],\"cell\":[%d,%d],\"host_bytes\":%llu,\"sixel_bytes\":%llu,\"upload_pixels\":%llu,\"presents\":%llu,\"write_calls\":%zu,\"short_writes\":%zu,\"write_eagain\":%zu,\"compression_outbound\":\"%s\",\"compression_inbound\":\"%s\"}\n",
                stats.width,stats.height,stats.rows,stats.columns,stats.cell_width,stats.cell_height,
                (unsigned long long)stats.host_bytes,(unsigned long long)st_vt_sixel_bytes(st_window_terminal(w)),
                (unsigned long long)stats.upload_pixels,(unsigned long long)stats.presents,ssh.writes,ssh.short_writes,ssh.write_would_block,
                st_ssh_compression(dest.ssh,1),st_ssh_compression(dest.ssh,0));
            int error=ferror(report);if(fclose(report)||error)failed=true;
        }
    }
    if(record&&fclose(record))failed=true;
    st_ssh_destroy(dest.ssh);st_window_destroy(w);TTF_Quit();SDL_Quit();if(input)fclose(input);if(reply&&fclose(reply))failed=true;
    return failed?1:0;
}
