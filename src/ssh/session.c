/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#include <fcntl.h>
#else
#define _POSIX_C_SOURCE 200809L
#endif
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#endif
#include "session.h"
#include <libssh2.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef SIXEL_HAS_XSIXEL
#include "xsixel.h"
#endif

enum { CONNECT, HANDSHAKE, VERIFY, AUTH, XSIXEL_SETUP, CHANNEL, MERGE, PTY, START,
       RUN, FINISH, XSIXEL_RELEASE, FINISHED };
struct st_ssh {
    st_ssh_config config;
    LIBSSH2_SESSION *session;
    LIBSSH2_CHANNEL *channel;
#ifdef SIXEL_HAS_XSIXEL
    st_xsixel *xsixel;
#endif
    libssh2_socket_t socket;
    int state, failed, libssh2_started, exit_status;
#ifdef _WIN32
    int winsock_started;
#endif
    struct addrinfo *addresses, *next_address;
    st_ssh_size requested, sent, pending;
    int resizing;
    unsigned char queue[1024*1024];
    size_t start, end, writing;
    st_ssh_stats stats;
    uint64_t began_ms;
    char error[160];
};
static int fail(st_ssh *s,const char *message)
{ s->failed=1;snprintf(s->error,sizeof(s->error),"%s",message);return -1; }
static int same(st_ssh_size a,st_ssh_size b)
{ return a.rows==b.rows&&a.columns==b.columns&&a.width==b.width&&a.height==b.height; }

static uint64_t monotonic_ms(void)
{
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
#endif
}

static void close_socket(libssh2_socket_t fd)
{
#ifdef _WIN32
    closesocket(fd);
#else
    close(fd);
#endif
}

static libssh2_socket_t start_connect(const struct addrinfo *a)
{
#ifdef _WIN32
    libssh2_socket_t fd = WSASocketW(a->ai_family, a->ai_socktype, a->ai_protocol,
                                    NULL, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    if(fd == LIBSSH2_INVALID_SOCKET) return fd;
    unsigned long nonblocking = 1;
    if(ioctlsocket(fd, FIONBIO, &nonblocking) == 0 &&
       (connect(fd, a->ai_addr, (int)a->ai_addrlen) == 0 || WSAGetLastError() == WSAEWOULDBLOCK))
        return fd;
#else
#ifdef __APPLE__
    libssh2_socket_t fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if(fd == LIBSSH2_INVALID_SOCKET) return fd;
    int flags = fcntl(fd, F_GETFL);
    int on = 1;
    if(flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0 ||
       fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 ||
       setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on)) < 0) {
        close_socket(fd);
        return LIBSSH2_INVALID_SOCKET;
    }
#else
    libssh2_socket_t fd = socket(a->ai_family, a->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, a->ai_protocol);
    if(fd == LIBSSH2_INVALID_SOCKET) return fd;
#endif
    if(connect(fd, a->ai_addr, a->ai_addrlen) == 0 || errno == EINPROGRESS)
        return fd;
#endif
    close_socket(fd);
    return LIBSSH2_INVALID_SOCKET;
}

/* Return 0 while pending, 1 once connected and -1 to try the next address. */
static int connect_status(libssh2_socket_t fd)
{
    int error = 0;
#ifdef _WIN32
    /* Winsock reports failed nonblocking connects through the exception set. */
    fd_set writable, exceptional;
    FD_ZERO(&writable);
    FD_ZERO(&exceptional);
    FD_SET(fd, &writable);
    FD_SET(fd, &exceptional);
    struct timeval now = {0};
    int ready = select(0, NULL, &writable, &exceptional, &now);
    if(ready <= 0) return ready;
    int length = sizeof(error);
    if(getsockopt(fd, SOL_SOCKET, SO_ERROR, (char *)&error, &length) || error) return -1;
#else
    struct pollfd pending = {fd, POLLOUT, 0};
    int ready = poll(&pending, 1, 0);
    if(ready < 0 && errno == EINTR) return 0;
    if(ready <= 0) return ready;
    socklen_t length = sizeof(error);
    if(getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) || error) return -1;
#endif
    return 1;
}

