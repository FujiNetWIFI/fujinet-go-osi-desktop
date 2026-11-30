/*
 * boiplink.c -- see boiplink.h. One file for POSIX and Winsock.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define BAD_SOCK INVALID_SOCKET
#define sock_close closesocket
#define SHUT_BOTH SD_BOTH
#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define BAD_SOCK (-1)
#define sock_close close
#define SHUT_BOTH SHUT_RDWR
#endif

#include "boiplink.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define REDIAL_MS 1000

static char s_dial_host[256];
static char s_dial_port[16];
static _Atomic(sock_t) s_fd = BAD_SOCK;
static atomic_bool s_run;
static pthread_t s_dialler;
static bool s_dialling;
static pthread_mutex_t s_wake_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_wake = PTHREAD_COND_INITIALIZER;

static pthread_mutex_t s_trace_lock = PTHREAD_MUTEX_INITIALIZER;
static boiplink_trace_fn s_trace_fn;
static void *s_trace_user;

void boiplink_set_trace(boiplink_trace_fn fn, void *user)
{
    pthread_mutex_lock(&s_trace_lock);
    s_trace_fn = fn;
    s_trace_user = user;
    pthread_mutex_unlock(&s_trace_lock);
}

static void trace(int dir, const uint8_t *buf, size_t len)
{
    pthread_mutex_lock(&s_trace_lock);
    if (s_trace_fn)
        s_trace_fn(s_trace_user, dir, buf, len);
    pthread_mutex_unlock(&s_trace_lock);
}

static bool net_init(void)
{
#ifdef _WIN32
    static bool started;
    if (!started)
    {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
            return false;
        started = true;
    }
#endif
    return true;
}

static void set_nonblocking(sock_t fd)
{
#ifdef _WIN32
    u_long on = 1;
    ioctlsocket(fd, FIONBIO, &on);
#else
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
#endif
}

static bool would_block(void)
{
#ifdef _WIN32
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINTR;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
#endif
}

/* One blocking attempt at every address the name resolves to. */
static sock_t dial(void)
{
    struct addrinfo hints, *found = NULL;
    sock_t fd = BAD_SOCK;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(s_dial_host, s_dial_port, &hints, &found) != 0)
        return BAD_SOCK;
    for (struct addrinfo *ai = found; ai; ai = ai->ai_next)
    {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd == BAD_SOCK)
            continue;
        if (connect(fd, ai->ai_addr, (int)ai->ai_addrlen) == 0)
        {
#ifdef _WIN32
            BOOL one = TRUE;
#else
            int one = 1;
#endif
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
            set_nonblocking(fd);
            break;
        }
        sock_close(fd);
        fd = BAD_SOCK;
    }
    freeaddrinfo(found);
    return fd;
}

static void *dialler(void *arg)
{
    (void)arg;
    while (atomic_load(&s_run))
    {
        if (atomic_load(&s_fd) == BAD_SOCK)
        {
            sock_t fd = dial();
            if (fd != BAD_SOCK)
            {
                if (atomic_load(&s_run))
                    atomic_store(&s_fd, fd);
                else
                    sock_close(fd);
            }
        }
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_nsec += (long)REDIAL_MS * 1000000L;
        while (until.tv_nsec >= 1000000000L)
        {
            until.tv_nsec -= 1000000000L;
            until.tv_sec++;
        }
        pthread_mutex_lock(&s_wake_lock);
        if (atomic_load(&s_run))
            pthread_cond_timedwait(&s_wake, &s_wake_lock, &until);
        pthread_mutex_unlock(&s_wake_lock);
    }
    return NULL;
}

int boiplink_start(const char *hostport)
{
    boiplink_stop();
    if (!net_init())
        return -1;
    const char *colon = hostport ? strrchr(hostport, ':') : NULL;
    if (!hostport || !*hostport)
    {
        snprintf(s_dial_host, sizeof s_dial_host, "127.0.0.1");
        snprintf(s_dial_port, sizeof s_dial_port, "11528");
    }
    else if (!colon)
    {
        snprintf(s_dial_host, sizeof s_dial_host, "127.0.0.1");
        snprintf(s_dial_port, sizeof s_dial_port, "%s", hostport);
    }
    else
    {
        size_t n = (size_t)(colon - hostport);
        if (n == 0 || n >= sizeof s_dial_host || !colon[1])
            return -1;
        memcpy(s_dial_host, hostport, n);
        s_dial_host[n] = '\0';
        snprintf(s_dial_port, sizeof s_dial_port, "%s", colon + 1);
    }
    atomic_store(&s_run, true);
    if (pthread_create(&s_dialler, NULL, dialler, NULL) != 0)
    {
        atomic_store(&s_run, false);
        return -1;
    }
    s_dialling = true;
    return 0;
}

static void drop(void)
{
    sock_t fd = atomic_exchange(&s_fd, BAD_SOCK);
    if (fd != BAD_SOCK)
    {
        shutdown(fd, SHUT_BOTH);
        sock_close(fd);
    }
    /* redial now rather than at the next tick */
    pthread_mutex_lock(&s_wake_lock);
    pthread_cond_signal(&s_wake);
    pthread_mutex_unlock(&s_wake_lock);
}

void boiplink_stop(void)
{
    if (!s_dialling)
        return;
    atomic_store(&s_run, false);
    pthread_mutex_lock(&s_wake_lock);
    pthread_cond_signal(&s_wake);
    pthread_mutex_unlock(&s_wake_lock);
    pthread_join(s_dialler, NULL);
    s_dialling = false;
    drop();
}

bool boiplink_up(void)
{
    return atomic_load(&s_fd) != BAD_SOCK;
}

size_t boiplink_send(const uint8_t *buf, size_t len)
{
    size_t off = 0;
    int stalls = 0;
    while (off < len)
    {
        sock_t fd = atomic_load(&s_fd);
        if (fd == BAD_SOCK)
            break;
        long sent = (long)send(fd, (const char *)buf + off, (int)(len - off), MSG_NOSIGNAL);
        if (sent > 0)
        {
            off += (size_t)sent;
            continue;
        }
        if (sent < 0 && would_block() && stalls++ < 100)
        {
#ifdef _WIN32
            Sleep(1);
#else
            struct pollfd pfd = {fd, POLLOUT, 0};
            poll(&pfd, 1, 10);
#endif
            continue;
        }
        drop();
        break;
    }
    if (off)
        trace(1, buf, off);
    return off;
}

int boiplink_recv(uint8_t *buf, size_t max)
{
    sock_t fd = atomic_load(&s_fd);
    if (fd == BAD_SOCK)
        return -1;
    long got = (long)recv(fd, (char *)buf, (int)max, 0);
    if (got > 0)
    {
        trace(0, buf, (size_t)got);
        return (int)got;
    }
    if (got < 0 && would_block())
        return 0;
    drop();
    return -1;
}

bool boiplink_wait(int ms)
{
    sock_t fd = atomic_load(&s_fd);
    if (fd == BAD_SOCK)
        return false;
#ifdef _WIN32
    fd_set rd;
    FD_ZERO(&rd);
    FD_SET(fd, &rd);
    struct timeval tv = {ms / 1000, (ms % 1000) * 1000};
    return select(0, &rd, NULL, NULL, &tv) > 0;
#else
    struct pollfd pfd = {fd, POLLIN, 0};
    return poll(&pfd, 1, ms) > 0;
#endif
}
