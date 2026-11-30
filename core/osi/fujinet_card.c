/*
 * fujinet_card.c -- see fujinet_card.h.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "fujinet_card.h"
#include "boiplink.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

static size_t link_send(void *ctx, const uint8_t *buf, size_t len)
{
    (void)ctx;
    return boiplink_send(buf, len);
}

osi_card_t *osi_card_create(void)
{
    osi_card_t *c = calloc(1, sizeof *c);
    if (c)
        c->sync_wait_ms = 5000;
    return c;
}

void osi_card_destroy(osi_card_t *c)
{
    if (!c)
        return;
    osi_card_power_off(c);
    free(c);
}

int osi_card_power_on(osi_card_t *c, const char *hostport, bool sync, uint8_t saved,
                      uint8_t prefs, uint8_t forced_off, uint32_t now)
{
    osi_card_power_off(c);
    c1p_settings_t settings = {(uint8_t)(saved & C1P_SET_ALL), (uint8_t)(prefs & C1P_PREF_ALL)};
    c1p_card_init(&c->card, &settings, (uint8_t)(forced_off & C1P_SET_ALL), link_send, c, now);
    c->card.saved = (uint8_t)(saved & C1P_SET_ALL);
    c1p_bus_reset(&c->card, now);
    c1p_card_power_on(&c->card);
    c->sync = sync;
    c->vec_lo = false;
    c->next_service = now + OSI_CARD_SERVICE_US;
    c->powered = true;
    if (boiplink_start(hostport) != 0)
        return -1;
    return 0;
}

void osi_card_power_off(osi_card_t *c)
{
    if (!c || !c->powered)
        return;
    boiplink_stop();
    c->powered = false;
}

void osi_card_set_switches(osi_card_t *c, uint8_t forced_off)
{
    if (c->powered && forced_off != c->card.forced_off)
        c1p_card_force_off(&c->card, (uint8_t)(forced_off & C1P_SET_ALL));
}

bool osi_card_take_save(osi_card_t *c, uint8_t *saved, uint8_t *prefs)
{
    if (!c->powered || !c1p_card_take_save(&c->card))
        return false;
    *saved = c->card.saved;
    *prefs = c->card.settings.prefs;
    return true;
}

bool osi_card_read(osi_card_t *c, uint16_t addr, uint32_t now, uint8_t *val, bool peek)
{
    if (!c->powered)
        return false;
    if (!peek)
        c1p_bus_idle(&c->card, now);
    if (!c1p_peek(&c->card, addr, now, val))
        return false;
    if (!peek)
        c1p_after_read(&c->card, addr);
    return true;
}

void osi_card_write(osi_card_t *c, uint16_t addr, uint8_t val, uint32_t now)
{
    if (!c->powered)
        return;
    c1p_bus_idle(&c->card, now);
    c1p_write(&c->card, addr, val, now);
}

void osi_card_vector_read(osi_card_t *c, uint16_t addr, uint32_t now)
{
    if (!c->powered)
        return;
    if (addr == 0xFFFD && c->vec_lo)
        c1p_bus_reset(&c->card, now);
    c->vec_lo = addr == 0xFFFC;
}

static void receive(osi_card_t *c, uint32_t now)
{
    uint8_t buf[2048];
    for (;;)
    {
        int got = boiplink_recv(buf, sizeof buf);
        if (got <= 0)
        {
            if (got < 0 && c->card.link.connected)
                c->link_drops++;
            return;
        }
        fuji_iolink_rx(&c->card.link, buf, (size_t)got, now);
    }
}

static uint64_t wall_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

void osi_card_service(osi_card_t *c, uint32_t now)
{
    c1p_card_t *card = &c->card;
    c->next_service = now + OSI_CARD_SERVICE_US;
    if (!c->powered)
        return;
    receive(c, now);
    fuji_iolink_set_up(&card->link, boiplink_up(), now);
    c1p_card_service(card, now);

    /* In sync mode emulated time waits for the link, as the real card's CPU
     * waits the same wall-clock time for the ESP32. */
    if (c->sync)
    {
        uint64_t give_up = wall_ms() + c->sync_wait_ms;
        while (boiplink_up() && card->link.state == FUJI_LS_WAIT && wall_ms() < give_up)
        {
            boiplink_wait(10);
            receive(c, now);
            c1p_card_service(card, now);
        }
    }
    c1p_bus_idle(card, now);
}

bool osi_card_link_up(const osi_card_t *c)
{
    return c->powered && boiplink_up();
}