static int connect_next(st_ssh *s)
{
    if(s->socket != LIBSSH2_INVALID_SOCKET){close_socket(s->socket);s->socket=LIBSSH2_INVALID_SOCKET;}
    while(s->next_address){
        struct addrinfo *a=s->next_address;s->next_address=a->ai_next;
        s->socket = start_connect(a);
        if(s->socket != LIBSSH2_INVALID_SOCKET)return 1;
    }
    return fail(s,"Connection failed");
}
/* libssh2 initialization stays on the thread that steps the session. */
static int initialize_ssh(st_ssh *s)
{
    if(libssh2_init(0))return fail(s,"libssh2 initialization failed");
    s->libssh2_started=1;
    s->session=libssh2_session_init();
    if(!s->session)return fail(s,"SSH allocation failed");
    libssh2_session_set_blocking(s->session,0);
    if(libssh2_session_flag(s->session,LIBSSH2_FLAG_COMPRESS,s->config.compression))
        return fail(s,"Compression configuration failed");
    return 0;
}

int st_ssh_xsixel_available(void)
{
    return st_ssh_xsixel_architecture(0) != NULL;
}

const char *st_ssh_xsixel_architecture(size_t index)
{
#ifdef SIXEL_HAS_XSIXEL
    return st_xsixel_architecture(index);
#else
    (void)index;
    return NULL;
#endif
}

