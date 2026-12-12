/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/* Test-only syscall shim: a real SSH connection with bounded transfers and
 * recurring EAGAIN, including retries of pending channel writes. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <sys/socket.h>
ssize_t send(int fd,const void *buffer,size_t length,int flags)
{
    static unsigned calls;
    static ssize_t (*next)(int,const void *,size_t,int);
    if(!next)next=(ssize_t (*)(int,const void *,size_t,int))dlsym(RTLD_NEXT,"send");
    if(++calls%4==0){errno=EAGAIN;return -1;}
    return next(fd,buffer,length>97?97:length,flags);
}
ssize_t recv(int fd,void *buffer,size_t length,int flags)
{
    static unsigned calls;
    static ssize_t (*next)(int,void *,size_t,int);
    if(!next)next=(ssize_t (*)(int,void *,size_t,int))dlsym(RTLD_NEXT,"recv");
    if(++calls%4==0){errno=EAGAIN;return -1;}
    return next(fd,buffer,length>61?61:length,flags);
}
