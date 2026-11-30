/*
 * boiplink.h -- the FujiNet card's TCP link to a FujiNet's BoIP listener, in
 * place of the real card's USB link to its ESP32-S3: the same SLIP FujiBus
 * frames, over a socket to fujinet-pc (the app's own, or an external one).
 *
 * The emulation thread sends and polls without blocking; connecting is done
 * on a thread of the link's own, so a FujiNet that is down or slow to answer
 * never stalls the machine (the card reports the link down, as CONFIG then
 * shows). Process-singleton, like the card and the machine.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OSI_BOIPLINK_H
#define OSI_BOIPLINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Starts dialling "host:port" (or "port" for 127.0.0.1), and keeps redialling
 * once a second while the link is down. Returns 0, or -1 when the address
 * does not parse. */
int  boiplink_start(const char *hostport);
/* Closes the socket and stops the dialler; waits for it. */
void boiplink_stop(void);
bool boiplink_up(void);

/* Writes all of buf, or drops the link trying (the card then sees it down).
 * Returns the bytes written. */
size_t boiplink_send(const uint8_t *buf, size_t len);
/* Reads what is waiting, without blocking: >0 bytes, 0 nothing, -1 the link
 * dropped (the dialler redials). */
int  boiplink_recv(uint8_t *buf, size_t max);
/* Waits up to ms for bytes to read (the tests' sync mode). */
bool boiplink_wait(int ms);

/* The bytes on the wire, for the debugger's FujiNet trace: dir 1 sent by the
 * card, dir 0 received. Called on the emulation thread. fn NULL removes it;
 * once that returns no call is in flight. */
typedef void (*boiplink_trace_fn)(void *user, int dir, const uint8_t *buf, size_t len);
void boiplink_set_trace(boiplink_trace_fn fn, void *user);

#ifdef __cplusplus
}
#endif

#endif /* OSI_BOIPLINK_H */