int st_ssh_xsixel_valid_manager(const char *name)
{
    static const char alnum[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    static const char allowed[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.+";
    return !name || !*name || (strchr(alnum, *name) &&
        strlen(name) < ST_XSIXEL_MANAGER_CAPACITY && strspn(name, allowed) == strlen(name));
}

st_ssh *st_ssh_create(const st_ssh_config *c)
{
    if(!c||!c->host||!c->user||!c->identity||!c->known_hosts||c->port<1||c->port>65535)return NULL;
    st_ssh *s=calloc(1,sizeof(*s));if(!s)return NULL;
    s->socket=LIBSSH2_INVALID_SOCKET;s->config=*c;s->requested=c->size;
    s->began_ms=monotonic_ms();
    if(c->xsixel && (!st_ssh_xsixel_available() || c->command)){
        fail(s,"Xsixel requires an embedded payload and cannot be combined with a command");
        return s;
    }
    if(c->xsixel && !st_ssh_xsixel_valid_manager(c->window_manager)){
        fail(s,"Invalid Xsixel window manager executable name");
        return s;
    }
#ifdef _WIN32
    WSADATA winsock;
    if(WSAStartup(MAKEWORD(2, 2), &winsock)){fail(s,"Winsock initialization failed");return s;}
    s->winsock_started=1;
#endif
    char port[8];snprintf(port,sizeof(port),"%d",c->port);
    struct addrinfo hints={0};hints.ai_socktype=SOCK_STREAM;hints.ai_family=AF_UNSPEC;
    if(getaddrinfo(c->host,port,&hints,&s->addresses)){fail(s,"Host resolution failed");return s;}
    s->next_address=s->addresses;connect_next(s);
    return s;
}
static int verify(st_ssh *s)
{
    size_t length;int type;const char *key=libssh2_session_hostkey(s->session,&length,&type);
    (void)type;
    LIBSSH2_KNOWNHOSTS *hosts=libssh2_knownhost_init(s->session);
    if(!key||!hosts){if(hosts)libssh2_knownhost_free(hosts);return fail(s,"Host-key inspection failed");}
    int result=libssh2_knownhost_readfile(hosts,s->config.known_hosts,LIBSSH2_KNOWNHOST_FILE_OPENSSH);
    char enrolled[1024];
    if(s->config.port==22)result=result<0?-1:snprintf(enrolled,sizeof(enrolled),"%s",s->config.host);
    else result=result<0?-1:snprintf(enrolled,sizeof(enrolled),"[%s]:%d",s->config.host,s->config.port);
    int match=LIBSSH2_KNOWNHOST_CHECK_FAILURE;
    if(result>=0&&result<(int)sizeof(enrolled))
        match=libssh2_knownhost_check(hosts,enrolled,key,length,
            LIBSSH2_KNOWNHOST_TYPE_PLAIN|LIBSSH2_KNOWNHOST_KEYENC_RAW,NULL);
    libssh2_knownhost_free(hosts);
    return match==LIBSSH2_KNOWNHOST_CHECK_MATCH?0:fail(s,"Host and port key verification refused (before authentication)");
}
void st_ssh_output(void *user,const void *bytes,size_t length)
{
    st_ssh *s=user;if(!s||s->failed)return;
    if(length>sizeof(s->queue)-s->end&&s->start&&!s->writing){
        memmove(s->queue,s->queue+s->start,s->end-s->start);s->end-=s->start;s->start=0;
    }
    if(length>sizeof(s->queue)-s->end){fail(s,"SSH output queue exhausted");return;}
    memcpy(s->queue+s->end,bytes,length);s->end+=length;
}
void st_ssh_resize(st_ssh *s,st_ssh_size size)
{ s->requested=size;if(s->state<PTY)s->config.size=size; }
int st_ssh_step(st_ssh *s,void (*receive)(void *,const void *,size_t),void *user)
{
    if(!s||s->failed)return -1;
    int rc=0;
    if(s->state < RUN && monotonic_ms() - s->began_ms >= (s->state >= XSIXEL_SETUP && s->config.xsixel ? 120000 : 30000))
        return fail(s,"SSH setup timed out");
    switch(s->state){
    case CONNECT:{
        int status = connect_status(s->socket);
        if(!status)return 1;
        if(status < 0)return connect_next(s);
        freeaddrinfo(s->addresses);s->addresses=s->next_address=NULL;
        if(initialize_ssh(s))return -1;
        break;
    }
    case HANDSHAKE:rc=libssh2_session_handshake(s->session,s->socket);break;
    case VERIFY:if(verify(s))return -1;break;
    case AUTH:rc=libssh2_userauth_publickey_fromfile(s->session,s->config.user,NULL,s->config.identity,"");break;
    case XSIXEL_SETUP:
#ifdef SIXEL_HAS_XSIXEL
        if(s->config.xsixel){
            if(!s->xsixel){
                s->xsixel=st_xsixel_create(s->config.window_manager);
                if(!s->xsixel)return fail(s,"Xsixel setup allocation failed");
            }
            int setup=st_xsixel_step(s->xsixel,s->session);
            if(setup<0)return fail(s,st_xsixel_error(s->xsixel));
            if(setup>0)return 1;
            s->config.command=st_xsixel_command(s->xsixel);
        }
#endif
        break;
    case CHANNEL:
        s->channel=libssh2_channel_open_session(s->session);
        rc=s->channel?0:libssh2_session_last_errno(s->session);break;
    case MERGE:rc=libssh2_channel_handle_extended_data2(s->channel,LIBSSH2_CHANNEL_EXTENDED_DATA_MERGE);break;
    case PTY:
        /* Stable request arguments across EAGAIN; latest resize follows startup. */
        rc=libssh2_channel_request_pty_ex(s->channel,"xterm",5,NULL,0,
            s->config.size.columns,s->config.size.rows,s->config.size.width,s->config.size.height);
        if(!rc)s->sent=s->config.size;
        break;
    case START:
        rc = s->config.command ? libssh2_channel_exec(s->channel, s->config.command)
                               : libssh2_channel_shell(s->channel);
        break;
    case RUN:{
        if(s->resizing||(!s->writing&&!same(s->requested,s->sent))){
            if(!s->resizing){s->pending=s->requested;s->resizing=1;}
            rc=libssh2_channel_request_pty_size_ex(s->channel,s->pending.columns,s->pending.rows,s->pending.width,s->pending.height);
            if(!rc){s->sent=s->pending;s->resizing=0;}
            else if(rc!=LIBSSH2_ERROR_EAGAIN)return fail(s,"PTY resize failed");
            /* Complete a pending control request before another operation. */
            if(rc==LIBSSH2_ERROR_EAGAIN)return 1;
        }
        if(s->start<s->end){
            if(!s->writing)s->writing=s->end-s->start;
            ssize_t n=libssh2_channel_write(s->channel,(const char *)s->queue+s->start,s->writing);
            ++s->stats.writes;
            if(n==LIBSSH2_ERROR_EAGAIN)++s->stats.write_would_block;
            if(n>0){if((size_t)n<s->writing)++s->stats.short_writes;s->start+=(size_t)n;s->writing=0;if(s->start==s->end)s->start=s->end=0;}
            else if(n!=0&&n!=LIBSSH2_ERROR_EAGAIN)return fail(s,"SSH write failed");
        }
#ifdef SIXEL_HAS_XSIXEL
        if(s->xsixel && st_xsixel_read_log(s->xsixel,s->config.diagnostics,s->config.diagnostics_user)<0)
            return fail(s,st_xsixel_error(s->xsixel));
#endif
        for(int i=0;i<4;++i){
            unsigned char bytes[4096];ssize_t n=libssh2_channel_read(s->channel,(char *)bytes,sizeof(bytes));
            ++s->stats.reads;
            if(n>0){if(receive)receive(user,bytes,(size_t)n);}
            else if(n==LIBSSH2_ERROR_EAGAIN||n==0)break;
            else return fail(s,"SSH read failed");
        }
        if(!libssh2_channel_eof(s->channel))return 1;
        if(!s->config.command)return 0;
        s->state=FINISH;
        return 1;
    }
    case FINISH:
        rc=libssh2_channel_wait_closed(s->channel);
        if(rc==LIBSSH2_ERROR_EAGAIN)return 1;
        if(rc)return fail(s,"SSH command channel did not close cleanly");
        s->exit_status=libssh2_channel_get_exit_status(s->channel);
        if(s->config.xsixel){
            s->began_ms=monotonic_ms();
            s->state=XSIXEL_RELEASE;
            return 1;
        }
        s->state=FINISHED;
        return 0;
    case XSIXEL_RELEASE:
#ifdef SIXEL_HAS_XSIXEL
        if(monotonic_ms() - s->began_ms >= 5000)return fail(s,"Xsixel cleanup timed out");
        rc=st_xsixel_release(s->xsixel,s->config.diagnostics,s->config.diagnostics_user);
        if(rc<0)return fail(s,st_xsixel_error(s->xsixel));
        if(rc>0)return 1;
#endif
        s->state=FINISHED;
        return 0;
    case FINISHED:
        return 0;
    }
    if(rc==LIBSSH2_ERROR_EAGAIN)return 1;
    if(rc && s->state==AUTH)return fail(s,"Public-key authentication failed. Check the user and private key.");
    if(rc && s->state==START && s->config.command)return fail(s,"The server refused the remote command.");
    if(rc){char error[100];snprintf(error,sizeof(error),"SSH setup failed at state %d (libssh2 %d)",s->state,rc);return fail(s,error);}
    ++s->state;return 1;
}
void st_ssh_destroy(st_ssh *s)
{
    if(!s)return;
    /* Abort the owned socket first: no close handshake can stall the GUI. */
    if(s->socket != LIBSSH2_INVALID_SOCKET){
#ifdef _WIN32
        shutdown(s->socket, SD_BOTH);
#else
        shutdown(s->socket, SHUT_RDWR);
#endif
        close_socket(s->socket);
    }
    if(s->session)libssh2_session_free(s->session);
#ifdef SIXEL_HAS_XSIXEL
    st_xsixel_destroy(s->xsixel);
#endif
    if(s->addresses)freeaddrinfo(s->addresses);
    if(s->libssh2_started)libssh2_exit();
#ifdef _WIN32
    if(s->winsock_started)WSACleanup();
#endif
    free(s);
}
const char *st_ssh_error(const st_ssh *s){return s?s->error:"SSH allocation failed";}
int st_ssh_ready(const st_ssh *s){return s&&!s->failed&&s->state==RUN;}
int st_ssh_exit_status(const st_ssh *s){return s->exit_status;}
const char *st_ssh_compression(st_ssh *s,int outbound)
{ const char *m=s->session?libssh2_session_methods(s->session,outbound?LIBSSH2_METHOD_COMP_CS:LIBSSH2_METHOD_COMP_SC):NULL;return m?m:"unknown"; }
void st_ssh_stats_get(const st_ssh *s,st_ssh_stats *stats){*stats=s->stats;}
