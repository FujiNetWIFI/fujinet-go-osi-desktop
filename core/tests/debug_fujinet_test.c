/*
 * debug_fujinet_test -- the FujiNet trace (osidebug_fujinet_trace) through the
 * card's real link: a stand-in FujiNet on loopback accepts the card's
 * connection, answers with a FujiBus frame, and the trace shows both directions
 * from the start of the link, attached to the debugger or not, SLIP-decoded
 * into packets. The C1P side is a little program that writes a request into the
 * card's pipe (PUTC at $C200). Exit 77 (skipped) when loopback sockets are not
 * available.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <stdio.h>
int main(void)
{
    printf("debug_fujinet_test: skipped on Windows\n");
    return 77;
}
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/socket.h>
#include <unistd.h>

#include "debugger_internal.h"
#include "fujibus.h"

static int fails;
#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                        \
            printf(__VA_ARGS__);                                               \
            printf("\n");                                                      \
            fails++;                                                           \
        }                                                                      \
    } while (0)

static void sleep_ms(int msec)
{
    struct timespec tspec = { msec / 1000, (long)(msec % 1000) * 1000000L };
    nanosleep(&tspec, NULL);
}

/* ---- the stand-in FujiNet ---- */

static int s_listen = -1;
static atomic_int s_connected, s_stop;
static atomic_int s_received;       /* bytes the card has sent */
static atomic_int s_send_reply;     /* send an ACK now */
static uint8_t s_ack[64];           /* the stand-in's reply: ACK from the FujiNet device */
static size_t s_ack_len;

static void *server_thread(void *arg)
{
    int conn;

    (void)arg;
    while (!atomic_load(&s_stop))
    {
        struct sockaddr_in peer;
        socklen_t len = sizeof peer;
        fd_set rdset;
        struct timeval timeout = { 0, 100000 };

        FD_ZERO(&rdset);
        FD_SET(s_listen, &rdset);
        if (select(s_listen + 1, &rdset, NULL, NULL, &timeout) <= 0)
            continue;
        conn = accept(s_listen, (struct sockaddr *)&peer, &len);
        if (conn < 0)
            continue;
        atomic_store(&s_connected, 1);
        while (!atomic_load(&s_stop))
        {
            uint8_t buf[512];
            struct timeval tv2 = { 0, 50000 };

            FD_ZERO(&rdset);
            FD_SET(conn, &rdset);
            if (select(conn + 1, &rdset, NULL, NULL, &tv2) > 0)
            {
                ssize_t num = recv(conn, buf, sizeof buf, 0);
                if (num <= 0)
                    break;
                atomic_fetch_add(&s_received, (int)num);
                /* answer whatever the card asks (its own SET_BOOT_MODE, the C1P's request) */
                send(conn, s_ack, s_ack_len, 0);
            }
            if (atomic_exchange(&s_send_reply, 0))
                send(conn, s_ack, s_ack_len, 0);
        }
        close(conn);
        atomic_store(&s_connected, 0);
    }
    return NULL;
}

/* the C1P side: write a SLIP-framed FujiBus request (the frame the test builds at
 * $0320, its length patched into the CPX) to the pipe's PUTC, then spin */
static uint8_t k_prog[] = {
    0xA2, 0x00,             /* 0300 LDX #$00 */
    0xBD, 0x20, 0x03,       /* 0302 LDA $0320,X */
    0x8D, 0x00, 0xC2,       /* 0305 STA $C200 */
    0xE8,                   /* 0308 INX */
    0xE0, 0x00,             /* 0309 CPX #len */
    0xD0, 0xF5,             /* 030B BNE $0302 */
    0x4C, 0x0D, 0x03,       /* 030D JMP $030D */
};
static uint8_t k_request[64];
static size_t k_request_len;

static int wait_packets(osidebug *dbg, int want_to, int want_from, int msec)
{
    osidebug_fuji_packet packets[64];

    for (int waited = 0; waited < msec; waited += 20)
    {
        int num = osidebug_fujinet_trace(dbg, packets, 64), tocard = 0, from = 0;
        for (int idx = 0; idx < num; idx++)
        {
            tocard += packets[idx].to_host;
            from += !packets[idx].to_host;
        }
        if (tocard >= want_to && from >= want_from)
            return 1;
        sleep_ms(20);
    }
    return 0;
}

int main(void)
{
    struct sockaddr_in addr;
    socklen_t alen = sizeof addr;
    pthread_t thread;
    osi_host_opts_t opts;
    osidebug *dbg;
    osidebug_fuji_packet packets[64];
    char hostport[64];
    int num;

    s_listen = socket(AF_INET, SOCK_STREAM, 0);
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (s_listen < 0 || bind(s_listen, (struct sockaddr *)&addr, sizeof addr) != 0 || listen(s_listen, 2) != 0 ||
        getsockname(s_listen, (struct sockaddr *)&addr, &alen) != 0)
    {
        printf("debug_fujinet_test: no loopback sockets here\n");
        return 77;
    }
    k_request_len = fujibus_build_request(FUJI_DEVICEID_FUJINET, CMD_FUJI_GET_ADAPTERCONFIG_EXTENDED, NULL, 0, NULL, 0,
                                          k_request, sizeof k_request);
    s_ack_len = fujibus_build_request(FUJI_DEVICEID_FUJINET, CMD_FUJI_ACK, NULL, 0, (const uint8_t *)"OK!", 3, s_ack,
                                      sizeof s_ack);
    CHECK(k_request_len > 6 && s_ack_len > 6, "the test's frames: %zu and %zu bytes", k_request_len, s_ack_len);
    k_prog[10] = (uint8_t)k_request_len;
    snprintf(hostport, sizeof hostport, "127.0.0.1:%u", ntohs(addr.sin_port));
    pthread_create(&thread, NULL, server_thread, NULL);

    /* the trace is on from the start: install it before the machine exists */
    dbg = osidebug_create();
    osidebug_fujinet_install(dbg);
    CHECK(osidebug_fujinet_trace(dbg, packets, 64) == 0, "an empty trace");
    memset(&opts, 0, sizeof opts);
    opts.m.machine = OSI_MACHINE_C1P_SERIES2;
    opts.m.ram_kb = 8;
    opts.card = true;
    opts.card_saved = C1P_SET_ALL;
    opts.boip_hostport = hostport;
    if (osi_host_start(&opts) != 0)
    {
        printf("FAIL: start: %s\n", osi_host_last_error());
        return 1;
    }
    for (int waited = 0; waited < 5000 && !atomic_load(&s_connected); waited += 20)
        sleep_ms(20);
    CHECK(atomic_load(&s_connected), "the card dialled the stand-in");
    {
        char state[2048];
        osidebug_fujinet_state(dbg, state, sizeof state);
        CHECK(strstr(state, "Link         up") != NULL || strstr(state, "Link         down") != NULL, "state text: %s", state);
    }

    /* what the card sends on its own at link-up shows without a debugger window */
    sleep_ms(300);
    num = osidebug_fujinet_trace(dbg, packets, 64);
    CHECK(num >= 1 && !packets[0].to_host && packets[0].command == CMD_FUJI_SET_BOOT_MODE, "the card's own request is the first packet (%d)", num);

    /* the C1P writes a request; the card sends it on */
    osidebug_attach(dbg);
    sleep_ms(200);
    osi_host_lock();
    {
        osi_machine_t *mach = osi_host_machine();
        for (unsigned idx = 0; idx < sizeof k_prog; idx++)
            osi_machine_poke(mach, OSI_PEEK_CPU, 0x0300 + idx, k_prog[idx]);
        for (unsigned idx = 0; idx < k_request_len; idx++)
            osi_machine_poke(mach, OSI_PEEK_CPU, 0x0320 + idx, k_request[idx]);
    }
    osi_host_unlock();
    osidebug_cpu_set(dbg, OSI_REG_PC, 0x0300);
    osidebug_resume(dbg);
    CHECK(wait_packets(dbg, 1, 3, 8000), "the request and the replies show in the trace");
    sleep_ms(500);
    num = osidebug_fujinet_trace(dbg, packets, 64);
    {
        int found = 0;
        for (int idx = 0; idx < num; idx++)
            if (!packets[idx].to_host && packets[idx].device == 0x70 && packets[idx].command == 0xC4)
            {
                found = 1;
                CHECK(!strncmp(packets[idx].text, "C1P \xe2\x86\x92 FujiNet 70 C4 ", 20) && packets[idx].nbytes == (int)k_request_len - 2,
                      "the request: %s (%d bytes)", packets[idx].text, packets[idx].nbytes);
            }
        CHECK(found, "the request's header is decoded");
    }
    CHECK(atomic_load(&s_received) > 0, "the stand-in received bytes");

    /* the reply comes back */
    CHECK(wait_packets(dbg, 1, 0, 5000), "a reply shows in the trace");
    num = osidebug_fujinet_trace(dbg, packets, 64);
    {
        int found = 0;
        for (int idx = 0; idx < num; idx++)
            if (packets[idx].to_host && packets[idx].device == 0x70 && packets[idx].command == CMD_FUJI_ACK)
            {
                found = 1;
                CHECK(!strncmp(packets[idx].text, "FujiNet \xe2\x86\x92 C1P 70 06", 21) && packets[idx].nbytes == (int)s_ack_len - 2 && packets[idx].serial > 0,
                      "the reply: %s", packets[idx].text);
            }
        CHECK(found, "the reply is decoded");
    }

    /* detach, and the trace goes on and survives; clear empties it */
    osidebug_detach(dbg);
    CHECK(osidebug_fujinet_trace(dbg, packets, 64) >= 2, "the trace survives a detach");
    osidebug_fujinet_trace_clear(dbg);
    CHECK(osidebug_fujinet_trace(dbg, packets, 64) == 0, "clear");
    atomic_store(&s_send_reply, 1);
    CHECK(wait_packets(dbg, 1, 0, 5000), "and it records on after a clear, with no window attached");

    osidebug_free(dbg);
    osi_host_stop();
    atomic_store(&s_stop, 1);
    pthread_join(thread, NULL);
    close(s_listen);
    printf(fails ? "debug_fujinet_test: %d failed\n" : "debug_fujinet_test: ok\n", fails);
    return fails != 0;
}
#endif
