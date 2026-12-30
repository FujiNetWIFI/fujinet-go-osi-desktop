/*
 * debugger.c -- the osidebug engine (core/include/osidebug.h).
 *
 * Built on the core's two hooks: the machine's instruction hook
 * (osi_internal.h: called at every instruction boundary BEFORE the
 * instruction, so a breakpoint on any address hits) and its bus hook
 * (core/osi/host.h), fired on every data read and write -- never on opcode
 * fetches -- for as long as the engine is attached: the I/O register log, the
 * screen write bookkeeping and the memory breakpoints all hang on it. The
 * 6502's dummy reads are bus reads like any other, so a READ breakpoint sees
 * them (that is the hardware). Attached, the instruction hook checks the stop
 * request, the breakpoints and the step mode; stopping PARKS the emulation
 * thread right there (a condition variable) until a window resumes it -- the
 * CPU's own progress is what stops, there is no "paused" flag a run loop
 * polls. Detached, neither hook is installed and the video bookkeeping is
 * freed, so a session that never opens the debugger pays nothing.
 *
 * The bus hook fires AFTER a write has landed, so the value a write replaced
 * (`old`) comes from a 64K shadow kept while a write breakpoint exists.
 *
 * Threading. Everything public is called from UI threads; the hooks run on
 * the emulation thread. Every public call that reads or edits the machine
 * holds the host's run lock (osi_host_lock), which the emulation thread holds
 * while it runs a frame and lets go of between frames and while it is parked
 * here -- so a window refreshing live values while the machine runs waits a
 * moment instead of tearing, and a stopped machine is simply the UI's. Lock
 * order: the run lock, then d->lock (the hooks run with the run lock held and
 * take d->lock). The symbol table, the event rings and the video bookkeeping
 * are only ever touched under the run lock.
 *
 * The FujiNet trace stands apart: the card's link feeds it (fujitrace.c) from
 * session start, attached or not, on its own thread and under its own lock.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <ctype.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "debugger_internal.h"
#include "expr.h"
#include "fujitrace.h"

#include "boiplink.h"
#include "host.h"
#include "osi_roms.h"

#define MAX_BP     128
#define TRACE_N    65536
#define IOEV_N     4096
#define CPU_SIZE   0x10000

enum { MODE_RUN = 0, MODE_STEP, MODE_OVER, MODE_OUT, MODE_RUNTO, MODE_SCANLINE, MODE_FRAME };

/* an access a breakpoint is matched against, and a condition sees */
typedef struct {
    int type;                    /* OSIDEBUG_BP_READ or _WRITE (or EXEC) */
    unsigned addr;
    unsigned value;
    unsigned old;                /* the value a write replaced; else the value */
} access_t;

struct osidebug {
    pthread_mutex_t lock;
    pthread_cond_t cond;

    atomic_int attached;
    atomic_int stopped;          /* the emulation thread is parked */
    atomic_int stop_req;
    atomic_int mode;
    long count;                  /* step n / scanline n */
    uint16_t target;             /* run to; step over: the return address */
    uint8_t target_s;            /* step over: S the return comes back with */
    uint8_t out_s;               /* step out: S when it began */
    int out_prev_ret;            /* step out: the instruction just run was an RTS or RTI */
    int last_line;
    uint64_t target_frame;
    int was_attached;            /* across a power cycle */

    char reason[128];
    int reason_addr;
    atomic_uint generation;
    atomic_ullong stop_serial;   /* bumped by every park, once its reason is recorded */

    osidebug_breakpoint brks[MAX_BP];
    int nbp, next_id;
    uint8_t map_exec[CPU_SIZE];      /* nonzero: an enabled exec bp covers it */
    uint8_t map_mem[CPU_SIZE];       /* OSIDEBUG_BP_READ / _WRITE bits */
    uint8_t map_exec_off[CPU_SIZE];  /* nonzero: only a disabled exec bp covers it */
    uint8_t shadow[CPU_SIZE];        /* CPU memory as the program last left it, for `old` */
    int have_write_bp;
    atomic_int break_pending;
    char break_reason[128];

    /* the access a condition sees as `value` / `addr` / `old` */
    access_t acc;
    int in_access;

    /* the instruction the hook last saw (the writer of the access in flight) */
    uint16_t cur_pc;
    int jam_seen;

    /* the instruction trace: its own lock, so a window reading it never waits
     * for a frame; the ring is allocated on the first enable */
    atomic_int trace_on;
    pthread_mutex_t trace_mtx;
    osidebug_trace *ring;
    int ring_head, ring_count;

    osidebug_io_event io_ev[IOEV_N];
    uint64_t io_total;

    osidebug_frame_copy frame;   /* the last finished raster (vidview.c) */

    symtab syms;

    /* the FujiNet trace, fed on the link's thread */
    pthread_mutex_t fuji_lock;
    fujitrace fuji;
};

static osidebug *g_traced;       /* the engine the card link's tap feeds */
static osidebug *g_hooked;       /* the engine the CPU's hooks call */

osi_machine_t *osidebug_machine(void)
{
    return osi_host_is_running() ? osi_host_machine() : NULL;
}

static void bump(osidebug *dbg)
{
    atomic_fetch_add(&dbg->generation, 1);
}

osidebug_frame_copy *osidebug_frame_of(osidebug *dbg)
{
    return &dbg->frame;
}

static uint8_t pbyte(osi_machine_t *mach, uint16_t adr)
{
    return osi_machine_peek(mach, OSI_PEEK_CPU, adr);
}

/* ---- expressions ---------------------------------------------------------- */

const char *const osidebug_reg_names[] = {
    "a", "x", "y", "s", "p", "pc", "n", "v", "b", "d", "i", "z", "c",
    "vpos", "hpos", "frame", "cycles", "value", "old", "addr", NULL,
};

static uint8_t expr_read(void *user, int space, uint32_t addr)
{
    osi_machine_t *mach = osidebug_machine();
    (void)user;
    if (!mach || space < 0 || space > OSI_SPACE_CARD)
        return 0xff;
    if (addr >= osi_machine_space_size(mach, space))
        return 0xff;
    return osi_machine_peek(mach, space, addr);
}

static int expr_name(void *user, const char *raw, long *out)
{
    osidebug *dbg = user;
    osi_machine_t *mach = osidebug_machine();
    char name[64];
    size_t idx;

    for (idx = 0; raw[idx] && idx + 1 < sizeof name; idx++)
        name[idx] = (char)tolower((unsigned char)raw[idx]);
    name[idx] = '\0';

    if (dbg->in_access)
    {
        const access_t *adr = &dbg->acc;
        if (!strcmp(name, "value")) { *out = (long)adr->value; return 1; }
        if (!strcmp(name, "old"))   { *out = (long)adr->old; return 1; }
        if (!strcmp(name, "addr"))  { *out = (long)adr->addr; return 1; }
    }
    if (mach)
    {
        const m6502_t *cpu = &mach->cpu;

        if (!strcmp(name, "a"))    { *out = cpu->a; return 1; }
        if (!strcmp(name, "x"))    { *out = cpu->x; return 1; }
        if (!strcmp(name, "y"))    { *out = cpu->y; return 1; }
        if (!strcmp(name, "s"))    { *out = cpu->s; return 1; }
        if (!strcmp(name, "p"))    { *out = cpu->p; return 1; }
        if (!strcmp(name, "pc"))   { *out = cpu->pc; return 1; }
        if (!strcmp(name, "n"))    { *out = (cpu->p & M6502_N) != 0; return 1; }
        if (!strcmp(name, "v"))    { *out = (cpu->p & M6502_V) != 0; return 1; }
        if (!strcmp(name, "b"))    { *out = (cpu->p & M6502_B) != 0; return 1; }
        if (!strcmp(name, "d"))    { *out = (cpu->p & M6502_D) != 0; return 1; }
        if (!strcmp(name, "i"))    { *out = (cpu->p & M6502_I) != 0; return 1; }
        if (!strcmp(name, "z"))    { *out = (cpu->p & M6502_Z) != 0; return 1; }
        if (!strcmp(name, "c"))    { *out = (cpu->p & M6502_C) != 0; return 1; }
        if (!strcmp(name, "vpos") || !strcmp(name, "hpos"))
        {
            const int line = osi_machine_line(mach);
            *out = name[0] == 'v' ? (line > 255 ? 255 : line)
                                  : (long)((cpu->cycles - mach->frame_start) % mach->cycles_per_line);
            return 1;
        }
        if (!strcmp(name, "frame"))  { *out = (long)mach->frames_done; return 1; }
        if (!strcmp(name, "cycles")) { *out = (long)cpu->cycles; return 1; }
    }
    {
        int adr = symtab_find(&dbg->syms, raw);
        if (adr >= 0)
        {
            *out = adr;
            return 1;
        }
    }
    return 0;
}

int osidebug_eval(osidebug *dbg, const char *text, long *out, char *err, int errsz)
{
    expr_ctx ctx = { expr_name, expr_read, dbg };
    int res;
    osi_host_lock();
    res = expr_eval(text, &ctx, out, err, errsz);
    osi_host_unlock();
    return res;
}

/* ---- the hooks (emulation thread) ----------------------------------------- */

/* The raster of the frame that just finished (at its first instruction the
 * next frame has drawn nothing yet), kept for the BEAM and RASTER views. */
void osidebug_video_frame_done(osidebug *dbg, osi_machine_t *mach)
{
    memcpy(dbg->frame.raster, mach->raster, sizeof dbg->frame.raster);
    dbg->frame.d800 = mach->d800;
    dbg->frame.frame = (uint32_t)mach->frames_done;
    dbg->frame.valid = 1;
}

static void trace_record(osidebug *dbg, osi_machine_t *mach, uint16_t pcval)
{
    const m6502_t *cpu = &mach->cpu;
    osidebug_trace *entry;

    /* BREAK held or the chip jammed: nothing runs, so nothing is recorded */
    if (mach->reset_live || mach->in_reset || cpu->jammed)
        return;
    pthread_mutex_lock(&dbg->trace_mtx);
    if (!dbg->ring)
    {
        pthread_mutex_unlock(&dbg->trace_mtx);
        return;
    }
    entry = &dbg->ring[dbg->ring_head];
    entry->pc = pcval;
    entry->a = cpu->a;
    entry->x = cpu->x;
    entry->y = cpu->y;
    entry->s = cpu->s;
    entry->p = cpu->p;
    entry->bytes[0] = pbyte(mach, pcval);
    entry->len = (uint8_t)m6502_oplen(entry->bytes[0]);
    entry->bytes[1] = entry->len > 1 ? pbyte(mach, (uint16_t)(pcval + 1)) : 0;
    entry->bytes[2] = entry->len > 2 ? pbyte(mach, (uint16_t)(pcval + 2)) : 0;
    entry->cycles = cpu->cycles;
    {
        const int line = osi_machine_line(mach);
        entry->vpos = (int16_t)(line > 255 ? 255 : line);
        entry->hpos = (int16_t)((cpu->cycles - mach->frame_start) % mach->cycles_per_line);
    }
    entry->frame = (uint32_t)mach->frames_done;
    dbg->ring_head = (dbg->ring_head + 1) % TRACE_N;
    if (dbg->ring_count < TRACE_N)
        dbg->ring_count++;
    pthread_mutex_unlock(&dbg->trace_mtx);
}

static int cond_true(osidebug *dbg, const osidebug_breakpoint *brk)
{
    long val = 0;
    char err[64];
    if (!brk->condition[0])
        return 1;
    if (osidebug_eval(dbg, brk->condition, &val, err, sizeof err) != 0)
        return 1;   /* a condition that no longer evaluates stops, rather than hides */
    return val != 0;
}

/* Park until a window resumes. Called on the emulation thread, with the run
 * lock held and d->lock not; lets go of the run lock while parked. */
static void park(osidebug *dbg, uint16_t pcval, const char *reason)
{
    /* the picture as far as the beam has drawn it */
    osi_host_publish_frame();

    pthread_mutex_lock(&dbg->lock);
    snprintf(dbg->reason, sizeof dbg->reason, "%s", reason);
    dbg->reason_addr = pcval;
    atomic_store(&dbg->mode, MODE_RUN);
    atomic_store(&dbg->stop_req, 0);
    /* the reason is recorded above; only now may a poller see "stopped", and
     * the serial moves before it so a stop is never seen with the old one */
    atomic_fetch_add(&dbg->stop_serial, 1);
    atomic_store(&dbg->stopped, 1);
    bump(dbg);
    /* parked, the machine is the windows' */
    osi_host_park_release();
    while (atomic_load(&dbg->stopped) && atomic_load(&dbg->attached))
        pthread_cond_wait(&dbg->cond, &dbg->lock);
    atomic_store(&dbg->stopped, 0);
    pthread_mutex_unlock(&dbg->lock);
    osi_host_park_reacquire();
}

/* Why an access stopped the machine; `pc` is the instruction that made it
 * (the stop lands one instruction later). */
static void access_reason(const access_t *acc, uint16_t pcval, char *dst, size_t size)
{
    if (acc->type == OSIDEBUG_BP_READ)
        snprintf(dst, size, "read $%04X = $%02X at $%04X", acc->addr, acc->value & 0xff, pcval);
    else
        snprintf(dst, size, "wrote $%04X = $%02X (was $%02X) at $%04X", acc->addr,
                 acc->value & 0xff, acc->old & 0xff, pcval);
}

/* One breakpoint check for an access (d->lock and the run lock held).
 * Returns 1 and arms the stop when one hits. */
static int hit_check(osidebug *dbg, const access_t *adr)
{
    int hit = 0;

    if (atomic_load(&dbg->break_pending))
        return 1;
    dbg->acc = *adr;
    dbg->in_access = 1;
    for (int idx = 0; idx < dbg->nbp; idx++)
    {
        osidebug_breakpoint *brk = &dbg->brks[idx];
        if (!brk->enabled || !(brk->type & adr->type))
            continue;
        if (adr->addr < brk->start || adr->addr > brk->end)
            continue;
        if (!cond_true(dbg, brk))
            continue;
        brk->hits++;
        access_reason(adr, dbg->cur_pc, dbg->break_reason, sizeof dbg->break_reason);
        atomic_store(&dbg->break_pending, 1);
        hit = 1;
        break;
    }
    dbg->in_access = 0;
    return hit;
}

static int is_ret(uint8_t opc)
{
    return opc == 0x60 || opc == 0x40;
}

/* Does the step mode say stop here? Fills why. */
static int mode_stops(osidebug *dbg, osi_machine_t *mach, uint16_t pcval, const char **why)
{
    switch (atomic_load(&dbg->mode))
    {
    case MODE_STEP:
        if (--dbg->count <= 0)
        {
            *why = "step";
            return 1;
        }
        break;
    case MODE_OVER:
        if (pcval == dbg->target && mach->cpu.s == dbg->target_s)
        {
            *why = "step over";
            return 1;
        }
        break;
    case MODE_OUT:
        /* the RTS or RTI just ran: it left the routine when S is now above
         * where it was; a deeper routine's own return does not */
        if (dbg->out_prev_ret && mach->cpu.s > dbg->out_s)
        {
            *why = "step out";
            return 1;
        }
        dbg->out_prev_ret = is_ret(pbyte(mach, pcval));
        break;
    case MODE_RUNTO:
        if (pcval == dbg->target)
        {
            *why = "run to";
            return 1;
        }
        break;
    case MODE_SCANLINE:
    {
        const int line = osi_machine_line(mach);
        if (line != dbg->last_line)
        {
            dbg->last_line = line;
            if (--dbg->count <= 0)
            {
                *why = "scanline";
                return 1;
            }
        }
        break;
    }
    case MODE_FRAME:
        if (mach->frames_done >= dbg->target_frame)
        {
            *why = "frame";
            return 1;
        }
        break;
    default:
        break;
    }
    return 0;
}

static void on_instruction(osidebug *dbg, osi_machine_t *mach)
{
    const uint16_t pcval = mach->cpu.pc;
    char why[128];
    const char *mode_why = NULL;
    int stop = 0;

    dbg->cur_pc = pcval;
    if (!dbg->frame.valid || (uint32_t)mach->frames_done != dbg->frame.frame)
        osidebug_video_frame_done(dbg, mach);

    if (atomic_load_explicit(&dbg->trace_on, memory_order_relaxed))
        trace_record(dbg, mach, pcval);

    if (mach->cpu.jammed)
    {
        if (!dbg->jam_seen)
        {
            dbg->jam_seen = 1;
            snprintf(why, sizeof why, "JAM at $%04X", mach->cpu.op_pc);
            park(dbg, mach->cpu.op_pc, why);
            return;
        }
    }
    else
        dbg->jam_seen = 0;

    if (atomic_load(&dbg->break_pending))
    {
        atomic_store(&dbg->break_pending, 0);
        pthread_mutex_lock(&dbg->lock);
        snprintf(why, sizeof why, "%s", dbg->break_reason);
        pthread_mutex_unlock(&dbg->lock);
        stop = 1;
    }
    else if (atomic_load(&dbg->stop_req))
    {
        snprintf(why, sizeof why, "stopped");
        stop = 1;
    }
    else if (dbg->map_exec[pcval])
    {
        pthread_mutex_lock(&dbg->lock);
        for (int idx = 0; idx < dbg->nbp; idx++)
        {
            osidebug_breakpoint *brk = &dbg->brks[idx];
            if (brk->enabled && (brk->type & OSIDEBUG_BP_EXEC) && pcval >= brk->start && pcval <= brk->end)
            {
                dbg->acc.type = OSIDEBUG_BP_EXEC;
                dbg->acc.addr = pcval;
                dbg->acc.value = pbyte(mach, pcval);
                dbg->acc.old = dbg->acc.value;
                dbg->in_access = 1;
                if (cond_true(dbg, brk))
                {
                    brk->hits++;
                    snprintf(why, sizeof why, "breakpoint: exec $%04X", pcval);
                    stop = 1;
                }
                dbg->in_access = 0;
                if (stop)
                    break;
            }
        }
        pthread_mutex_unlock(&dbg->lock);
    }
    if (!stop && mode_stops(dbg, mach, pcval, &mode_why))
    {
        snprintf(why, sizeof why, "%s", mode_why);
        stop = 1;
    }
    if (stop)
        park(dbg, pcval, why);
}

/* the machine's instruction hook, on the emulation thread */
static void instr_hook(osi_machine_t *mach, void *user)
{
    osidebug *dbg = user;

    if (dbg)
        on_instruction(dbg, mach);
}

/* The I/O registers the event log covers. */
static int io_logged(uint16_t adr)
{
    return (adr >= 0xC000 && adr <= 0xC2FF) || adr == 0xD800 || adr == 0xDF00 || adr == 0xF000 ||
           adr == 0xF001 || adr == 0xF7C0 || adr == 0xF7E0;
}

/* What a CPU address holds after a write of v landed (the shadow's update). */
static uint8_t shadow_after(const osi_machine_t *mach, uint16_t adr, uint8_t val, uint8_t before)
{
    if (adr < mach->ram_size || (adr >= OSI_VRAM_BASE && adr < OSI_CRAM_BASE))
        return val;
    if (adr >= OSI_CRAM_BASE && adr < OSI_CTRL_ADDR)
        return mach->has630 ? (uint8_t)(val & 0x0F) : before;
    if (adr == OSI_CTRL_ADDR)
        return mach->series2 ? mach->d800 : before;
    if (adr >= C1P_RAM_BASE && adr < C1P_RAM_BASE + C1P_RAM_SIZE)
        return mach->card && c1p_on(&mach->card->card, c1p_ram_bit(adr)) ? val : before;
    if (adr >= 0xA000 && adr < 0xC000)
        return before;
    if (adr >= 0xF800)
        return before;
    return val;
}

static void bus_hook(osi_machine_t *mach, void *user, int kind, uint16_t addr, uint8_t data)
{
    osidebug *dbg = user;
    const int is_write = kind == OSI_BUS_MEMW;
    access_t adr;

    if (io_logged(addr))
    {
        osidebug_io_event *evt = &dbg->io_ev[dbg->io_total % IOEV_N];

        evt->cycle = mach->cpu.cycles;
        evt->frame = (uint32_t)mach->frames_done;
        evt->pc = dbg->cur_pc;
        evt->addr = addr;
        evt->value = data;
        evt->is_write = (uint8_t)is_write;
        dbg->io_total++;
    }
    memset(&adr, 0, sizeof adr);
    adr.addr = addr;
    adr.value = data;
    adr.old = data;
    if (is_write)
    {
        adr.type = OSIDEBUG_BP_WRITE;
        if (dbg->have_write_bp)
        {
            adr.old = dbg->shadow[addr];
            dbg->shadow[addr] = shadow_after(mach, addr, data, dbg->shadow[addr]);
        }
    }
    else
        adr.type = OSIDEBUG_BP_READ;
    if (atomic_load(&dbg->break_pending) || !(dbg->map_mem[addr] & adr.type))
        return;
    pthread_mutex_lock(&dbg->lock);
    hit_check(dbg, &adr);
    pthread_mutex_unlock(&dbg->lock);
}

/* The machine's bus hook watches every data access while attached. */
static uint8_t watch_bits(void)
{
    return OSI_WATCH_MEMR | OSI_WATCH_MEMW;
}

/* The shadow from the machine as it is now. Run lock held. */
static void shadow_refresh(osidebug *dbg, osi_machine_t *mach)
{
    for (unsigned adr = 0; adr < CPU_SIZE; adr++)
        dbg->shadow[adr] = pbyte(mach, (uint16_t)adr);
    dbg->shadow[OSI_CTRL_ADDR] = mach->d800;
    dbg->shadow[OSI_KBD_ADDR] = mach->kbd_latch;
}

/* Rebuild the lookup maps. Called with the run lock and d->lock held (the
 * hooks read the maps under the run lock). */
static void rebuild_locked(osidebug *dbg)
{
    osi_machine_t *mach = osidebug_machine();
    const int had_write = dbg->have_write_bp;

    memset(dbg->map_exec, 0, sizeof dbg->map_exec);
    memset(dbg->map_exec_off, 0, sizeof dbg->map_exec_off);
    memset(dbg->map_mem, 0, sizeof dbg->map_mem);
    dbg->have_write_bp = 0;
    for (int idx = 0; idx < dbg->nbp; idx++)
    {
        const osidebug_breakpoint *brk = &dbg->brks[idx];
        if (!brk->enabled)
        {
            if (brk->type & OSIDEBUG_BP_EXEC)
                for (unsigned adr = brk->start; adr <= brk->end; adr++)
                    dbg->map_exec_off[adr] = 1;
            continue;
        }
        if (brk->type & OSIDEBUG_BP_EXEC)
            for (unsigned adr = brk->start; adr <= brk->end; adr++)
                dbg->map_exec[adr] = 1;
        if (brk->type & (OSIDEBUG_BP_READ | OSIDEBUG_BP_WRITE))
            for (unsigned adr = brk->start; adr <= brk->end; adr++)
                dbg->map_mem[adr] |= (uint8_t)(brk->type & (OSIDEBUG_BP_READ | OSIDEBUG_BP_WRITE));
        if (brk->type & OSIDEBUG_BP_WRITE)
            dbg->have_write_bp = 1;
    }
    if (dbg->have_write_bp && !had_write && mach && atomic_load(&dbg->attached))
        shadow_refresh(dbg, mach);
}

/* ---- lifecycle -------------------------------------------------------------- */

osidebug *osidebug_create(void)
{
    osidebug *dbg = calloc(1, sizeof *dbg);
    if (!dbg)
        return NULL;
    pthread_mutex_init(&dbg->lock, NULL);
    pthread_cond_init(&dbg->cond, NULL);
    pthread_mutex_init(&dbg->fuji_lock, NULL);
    pthread_mutex_init(&dbg->trace_mtx, NULL);
    fujitrace_init(&dbg->fuji);
    dbg->next_id = 1;
    dbg->reason_addr = -1;
    symtab_init(&dbg->syms);
    return dbg;
}

void osidebug_free(osidebug *dbg)
{
    if (!dbg)
        return;
    if (g_traced == dbg)
    {
        boiplink_set_trace(NULL, NULL);
        g_traced = NULL;
    }
    osidebug_detach(dbg);
    symtab_free(&dbg->syms);
    pthread_mutex_destroy(&dbg->lock);
    pthread_cond_destroy(&dbg->cond);
    pthread_mutex_destroy(&dbg->fuji_lock);
    pthread_mutex_destroy(&dbg->trace_mtx);
    free(dbg->ring);
    free(dbg);
}

/* the card link's thread, or the emulation thread in sync mode */
static void fuji_tap(void *user, int dir, const uint8_t *buf, size_t len)
{
    osidebug *dbg = user;
    pthread_mutex_lock(&dbg->fuji_lock);
    fujitrace_feed(&dbg->fuji, dir, buf, len);
    pthread_mutex_unlock(&dbg->fuji_lock);
}

void osidebug_fujinet_install(osidebug *dbg)
{
    if (!dbg)
        return;
    g_traced = dbg;
    boiplink_set_trace(fuji_tap, dbg);
}

/* run lock held */
static void hook(osidebug *dbg)
{
    osi_machine_t *mach;

    if (!osi_host_is_running())
        return;
    mach = osi_host_machine();
    osi_machine_track(mach, true);
    g_hooked = dbg;
    dbg->cur_pc = mach->cpu.pc;
    dbg->jam_seen = mach->cpu.jammed;
    osidebug_video_frame_done(dbg, mach);
    /* the logs are of what happens while attached */
    dbg->io_total = 0;
    if (dbg->have_write_bp)
        shadow_refresh(dbg, mach);
    osi_host_set_bus_hook(bus_hook, dbg, watch_bits());
    osi_host_set_instr_hook(instr_hook, dbg);
}

static void unhook(osidebug *dbg)
{
    osi_machine_t *mach;

    if (g_hooked == dbg)
        g_hooked = NULL;
    if (!osi_host_is_running())
        return;
    mach = osi_host_machine();
    osi_host_set_instr_hook(NULL, NULL);
    osi_host_set_bus_hook(NULL, NULL, 0);
    osi_machine_track(mach, false);
}

void osidebug_attach(osidebug *dbg)
{
    if (!dbg)
        return;
    osi_host_lock();
    pthread_mutex_lock(&dbg->lock);
    if (!atomic_load(&dbg->attached))
    {
        atomic_store(&dbg->attached, 1);
        atomic_store(&dbg->stop_req, 1);
        atomic_store(&dbg->mode, MODE_RUN);
        atomic_store(&dbg->break_pending, 0);
        hook(dbg);
    }
    bump(dbg);
    pthread_mutex_unlock(&dbg->lock);
    osi_host_unlock();
}

void osidebug_detach(osidebug *dbg)
{
    if (!dbg)
        return;
    osi_host_lock();
    pthread_mutex_lock(&dbg->lock);
    atomic_store(&dbg->attached, 0);
    atomic_store(&dbg->stop_req, 0);
    atomic_store(&dbg->mode, MODE_RUN);
    unhook(dbg);
    pthread_cond_broadcast(&dbg->cond);
    bump(dbg);
    pthread_mutex_unlock(&dbg->lock);
    osi_host_unlock();
    /* wait for the parked thread to leave the hook */
    for (int idx = 0; idx < 2000 && atomic_load(&dbg->stopped); idx++)
    {
        struct timespec tspec = { 0, 1000000L };
        nanosleep(&tspec, NULL);
    }
}

int osidebug_is_attached(osidebug *dbg)
{
    return dbg && atomic_load(&dbg->attached);
}

void osidebug_power_down(osidebug *dbg)
{
    if (!dbg)
        return;
    dbg->was_attached = atomic_load(&dbg->attached);
    osidebug_detach(dbg);
}

void osidebug_power_up(osidebug *dbg)
{
    int want;

    if (!dbg)
        return;
    /* attached across the power cycle, or attached before there was a
     * machine to hook (a window opened before the session started) */
    want = dbg->was_attached || atomic_load(&dbg->attached);
    atomic_store(&dbg->attached, 0);
    if (want)
        osidebug_attach(dbg);
    dbg->was_attached = 0;
}

symtab *osidebug_symbols(osidebug *dbg)
{
    return &dbg->syms;
}

int osidebug_is_stopped(osidebug *dbg)
{
    return dbg && atomic_load(&dbg->stopped);
}

void osidebug_stop(osidebug *dbg)
{
    if (!dbg)
        return;
    if (!atomic_load(&dbg->attached))
        osidebug_attach(dbg);
    atomic_store(&dbg->stop_req, 1);
}

/* Leave the parked state with a mode. */
static void launch(osidebug *dbg, int mode)
{
    pthread_mutex_lock(&dbg->lock);
    atomic_store(&dbg->mode, mode);
    atomic_store(&dbg->stop_req, 0);
    atomic_store(&dbg->stopped, 0);
    pthread_cond_broadcast(&dbg->cond);
    bump(dbg);
    pthread_mutex_unlock(&dbg->lock);
}

void osidebug_resume(osidebug *dbg)
{
    if (dbg && atomic_load(&dbg->stopped))
        launch(dbg, MODE_RUN);
}

int osidebug_stop_reason(osidebug *dbg, char *dst, int dstsz, int *address)
{
    int num;
    if (!dbg || !dst || dstsz <= 0)
        return 0;
    pthread_mutex_lock(&dbg->lock);
    if (atomic_load(&dbg->stopped))
    {
        num = snprintf(dst, (size_t)dstsz, "%s", dbg->reason);
        if (dbg->reason_addr >= 0 && !strchr(dbg->reason, '$') && num < dstsz)
            num += snprintf(dst + num, (size_t)(dstsz - num), " at $%04X", dbg->reason_addr);
        if (num >= dstsz)
            num = dstsz - 1;
        if (address)
            *address = dbg->reason_addr;
    }
    else
    {
        num = snprintf(dst, (size_t)dstsz, "running");
        if (address)
            *address = -1;
    }
    pthread_mutex_unlock(&dbg->lock);
    return num;
}

uint64_t osidebug_stop_serial(osidebug *dbg)
{
    return dbg ? (uint64_t)atomic_load(&dbg->stop_serial) : 0;
}

unsigned osidebug_generation(osidebug *dbg)
{
    return dbg ? atomic_load(&dbg->generation) : 0;
}

/* ---- stepping ---------------------------------------------------------------- */

void osidebug_step_n(osidebug *dbg, int num)
{
    if (!dbg || !atomic_load(&dbg->stopped))
        return;
    dbg->count = num > 0 ? num : 1;
    launch(dbg, MODE_STEP);
}

void osidebug_step(osidebug *dbg)
{
    osidebug_step_n(dbg, 1);
}

void osidebug_step_over(osidebug *dbg)
{
    osi_machine_t *mach;
    int over = 0;

    if (!dbg)
        return;
    osi_host_lock();
    mach = osidebug_machine();
    if (mach && atomic_load(&dbg->stopped))
    {
        const uint16_t pcval = mach->cpu.pc;

        /* a JSR comes back to the instruction after it with S where it was */
        if (pbyte(mach, pcval) == 0x20)
        {
            dbg->target = (uint16_t)(pcval + 3);
            dbg->target_s = mach->cpu.s;
            over = 1;
        }
    }
    osi_host_unlock();
    if (over)
        launch(dbg, MODE_OVER);
    else
        osidebug_step(dbg);
}

void osidebug_step_out(osidebug *dbg)
{
    osi_machine_t *mach;
    int good = 0;

    if (!dbg)
        return;
    osi_host_lock();
    mach = osidebug_machine();
    if (mach && atomic_load(&dbg->stopped))
    {
        /* the hook sees the instructions AFTER the one the machine is stopped
         * at, so that one is judged here */
        dbg->out_s = mach->cpu.s;
        dbg->out_prev_ret = is_ret(pbyte(mach, mach->cpu.pc));
        good = 1;
    }
    osi_host_unlock();
    if (good)
        launch(dbg, MODE_OUT);
}

void osidebug_scanline(osidebug *dbg, int num)
{
    osi_machine_t *mach;
    int good = 0;

    if (!dbg)
        return;
    osi_host_lock();
    mach = osidebug_machine();
    if (mach && atomic_load(&dbg->stopped))
    {
        dbg->last_line = osi_machine_line(mach);
        dbg->count = num > 0 ? num : 1;
        good = 1;
    }
    osi_host_unlock();
    if (good)
        launch(dbg, MODE_SCANLINE);
}

void osidebug_frame(osidebug *dbg, int num)
{
    osi_machine_t *mach;
    int good = 0;

    if (!dbg)
        return;
    osi_host_lock();
    mach = osidebug_machine();
    if (mach && atomic_load(&dbg->stopped))
    {
        dbg->target_frame = mach->frames_done + (uint64_t)(num > 0 ? num : 1);
        good = 1;
    }
    osi_host_unlock();
    if (good)
        launch(dbg, MODE_FRAME);
}

void osidebug_run_to(osidebug *dbg, uint16_t addr)
{
    if (!dbg || !atomic_load(&dbg->stopped))
        return;
    dbg->target = addr;
    launch(dbg, MODE_RUNTO);
}

/* ---- CPU ---------------------------------------------------------------------- */

static void cpu_get_locked(osi_machine_t *mach, osidebug_cpu *info)
{
    const m6502_t *cpu;

    memset(info, 0, sizeof *info);
    if (!mach)
        return;
    cpu = &mach->cpu;
    info->pc = cpu->pc;
    info->a = cpu->a;
    info->x = cpu->x;
    info->y = cpu->y;
    info->s = cpu->s;
    info->p = cpu->p;
    info->n = (cpu->p & M6502_N) != 0;
    info->v = (cpu->p & M6502_V) != 0;
    info->b = (cpu->p & M6502_B) != 0;
    info->d = (cpu->p & M6502_D) != 0;
    info->i = (cpu->p & M6502_I) != 0;
    info->z = (cpu->p & M6502_Z) != 0;
    info->c = (cpu->p & M6502_C) != 0;
    info->stack_n = cpu->s < 0xFF ? 0xFF - cpu->s : 0;
    if (info->stack_n > (int)sizeof info->stack)
        info->stack_n = (int)sizeof info->stack;
    for (int idx = 0; idx < info->stack_n; idx++)
        info->stack[idx] = pbyte(mach, (uint16_t)(0x0100 + ((cpu->s + 1 + idx) & 0xFF)));
    info->cycles = cpu->cycles;
    info->instructions = cpu->instrs;
    info->undocumented = cpu->undocumented;
    info->jammed = cpu->jammed;
    info->in_reset = mach->in_reset || mach->reset_live;
    info->irq = cpu->irq != 0;
    info->nmi = cpu->nmi;
    {
        const int line = osi_machine_line(mach);
        info->vpos = line > 255 ? 255 : line;
        info->hpos = (int)((cpu->cycles - mach->frame_start) % mach->cycles_per_line);
    }
    info->frame = (uint32_t)mach->frames_done;
    info->cpu_hz = mach->cpu_hz;
    info->machine = mach->machine;
}

void osidebug_cpu_get(osidebug *dbg, osidebug_cpu *info)
{
    (void)dbg;
    osi_host_lock();
    cpu_get_locked(osidebug_machine(), info);
    osi_host_unlock();
}

const char *osidebug_reg_name(int reg)
{
    static const char *const names[OSI_REG_COUNT] = {
        "A", "X", "Y", "S", "P", "PC", "N", "V", "B", "D", "I", "Z", "C",
    };
    return reg >= 0 && reg < OSI_REG_COUNT ? names[reg] : "?";
}

static void set_p_bit(m6502_t *cpu, unsigned bit, int val)
{
    cpu->p = (uint8_t)(val ? cpu->p | bit : cpu->p & ~bit);
}

void osidebug_cpu_set(osidebug *dbg, int reg, int val)
{
    osi_machine_t *mach;
    m6502_t *cpu;

    if (!dbg)
        return;
    osi_host_lock();
    mach = osidebug_machine();
    if (!mach || !atomic_load(&dbg->stopped))
    {
        osi_host_unlock();
        return;
    }
    cpu = &mach->cpu;
    switch (reg)
    {
    case OSI_REG_A:  cpu->a = (uint8_t)val; break;
    case OSI_REG_X:  cpu->x = (uint8_t)val; break;
    case OSI_REG_Y:  cpu->y = (uint8_t)val; break;
    case OSI_REG_S:  cpu->s = (uint8_t)val; break;
    case OSI_REG_P:  cpu->p = (uint8_t)(val | M6502_U); break;
    case OSI_REG_PC: cpu->pc = (uint16_t)val; break;
    case OSI_REG_N:  set_p_bit(cpu, M6502_N, val); break;
    case OSI_REG_V:  set_p_bit(cpu, M6502_V, val); break;
    case OSI_REG_B:  set_p_bit(cpu, M6502_B, val); break;
    case OSI_REG_D:  set_p_bit(cpu, M6502_D, val); break;
    case OSI_REG_I:  set_p_bit(cpu, M6502_I, val); break;
    case OSI_REG_Z:  set_p_bit(cpu, M6502_Z, val); break;
    case OSI_REG_C:  set_p_bit(cpu, M6502_C, val); break;
    default: break;
    }
    pthread_mutex_lock(&dbg->lock);
    dbg->cur_pc = cpu->pc;
    dbg->reason_addr = cpu->pc;
    pthread_mutex_unlock(&dbg->lock);
    osi_host_unlock();
    bump(dbg);
}

/* ---- memory ------------------------------------------------------------------- */

int osidebug_space_size(osidebug *dbg, int space)
{
    osi_machine_t *mach;
    int num = 0;

    (void)dbg;
    if (space < 0 || space > OSI_SPACE_CARD)
        return 0;
    osi_host_lock();
    mach = osidebug_machine();
    if (mach)
        num = (int)osi_machine_space_size(mach, space);
    osi_host_unlock();
    return num;
}

const char *osidebug_space_name(int space)
{
    static const char *const names[4] = { "CPU", "Screen", "Colour", "Card RAM" };
    return space >= 0 && space <= OSI_SPACE_CARD ? names[space] : "?";
}

int osidebug_read(osidebug *dbg, int space, uint32_t addr, uint8_t *dst, int num)
{
    osi_machine_t *mach;

    (void)dbg;
    if (space < 0 || space > OSI_SPACE_CARD || num <= 0)
        return 0;
    osi_host_lock();
    mach = osidebug_machine();
    if (mach)
    {
        const uint32_t size = osi_machine_space_size(mach, space);
        for (int idx = 0; idx < num; idx++)
        {
            const uint32_t adr = addr + (uint32_t)idx;
            dst[idx] = adr < size ? osi_machine_peek(mach, space, adr) : 0xff;
        }
    }
    osi_host_unlock();
    return mach ? num : 0;
}

void osidebug_write(osidebug *dbg, int space, uint32_t addr, uint8_t value)
{
    osi_machine_t *mach;

    if (!dbg || space < 0 || space > OSI_SPACE_CARD)
        return;
    osi_host_lock();
    mach = osidebug_machine();
    if (mach && addr < osi_machine_space_size(mach, space))
    {
        /* an edit is not the program's access: the pokes bypass the bus and
         * so its hooks */
        osi_machine_poke(mach, space, addr, value);
        if (dbg->have_write_bp)
        {
            if (space == OSI_SPACE_CPU)
                dbg->shadow[addr] = pbyte(mach, (uint16_t)addr);
            else
                shadow_refresh(dbg, mach);
        }
    }
    osi_host_unlock();
    if (mach)
        bump(dbg);
}

/* ---- labels ---------------------------------------------------------------------- */

int osidebug_label_address(osidebug *dbg, const char *label)
{
    int adr;
    if (!dbg)
        return -1;
    osi_host_lock();
    adr = symtab_find(&dbg->syms, label);
    osi_host_unlock();
    return adr;
}

int osidebug_address_label(osidebug *dbg, uint16_t addr, char *dst, int dstsz)
{
    const char *lab;
    int num;
    if (!dbg || !dst || dstsz <= 0)
        return 0;
    osi_host_lock();
    lab = symtab_lookup(&dbg->syms, addr, SYM_BANK_ANY);
    num = snprintf(dst, (size_t)dstsz, "%s", lab ? lab : "");
    osi_host_unlock();
    return num < dstsz ? num : dstsz - 1;
}

int osidebug_set_label(osidebug *dbg, uint16_t addr, const char *label)
{
    if (!dbg)
        return -1;
    osi_host_lock();
    symtab_remove_at(&dbg->syms, addr);
    if (label && *label)
        symtab_add(&dbg->syms, addr, SYM_BANK_ANY, label, 0);
    osi_host_unlock();
    bump(dbg);
    return 0;
}

int osidebug_load_symbols(osidebug *dbg, const char *path, char *msg, int msgsz)
{
    int num;
    if (!dbg)
        return -1;
    if (!path || !*path)
    {
        if (msg && msgsz > 0)
            snprintf(msg, (size_t)msgsz, "Choose a symbol file (.lbl, .map or a plain list).");
        return -1;
    }
    osi_host_lock();
    num = symtab_load(&dbg->syms, path, msg, msgsz);
    osi_host_unlock();
    bump(dbg);
    return num;
}

/* ---- disassembly ------------------------------------------------------------------ */

/* "JSR   $FD00": the mnemonic in a column of six, undocumented ones starred */
static void format_dasm(const m6502_dasm_t *dis, char *dst, size_t size)
{
    const char *operand = strchr(dis->text, ' ');
    char mnem[8];

    snprintf(mnem, sizeof mnem, "%s%s", (dis->flags & M6502_DASM_UNDOC) ? "*" : "", dis->mnemonic);
    if (operand)
        snprintf(dst, size, "%-6s%s", mnem, operand + 1);
    else
        snprintf(dst, size, "%s", mnem);
}

static void fill_line(osidebug *dbg, osi_machine_t *mach, uint16_t addr, osidebug_line *line, uint16_t pcval)
{
    uint8_t opbytes[3];
    m6502_dasm_t dis;
    const char *lab;

    memset(line, 0, sizeof *line);
    opbytes[0] = pbyte(mach, addr);
    opbytes[1] = pbyte(mach, (uint16_t)(addr + 1));
    opbytes[2] = pbyte(mach, (uint16_t)(addr + 2));
    m6502_dasm(addr, opbytes, &dis);
    format_dasm(&dis, line->disasm, sizeof line->disasm);
    line->length = dis.length;
    line->address = addr;
    line->is_pc = addr == pcval;
    line->has_breakpoint = dbg->map_exec[addr] != 0;
    line->bp_disabled = !line->has_breakpoint && dbg->map_exec_off[addr] != 0;
    for (int idx = 0, off = 0; idx < line->length && off < (int)sizeof line->bytes - 3; idx++)
        off += snprintf(line->bytes + off, sizeof line->bytes - (size_t)off, "%s%02X", idx ? " " : "", opbytes[idx]);
    lab = symtab_lookup(&dbg->syms, addr, SYM_BANK_ANY);
    if (lab)
        snprintf(line->label, sizeof line->label, "%s", lab);
    if (dis.target >= 0)
    {
        const char *ioname = dis.mode == M6502_AM_REL || (dis.flags & (M6502_DASM_CALL | M6502_DASM_JUMP))
                             ? NULL : osidebug_io_name((uint16_t)dis.target);
        const char *tgt = symtab_lookup(&dbg->syms, (uint16_t)dis.target, SYM_BANK_ANY);
        if (ioname)
            snprintf(line->comment, sizeof line->comment, "%s", ioname);
        else if (tgt)
            snprintf(line->comment, sizeof line->comment, "%s", tgt);
    }
}

int osidebug_disassemble(osidebug *dbg, uint16_t addr, osidebug_line *out, int max, int *pc_line)
{
    osi_machine_t *mach;
    int num = 0;

    if (pc_line)
        *pc_line = -1;
    if (!dbg)
        return 0;
    osi_host_lock();
    mach = osidebug_machine();
    if (mach)
    {
        const uint16_t pcval = mach->cpu.pc;

        while (num < max)
        {
            fill_line(dbg, mach, addr, &out[num], pcval);
            if (out[num].is_pc && pc_line)
                *pc_line = num;
            addr = (uint16_t)(addr + out[num].length);
            num++;
        }
    }
    osi_host_unlock();
    return num;
}

static int insn_len(osi_machine_t *mach, uint16_t addr)
{
    return m6502_oplen(pbyte(mach, addr));
}

static int row_address_locked(osi_machine_t *mach, uint16_t addr, int rows)
{
    if (!mach || rows == 0)
        return addr;
    if (rows > 0)
    {
        for (int idx = 0; idx < rows; idx++)
            addr = (uint16_t)(addr + insn_len(mach, addr));
        return addr;
    }
    /* Backwards: the longest run of instructions that lands exactly on
     * addr, from as far back as the rows could take. Instructions are one to
     * three bytes, so `rows` rows are at most 3 * rows back. */
    rows = -rows;
    for (int back = rows * 3; back >= 1; back--)
    {
        uint16_t starts[256];
        int count = 0;
        uint16_t adr = (uint16_t)(addr - back);
        while (count < 256)
        {
            const int dist = (uint16_t)(addr - adr);
            if (dist == 0 || dist > back)
                break;
            starts[count++] = adr;
            adr = (uint16_t)(adr + insn_len(mach, adr));
        }
        if (adr == addr && count >= rows)
            return starts[count - rows];
    }
    return (uint16_t)(addr - rows);
}

int osidebug_row_address(osidebug *dbg, uint16_t addr, int rows)
{
    int adr;
    (void)dbg;
    osi_host_lock();
    adr = row_address_locked(osidebug_machine(), addr, rows);
    osi_host_unlock();
    return adr;
}

/* ---- the I/O registers ------------------------------------------------------------ */

const char *osidebug_io_name(uint16_t addr)
{
    switch (addr)
    {
    case 0xC000: return "I/O: floppy PIA port A";
    case 0xC001: return "I/O: floppy PIA control A";
    case 0xC002: return "I/O: floppy PIA port B";
    case 0xC003: return "I/O: floppy PIA control B";
    case 0xC010: return "I/O: floppy ACIA status/control";
    case 0xC011: return "I/O: floppy ACIA data";
    case 0xC200: return "I/O: pipe GETC/PUTC";
    case 0xC201: return "I/O: pipe STATUS/CONTROL";
    case 0xC202: return "I/O: pipe TICK";
    case 0xC203: return "I/O: pipe (unused)";
    case 0xD800: return "I/O: control register";
    case 0xDF00: return "I/O: keyboard";
    case 0xF000: return "I/O: cassette ACIA status/control";
    case 0xF001: return "I/O: cassette ACIA data";
    case 0xF7C0: return "I/O: 630 tone divisor";
    case 0xF7E0: return "I/O: 630 control";
    default: return NULL;
    }
}

int osidebug_io_events(osidebug *dbg, osidebug_io_event *out, int max)
{
    int num = 0;

    if (!dbg || !out || max <= 0)
        return 0;
    osi_host_lock();
    {
        const uint64_t have = dbg->io_total < IOEV_N ? dbg->io_total : IOEV_N;
        num = have < (uint64_t)max ? (int)have : max;
        for (int idx = 0; idx < num; idx++)
            out[idx] = dbg->io_ev[(dbg->io_total - (uint64_t)num + (uint64_t)idx) % IOEV_N];
    }
    osi_host_unlock();
    return num;
}

void osidebug_io_events_clear(osidebug *dbg)
{
    if (!dbg)
        return;
    osi_host_lock();
    dbg->io_total = 0;
    osi_host_unlock();
    bump(dbg);
}

void osidebug_io_get(osidebug *dbg, osidebug_io *info)
{
    osi_machine_t *mach;

    (void)dbg;
    memset(info, 0, sizeof *info);
    osi_host_lock();
    mach = osidebug_machine();
    if (mach)
    {
        info->machine = mach->machine;
        info->row_select = mach->kbd_latch;
        memcpy(info->matrix, mach->matrix, sizeof info->matrix);
        info->reads_as = osi_machine_peek(mach, OSI_PEEK_CPU, OSI_KBD_ADDR);
        info->shift_lock = (mach->matrix[0] & 0x01) != 0;
        info->break_held = mach->reset_live;
        info->dac_on = mach->series2 ? (mach->d800 & OSI_D800_DAC) != 0 : mach->series1_dac;
        info->dac_value = mach->kbd_latch;
        info->tone_on = mach->has630 && (mach->ctl630 & OSI_630_TONE) != 0;
        info->tone_div = mach->tone_div;
        info->tone_hz = info->tone_on && mach->tone_div ? (int)(49152 / mach->tone_div) : 0;
        info->ctl630 = mach->ctl630;
        info->audio_samples = mach->cpu.cycles * OSI_AUDIO_RATE / mach->cpu_hz;
        info->acia_cr = mach->acia.cr;
        info->acia_sr = osi_acia_read(mach, 0, true);
        info->acia_rdr = mach->acia.rdr;
        info->acia_tdr = mach->acia.tdr;
        info->tape_playing = mach->acia.playing;
        info->tape_recording = mach->acia.recording;
        info->tape_pos = mach->acia.play_pos;
        info->tape_len = mach->acia.play_len;
        info->tape_recorded = mach->acia.rec_len;
        switch (mach->acia.cr & 3)
        {
        case 0: info->baud = 4800; break;
        case 1: info->baud = 300; break;
        case 2: info->baud = 75; break;
        default: info->baud = 0; break;
        }
    }
    osi_host_unlock();
}

/* ---- the FujiNet card -------------------------------------------------------------- */

void osidebug_card_get(osidebug *dbg, osidebug_card *info)
{
    osi_machine_t *mach;

    (void)dbg;
    memset(info, 0, sizeof *info);
    info->slot = -1;
    osi_host_lock();
    mach = osidebug_machine();
    if (mach && mach->card)
    {
        c1p_card_t *crd = &mach->card->card;
        const c1p_disk_t *disk = &crd->disk;
        const uint32_t now = osi_machine_card_now(mach);
        const uint8_t drive = c1p_selected(disk);
        const c1p_rev_t rev = c1p_rev(disk, now);

        info->present = 1;
        info->link_up = osi_card_link_up(mach->card);
        info->enabled = crd->settings.enabled;
        info->saved = crd->saved;
        info->forced_off = crd->forced_off;
        info->prefs = crd->settings.prefs;
        info->pia_ora = disk->ora;
        info->pia_ddra = disk->ddra;
        info->pia_cra = disk->cra;
        info->pia_orb = disk->orb;
        info->pia_ddrb = disk->ddrb;
        info->pia_crb = disk->crb;
        info->pia_in_a = c1p_port_a(disk, now);
        info->drive = drive;
        for (int num = 0; num < C1P_DRIVES; num++)
            info->track[num] = disk->cyl[num];
        info->head_loaded = !(disk->port_b & C1P_PB_HEAD_UP);
        info->writing = c1p_writing(disk);
        info->present_mask = __atomic_load_n(&disk->present, __ATOMIC_ACQUIRE);
        info->wprot_mask = __atomic_load_n(&disk->wprot, __ATOMIC_ACQUIRE);
        info->index = c1p_spinning(disk) && rev.pos < C1P_HOLE_US;
        info->rev_pos_us = rev.pos < C1P_REV_US ? rev.pos : C1P_REV_US - 1;
        if (rev.pos >= C1P_DATA_US)
        {
            const uint32_t slot = (rev.pos - C1P_DATA_US) / C1P_FRAME_US;
            info->slot = slot < C1P_SLOTS ? (int)slot : -1;
        }
        info->acia_cr = disk->acia_cr;
        info->acia_sr = c1p_acia_status(&crd->disk, now);
        info->acia_rdr = disk->rdr;
        info->track_loaded = c1p_spinning(disk);
        info->pipe_status = fuji_pipe_status(&crd->pipe);
        info->pipe_avail = (int)ring8_count(&crd->pipe.to_host);
        info->pipe_tx = (int)ring16_count(&crd->pipe.from_host);
        info->tick = fuji_pipe_tick(&crd->pipe, now);
        info->link_state = (int)crd->link.state;
    }
    osi_host_unlock();
}

int osidebug_card_info(osidebug *dbg, char *dst, int dstsz)
{
    osidebug_card crd;
    int num;

    if (!dst || dstsz <= 0)
        return 0;
    osidebug_card_get(dbg, &crd);
    if (!crd.present)
        num = snprintf(dst, (size_t)dstsz, "No FujiNet card");
    else
    {
        const int blocks = (crd.enabled & C1P_SET_RAM0 ? 1 : 0) + (crd.enabled & C1P_SET_RAM1 ? 1 : 0) +
                           (crd.enabled & C1P_SET_RAM2 ? 1 : 0);
        char ram[24];

        if (blocks == 3)
            snprintf(ram, sizeof ram, "on");
        else if (blocks == 0)
            snprintf(ram, sizeof ram, "off");
        else
            snprintf(ram, sizeof ram, "%d of 3 blocks", blocks);
        num = snprintf(dst, (size_t)dstsz, "FujiNet card: RAM %s, floppy %s, link %s; drive %c track %d",
                     ram, (crd.enabled & C1P_SET_FLOPPY) ? "on" : "off", crd.link_up ? "up" : "down",
                     crd.drive ? 'B' : 'A', crd.track[crd.drive ? 1 : 0]);
    }
    return num < dstsz ? num : dstsz - 1;
}

/* ---- FujiNet --------------------------------------------------------------------- */

int osidebug_fujinet_trace(osidebug *dbg, osidebug_fuji_packet *out, int max)
{
    int num;
    if (!dbg)
        return 0;
    pthread_mutex_lock(&dbg->fuji_lock);
    num = fujitrace_read(&dbg->fuji, out, max);
    pthread_mutex_unlock(&dbg->fuji_lock);
    return num;
}

void osidebug_fujinet_trace_clear(osidebug *dbg)
{
    if (!dbg)
        return;
    pthread_mutex_lock(&dbg->fuji_lock);
    fujitrace_clear(&dbg->fuji);
    pthread_mutex_unlock(&dbg->fuji_lock);
}

int osidebug_fujinet_state(osidebug *dbg, char *dst, int dstsz)
{
    static const char *const states[3] = { "idle", "waiting for a reply", "orphaned" };
    osidebug_card crd;
    char info[160];
    int num;

    if (!dst || dstsz <= 0)
        return 0;
    osidebug_card_get(dbg, &crd);
    if (!crd.present)
        return snprintf(dst, (size_t)dstsz, "There is no FujiNet card on J1.\n");
    osidebug_card_info(dbg, info, sizeof info);
    num = snprintf(dst, (size_t)dstsz,
        "%s\n"
        "\n"
        "Link         %s, %s\n"
        "Settings     enabled $%02X  saved $%02X  forced off $%02X  prefs $%02X\n"
        "\n"
        "Pipe         STATUS $%02X  %d byte%s waiting to read, %d queued to send, TICK $%02X\n"
        "\n"
        "Floppy       drive %c  head track A %d, B %d, C %d, D %d  %s\n"
        "             disks %s%s%s%s%s  %s%s\n"
        "             PIA ORA $%02X DDRA $%02X CRA $%02X  ORB $%02X DDRB $%02X CRB $%02X\n"
        "             ACIA CR $%02X SR $%02X RDR $%02X  %s\n",
        info,
        crd.link_up ? "up" : "down", states[crd.link_state >= 0 && crd.link_state < 3 ? crd.link_state : 0],
        crd.enabled, crd.saved, crd.forced_off, crd.prefs,
        crd.pipe_status, crd.pipe_avail, crd.pipe_avail == 1 ? "" : "s", crd.pipe_tx, crd.tick,
        'A' + crd.drive, crd.track[0], crd.track[1], crd.track[2], crd.track[3], crd.head_loaded ? "head loaded" : "head up",
        (crd.present_mask & 1) ? "A" : "", (crd.present_mask & 2) ? "B" : "",
        (crd.present_mask & 4) ? "C" : "", (crd.present_mask & 8) ? "D" : "", crd.present_mask ? "" : "none",
        crd.writing ? "writing  " : "", crd.index ? "index hole" : "",
        crd.pia_ora, crd.pia_ddra, crd.pia_cra, crd.pia_orb, crd.pia_ddrb, crd.pia_crb,
        crd.acia_cr, crd.acia_sr, crd.acia_rdr, crd.track_loaded ? "track loaded" : "no track loaded");
    return num < dstsz ? num : dstsz - 1;
}

/* ---- breakpoints ---------------------------------------------------------------- */

int osidebug_breakpoint_add(osidebug *dbg, int type, uint16_t start, uint16_t end, const char *cond)
{
    osidebug_breakpoint *brk;
    char err[96];
    int bpid;

    if (!dbg)
        return -1;
    if (type != OSIDEBUG_BP_EXEC && type != OSIDEBUG_BP_READ && type != OSIDEBUG_BP_WRITE &&
        type != OSIDEBUG_BP_ACCESS)
        return -1;
    if (cond && *cond && expr_eval(cond, NULL, NULL, err, sizeof err) != 0)
        return -1;
    if (end < start)
    {
        uint16_t swap = start;
        start = end;
        end = swap;
    }
    osi_host_lock();
    pthread_mutex_lock(&dbg->lock);
    if (dbg->nbp >= MAX_BP)
    {
        pthread_mutex_unlock(&dbg->lock);
        osi_host_unlock();
        return -1;
    }
    brk = &dbg->brks[dbg->nbp++];
    memset(brk, 0, sizeof *brk);
    brk->id = bpid = dbg->next_id++;
    brk->type = type;
    brk->start = start;
    brk->end = end;
    brk->enabled = 1;
    snprintf(brk->condition, sizeof brk->condition, "%s", cond ? cond : "");
    rebuild_locked(dbg);
    bump(dbg);
    pthread_mutex_unlock(&dbg->lock);
    osi_host_unlock();
    return bpid;
}

void osidebug_breakpoint_remove(osidebug *dbg, int bpid)
{
    if (!dbg)
        return;
    osi_host_lock();
    pthread_mutex_lock(&dbg->lock);
    for (int idx = 0; idx < dbg->nbp; idx++)
    {
        if (dbg->brks[idx].id == bpid)
        {
            memmove(&dbg->brks[idx], &dbg->brks[idx + 1], (size_t)(dbg->nbp - idx - 1) * sizeof dbg->brks[0]);
            dbg->nbp--;
            break;
        }
    }
    rebuild_locked(dbg);
    bump(dbg);
    pthread_mutex_unlock(&dbg->lock);
    osi_host_unlock();
}

void osidebug_breakpoint_enable(osidebug *dbg, int bpid, int enabled)
{
    if (!dbg)
        return;
    osi_host_lock();
    pthread_mutex_lock(&dbg->lock);
    for (int idx = 0; idx < dbg->nbp; idx++)
        if (dbg->brks[idx].id == bpid)
            dbg->brks[idx].enabled = enabled != 0;
    rebuild_locked(dbg);
    bump(dbg);
    pthread_mutex_unlock(&dbg->lock);
    osi_host_unlock();
}

int osidebug_breakpoint_list(osidebug *dbg, osidebug_breakpoint *out, int max)
{
    int num;
    if (!dbg)
        return 0;
    pthread_mutex_lock(&dbg->lock);
    num = dbg->nbp < max ? dbg->nbp : max;
    memcpy(out, dbg->brks, (size_t)num * sizeof *out);
    pthread_mutex_unlock(&dbg->lock);
    return num;
}

void osidebug_breakpoint_clear(osidebug *dbg)
{
    if (!dbg)
        return;
    osi_host_lock();
    pthread_mutex_lock(&dbg->lock);
    dbg->nbp = 0;
    rebuild_locked(dbg);
    bump(dbg);
    pthread_mutex_unlock(&dbg->lock);
    osi_host_unlock();
}

int osidebug_breakpoint_check(osidebug *dbg, uint16_t addr)
{
    return dbg && dbg->map_exec[addr] != 0;
}

int osidebug_breakpoint_toggle(osidebug *dbg, uint16_t addr)
{
    int found = -1;
    if (!dbg)
        return 0;
    pthread_mutex_lock(&dbg->lock);
    for (int idx = 0; idx < dbg->nbp; idx++)
        if (dbg->brks[idx].type == OSIDEBUG_BP_EXEC && dbg->brks[idx].start == addr && dbg->brks[idx].end == addr)
        {
            found = dbg->brks[idx].id;
            break;
        }
    pthread_mutex_unlock(&dbg->lock);
    if (found >= 0)
    {
        osidebug_breakpoint_remove(dbg, found);
        return 0;
    }
    return osidebug_breakpoint_add(dbg, OSIDEBUG_BP_EXEC, addr, addr, NULL) >= 0;
}

void osidebug_breakpoint_clear_hits(osidebug *dbg)
{
    if (!dbg)
        return;
    pthread_mutex_lock(&dbg->lock);
    for (int idx = 0; idx < dbg->nbp; idx++)
        dbg->brks[idx].hits = 0;
    bump(dbg);
    pthread_mutex_unlock(&dbg->lock);
}

/* ---- symbols -------------------------------------------------------------------- */

int osidebug_symbols_count(osidebug *dbg)
{
    int count;

    if (!dbg)
        return 0;
    osi_host_lock();
    symtab_sort(&dbg->syms);
    count = dbg->syms.n;
    osi_host_unlock();
    return count;
}

int osidebug_symbols_get(osidebug *dbg, int index, uint16_t *addr, char *name, int namesz, int *bank)
{
    int found = 0;

    if (!dbg)
        return 0;
    osi_host_lock();
    symtab_sort(&dbg->syms);
    if (index >= 0 && index < dbg->syms.n)
    {
        const sym_entry *entry = &dbg->syms.v[index];

        if (addr)
            *addr = entry->addr;
        if (name && namesz > 0)
            snprintf(name, (size_t)namesz, "%s", entry->name);
        if (bank)
            *bank = entry->bank;
        found = 1;
    }
    osi_host_unlock();
    return found;
}

typedef struct { uint16_t addr; const char *name; int index; } sym_pick;

static int sym_pick_cmp(const void *lhsp, const void *rhsp)
{
    const sym_pick *lhs = lhsp, *rhs = rhsp;
    if (lhs->addr != rhs->addr)
        return lhs->addr < rhs->addr ? -1 : 1;
    return strcasecmp(lhs->name, rhs->name);
}

static int contains_nocase(const char *hay, const char *needle)
{
    const size_t len = strlen(needle);
    if (!len)
        return 1;
    for (; *hay; hay++)
        if (!strncasecmp(hay, needle, len))
            return 1;
    return 0;
}

int osidebug_symbols_filter(osidebug *dbg, const char *text, int *out, int max)
{
    sym_pick *pick;
    int count = 0;

    if (!dbg || !out || max <= 0)
        return 0;
    osi_host_lock();
    symtab_sort(&dbg->syms);
    if (dbg->syms.n <= 0 || (pick = malloc((size_t)dbg->syms.n * sizeof *pick)) == NULL)
    {
        osi_host_unlock();
        return 0;
    }
    for (int idx = 0; idx < dbg->syms.n; idx++)
        if (contains_nocase(dbg->syms.v[idx].name, text ? text : ""))
        {
            pick[count].addr = dbg->syms.v[idx].addr;
            pick[count].name = dbg->syms.v[idx].name;
            pick[count].index = idx;
            count++;
        }
    qsort(pick, (size_t)count, sizeof *pick, sym_pick_cmp);
    if (count > max)
        count = max;
    for (int idx = 0; idx < count; idx++)
        out[idx] = pick[idx].index;
    free(pick);
    osi_host_unlock();
    return count;
}

void osidebug_clear_symbols(osidebug *dbg)
{
    if (!dbg)
        return;
    osi_host_lock();
    symtab_clear_user(&dbg->syms);
    osi_host_unlock();
    bump(dbg);
}

/* ---- trace ---------------------------------------------------------------------- */

void osidebug_trace_enable(osidebug *dbg, int enable)
{
    if (!dbg)
        return;
    if (enable)
    {
        pthread_mutex_lock(&dbg->trace_mtx);
        if (!dbg->ring)
            dbg->ring = calloc(TRACE_N, sizeof *dbg->ring);
        if (!dbg->ring)
            enable = 0;
        pthread_mutex_unlock(&dbg->trace_mtx);
    }
    atomic_store(&dbg->trace_on, enable != 0);
    bump(dbg);
}

int osidebug_trace_enabled(osidebug *dbg)
{
    return dbg && atomic_load(&dbg->trace_on);
}

/* The ring is written by the instruction hook under trace_mtx, so a reader
 * needs that lock and not the run lock. */
int osidebug_trace_read(osidebug *dbg, osidebug_trace *out, int max)
{
    int num;
    if (!dbg || max <= 0)
        return 0;
    pthread_mutex_lock(&dbg->trace_mtx);
    num = !dbg->ring ? 0 : dbg->ring_count < max ? dbg->ring_count : max;
    for (int idx = 0; idx < num; idx++)
        out[idx] = dbg->ring[(dbg->ring_head - 1 - idx + TRACE_N) % TRACE_N];
    pthread_mutex_unlock(&dbg->trace_mtx);
    return num;
}

void osidebug_trace_clear(osidebug *dbg)
{
    if (!dbg)
        return;
    pthread_mutex_lock(&dbg->trace_mtx);
    dbg->ring_head = dbg->ring_count = 0;
    pthread_mutex_unlock(&dbg->trace_mtx);
    bump(dbg);
}

int osidebug_trace_count(osidebug *dbg)
{
    int count;
    if (!dbg)
        return 0;
    pthread_mutex_lock(&dbg->trace_mtx);
    count = dbg->ring_count;
    pthread_mutex_unlock(&dbg->trace_mtx);
    return count;
}

static void trace_decode(const osidebug_trace *entry, m6502_dasm_t *dis)
{
    const uint8_t opbytes[3] = { entry->bytes[0], entry->bytes[1], entry->bytes[2] };

    m6502_dasm(entry->pc, opbytes, dis);
}

int osidebug_trace_format(const osidebug_trace *entry, char *dst, int dstsz)
{
    char text[64], bytes[16] = "";
    m6502_dasm_t dis;
    int len;

    if (!entry || !dst || dstsz <= 0)
        return 0;
    trace_decode(entry, &dis);
    format_dasm(&dis, text, sizeof text);
    for (int idx = 0, off = 0; idx < dis.length && off < (int)sizeof bytes - 3; idx++)
        off += snprintf(bytes + off, sizeof bytes - (size_t)off, "%s%02X", idx ? " " : "", entry->bytes[idx]);
    len = snprintf(dst, (size_t)dstsz, "%04X  %-8s  %-13s  A=%02X X=%02X Y=%02X S=%02X P=%02X",
                   entry->pc, bytes, text, entry->a, entry->x, entry->y, entry->s, entry->p);
    return len < dstsz ? len : dstsz - 1;
}

int osidebug_trace_match(const osidebug_trace *entry, int filter, uint16_t low, uint16_t high)
{
    m6502_dasm_t dis;

    if (!entry)
        return 0;
    if (filter == OSIDEBUG_TRACE_RANGE)
    {
        if (low > high)
        {
            uint16_t swap = low;
            low = high;
            high = swap;
        }
        return entry->pc >= low && entry->pc <= high;
    }
    if (filter == OSIDEBUG_TRACE_BRANCHES)
    {
        trace_decode(entry, &dis);
        return (dis.flags & (M6502_DASM_CALL | M6502_DASM_RET | M6502_DASM_JUMP |
                             M6502_DASM_BRANCH | M6502_DASM_BRK)) != 0;
    }
    return 1;
}

/* ---- memory search ---------------------------------------------------------------- */

static int match_at(const uint8_t *mem, uint32_t addr, const uint8_t *pat, int patlen, uint8_t mask,
                    int flags)
{
    for (int byte = 0; byte < patlen; byte++)
    {
        uint8_t have = mem[addr + (uint32_t)byte];
        uint8_t want = pat[byte];
        if (flags & OSIDEBUG_SEARCH_NOCASE)
        {
            if (have >= 'a' && have <= 'z')
                have = (uint8_t)(have - 32);
            if (want >= 'a' && want <= 'z')
                want = (uint8_t)(want - 32);
        }
        if ((have & mask) != (want & mask))
            return 0;
    }
    return 1;
}

/* One space as it reads now, side-effect free; NULL unless stopped. *size is
 * its length (0 when it has none). */
static uint8_t *snapshot_space(osidebug *dbg, int space, uint32_t *size)
{
    uint8_t *mem = NULL;
    osi_machine_t *mach;

    *size = 0;
    if (space < 0 || space > OSI_SPACE_CARD)
        return NULL;
    osi_host_lock();
    mach = osidebug_machine();
    if (mach && atomic_load(&dbg->stopped))
    {
        const uint32_t size_now = osi_machine_space_size(mach, space);

        mem = malloc(size_now ? size_now : 1);
        if (mem)
        {
            for (uint32_t pos = 0; pos < size_now; pos++)
                mem[pos] = osi_machine_peek(mach, space, pos);
            *size = size_now;
        }
    }
    osi_host_unlock();
    return mem;
}

static int search_buf(const uint8_t *mem, uint32_t size, const uint8_t *pat, int patlen,
                      uint8_t mask, int flags, uint32_t from, uint32_t upto, uint32_t *out, int max)
{
    int found = 0;
    if (size < (uint32_t)patlen)
        return 0;
    if (upto > size - (uint32_t)patlen)
        upto = size - (uint32_t)patlen;
    for (uint32_t pos = from; pos <= upto && found < max; pos++)
        if (match_at(mem, pos, pat, patlen, mask, flags))
            out[found++] = pos;
    return found;
}

int osidebug_search(osidebug *dbg, int space, const uint8_t *pat, int patlen, uint8_t mask, int flags,
                    uint32_t from, uint32_t upto, uint32_t *out, int max)
{
    uint8_t *mem;
    uint32_t size;
    int found;

    if (!dbg || !pat || patlen <= 0 || !out || max <= 0)
        return -1;
    if ((mem = snapshot_space(dbg, space, &size)) == NULL)
        return -1;
    if (from > upto)
    {
        uint32_t swap = from;
        from = upto;
        upto = swap;
    }
    found = search_buf(mem, size, pat, patlen, mask, flags, from, upto, out, max);
    free(mem);
    return found;
}

int osidebug_search_next(osidebug *dbg, int space, const uint8_t *pat, int patlen, uint8_t mask,
                         int flags, uint32_t from, int backward, uint32_t *found)
{
    uint8_t *mem;
    uint32_t size, hit = 0;
    int result = 0;

    if (!dbg || !pat || patlen <= 0 || !found)
        return -1;
    if ((mem = snapshot_space(dbg, space, &size)) == NULL)
        return -1;
    if (size >= (uint32_t)patlen)
    {
        const uint32_t last = size - (uint32_t)patlen;     /* the last START that fits */

        if (!backward)
        {
            /* after `from` to the end, then 0..from (which includes `from`) */
            if (from < last &&
                search_buf(mem, size, pat, patlen, mask, flags, from + 1, last, &hit, 1))
                result = 1;
            else if (search_buf(mem, size, pat, patlen, mask, flags, 0, from < last ? from : last,
                                &hit, 1))
                result = 1;
        }
        else
        {
            /* the nearest match before `from`, else the last one from `from` up */
            for (int pass = 0; pass < 2 && !result; pass++)
            {
                long start = pass == 0 ? (long)from - 1 : (long)last;
                long stop = pass == 0 ? 0 : (long)from;

                if (start > (long)last)
                    start = (long)last;
                for (long pos = start; pos >= stop; pos--)
                    if (match_at(mem, (uint32_t)pos, pat, patlen, mask, flags))
                    {
                        hit = (uint32_t)pos;
                        result = 1;
                        break;
                    }
            }
        }
    }
    if (result)
        *found = hit;
    free(mem);
    return result;
}

/* ---- the memory map ---------------------------------------------------------------- */

enum {
    RG_RAM, RG_OPEN, RG_CARD0, RG_CARD1, RG_CARD2, RG_CARDOFF, RG_BASIC, RG_FLOPPY, RG_FLOPOFF,
    RG_PIPE, RG_SCREEN, RG_COLOR, RG_NO630, RG_CTRL, RG_KBD, RG_ACIA, RG_TONE, RG_SYN, RG_NOCARD
};

/* Which kind of memory answers a CPU read at addr, in the order the bus
 * resolves it (the card, RAM, BASIC, the monitor, then the board's own). */
static int region_class(const osi_machine_t *mach, unsigned addr)
{
    if (mach->card && addr >= C1P_RAM_BASE && addr < C1P_RAM_BASE + C1P_RAM_SIZE)
    {
        const unsigned block = (addr - C1P_RAM_BASE) / C1P_RAM_BLOCK;
        return c1p_on(&mach->card->card, (uint8_t)(C1P_SET_RAM0 << block)) ? RG_CARD0 + (int)block
                                                                         : RG_CARDOFF;
    }
    if (mach->card && (addr & 0xFF00) == C1P_IO_PAGE)
        return c1p_on(&mach->card->card, C1P_SET_FLOPPY) ? RG_FLOPPY : RG_FLOPOFF;
    if (mach->card && (addr & 0xFFFC) == C1P_PIPE_BASE)
        return RG_PIPE;
    if (addr < mach->ram_size)
        return RG_RAM;
    if (addr >= 0xA000 && addr < 0xC000)
        return RG_BASIC;
    if (addr >= 0xF800)
        return RG_SYN;
    if (addr >= OSI_VRAM_BASE && addr < OSI_CRAM_BASE)
        return RG_SCREEN;
    if (addr >= OSI_CRAM_BASE && addr < OSI_CTRL_ADDR)
        return mach->has630 ? RG_COLOR : RG_NO630;
    if (addr == OSI_CTRL_ADDR && mach->series2)
        return RG_CTRL;
    if (addr == OSI_KBD_ADDR)
        return RG_KBD;
    if (addr == OSI_ACIA_ADDR || addr == OSI_ACIA_ADDR + 1)
        return RG_ACIA;
    if (mach->has630 && (addr == OSI_TONE_ADDR || addr == OSI_630CTL_ADDR))
        return RG_TONE;
    return mach->card || addr < 0x2000 || addr >= 0x8000 ? RG_OPEN : RG_NOCARD;
}

static void region_describe(const osi_machine_t *mach, int cls, osidebug_region *out)
{
    out->readable = 1;
    out->writable = 0;
    switch (cls)
    {
    case RG_RAM:
        out->writable = 1;
        snprintf(out->name, sizeof out->name, "RAM %uK", mach->ram_size >> 10);
        break;
    case RG_CARD0: case RG_CARD1: case RG_CARD2:
        out->writable = 1;
        snprintf(out->name, sizeof out->name, "card RAM block %d", cls - RG_CARD0 + 1);
        break;
    case RG_CARDOFF:
        out->readable = 0;
        snprintf(out->name, sizeof out->name, "open bus (card RAM off)");
        break;
    case RG_BASIC:
        snprintf(out->name, sizeof out->name, "BASIC");
        break;
    case RG_FLOPPY:
        out->writable = 1;
        snprintf(out->name, sizeof out->name, "floppy PIA");
        break;
    case RG_FLOPOFF:
        out->readable = 0;
        snprintf(out->name, sizeof out->name, "open bus (floppy off)");
        break;
    case RG_PIPE:
        out->writable = 1;
        snprintf(out->name, sizeof out->name, "pipe");
        break;
    case RG_SCREEN:
        out->writable = 1;
        snprintf(out->name, sizeof out->name, "screen");
        break;
    case RG_COLOR:
        out->writable = 1;
        snprintf(out->name, sizeof out->name, "colour (630)");
        break;
    case RG_NO630:
        out->readable = 0;
        snprintf(out->name, sizeof out->name, "open bus (no 630)");
        break;
    case RG_CTRL:
        out->readable = 0;
        out->writable = 1;
        snprintf(out->name, sizeof out->name, "control $D800");
        break;
    case RG_KBD:
        out->writable = 1;
        snprintf(out->name, sizeof out->name, "keyboard");
        break;
    case RG_ACIA:
        out->writable = 1;
        snprintf(out->name, sizeof out->name, "cassette ACIA");
        break;
    case RG_TONE:
        out->writable = 1;
        snprintf(out->name, sizeof out->name, "630 tone");
        break;
    case RG_SYN:
        snprintf(out->name, sizeof out->name, "SYN600");
        break;
    case RG_NOCARD:
        out->readable = 0;
        snprintf(out->name, sizeof out->name, "open bus (no card)");
        break;
    default:
        out->readable = 0;
        snprintf(out->name, sizeof out->name, "open bus");
        break;
    }
}

int osidebug_memory_map(osidebug *dbg, osidebug_region *out, int max)
{
    osi_machine_t *mach;
    int count = 0;
    unsigned run_lo = 0;
    int cur;

    if (!dbg || !out || max <= 0)
        return 0;
    osi_host_lock();
    mach = osidebug_machine();
    if (!mach)
    {
        osi_host_unlock();
        return 0;
    }
    cur = region_class(mach, 0);
    for (unsigned addr = 1; addr <= CPU_SIZE; addr++)
    {
        const int cls = addr < CPU_SIZE ? region_class(mach, addr) : -1;

        if (cls == cur)
            continue;
        if (count < max)
        {
            out[count].low = (uint16_t)run_lo;
            out[count].high = (uint16_t)(addr - 1);
            region_describe(mach, cur, &out[count]);
            count++;
        }
        run_lo = addr;
        cur = cls;
    }
    osi_host_unlock();
    return count;
}

/* ---- files ------------------------------------------------------------------------ */

static int fail_msg(char *msg, int msgsz, const char *text, const char *arg, const char *tail)
{
    if (msg && msgsz > 0)
        snprintf(msg, (size_t)msgsz, "%s%s%s", text, arg ? arg : "", tail ? tail : "");
    return -1;
}

static int write_bytes(const char *path, const uint8_t *data, size_t num, char *msg, int msgsz)
{
    FILE *file = fopen(path, "wb");
    if (!file || fwrite(data, 1, num, file) != num)
    {
        if (file)
            fclose(file);
        return fail_msg(msg, msgsz, "Cannot write ", path, NULL);
    }
    fclose(file);
    if (msg && msgsz > 0)
        snprintf(msg, (size_t)msgsz, "Saved %zu bytes to %s", num, path);
    return 0;
}

static int write_ppm(const char *path, const uint32_t *pixels, int wid, int hgt, char *msg, int msgsz)
{
    FILE *file = fopen(path, "wb");

    if (!file)
        return fail_msg(msg, msgsz, "Cannot write ", path, NULL);
    fprintf(file, "P6\n%d %d\n255\n", wid, hgt);
    for (int idx = 0; idx < wid * hgt; idx++)
    {
        uint8_t rgb[3] = { (uint8_t)(pixels[idx] >> 16), (uint8_t)(pixels[idx] >> 8), (uint8_t)pixels[idx] };
        fwrite(rgb, 1, 3, file);
    }
    fclose(file);
    if (msg && msgsz > 0)
        snprintf(msg, (size_t)msgsz, "Saved %s", path);
    return 0;
}

static void save_regs(osidebug *dbg, osi_machine_t *mach, FILE *file)
{
    osidebug_cpu cpu;
    char buf[4096];

    cpu_get_locked(mach, &cpu);
    fprintf(file, "PC=%04X A=%02X X=%02X Y=%02X S=%02X P=%02X [%c%c-%c%c%c%c%c]%s%s\n", cpu.pc, cpu.a, cpu.x,
            cpu.y, cpu.s, cpu.p, cpu.n ? 'N' : 'n', cpu.v ? 'V' : 'v', cpu.b ? 'B' : 'b', cpu.d ? 'D' : 'd',
            cpu.i ? 'I' : 'i', cpu.z ? 'Z' : 'z', cpu.c ? 'C' : 'c', cpu.jammed ? "  JAMMED" : "",
            cpu.in_reset ? "  IN RESET" : "");
    fprintf(file, "cycles=%llu instructions=%llu undocumented=%llu frame=%u line=%d cycle=%d cpu=%u Hz\n",
            (unsigned long long)cpu.cycles, (unsigned long long)cpu.instructions,
            (unsigned long long)cpu.undocumented, cpu.frame, cpu.vpos, cpu.hpos, cpu.cpu_hz);
    osidebug_text_stack(dbg, buf, sizeof buf);
    fputs(buf, file);
    osidebug_text_video(dbg, buf, sizeof buf);
    fputs(buf, file);
    osidebug_text_keys(dbg, buf, sizeof buf);
    fputs(buf, file);
    osidebug_text_sound(dbg, buf, sizeof buf);
    fputs(buf, file);
    osidebug_text_tape(dbg, buf, sizeof buf);
    fputs(buf, file);
    osidebug_text_card(dbg, buf, sizeof buf);
    fputs(buf, file);
}

static int save_locked(osidebug *dbg, osi_machine_t *mach, const char *kind, const char *path,
                       char *msg, int msgsz)
{
    if (!dbg || !mach || !kind || !path)
        return fail_msg(msg, msgsz, "The machine is not running.", NULL, NULL);
    if (!strcmp(kind, "mem") || !strcmp(kind, "vram") || !strcmp(kind, "color") ||
        !strcmp(kind, "card"))
    {
        const int space = !strcmp(kind, "mem") ? OSI_PEEK_CPU : !strcmp(kind, "vram") ? OSI_PEEK_VRAM
                        : !strcmp(kind, "color") ? OSI_PEEK_COLOR : OSI_PEEK_CARD;
        const uint32_t size = osi_machine_space_size(mach, space);
        uint8_t *buf = malloc(size);
        int res;

        if (!buf)
            return fail_msg(msg, msgsz, "Out of memory.", NULL, NULL);
        for (uint32_t idx = 0; idx < size; idx++)
            buf[idx] = osi_machine_peek(mach, space, idx);
        res = write_bytes(path, buf, size, msg, msgsz);
        free(buf);
        return res;
    }
    if (!strcmp(kind, "screen"))
        return write_ppm(path, mach->fb, mach->fb_w, mach->fb_h, msg, msgsz);
    if (!strcmp(kind, "raster"))
    {
        osidebug_frame_copy *frmcopy = &dbg->frame;
        return write_ppm(path, frmcopy->valid ? frmcopy->raster : mach->raster, OSI_RASTER_W, OSI_RASTER_H, msg, msgsz);
    }
    if (!strcmp(kind, "text"))
    {
        char text[4096];
        osi_host_screen_text(text, sizeof text);
        return write_bytes(path, (const uint8_t *)text, strlen(text), msg, msgsz);
    }
    if (!strcmp(kind, "dis") || !strcmp(kind, "regs"))
    {
        FILE *file = fopen(path, "w");
        if (!file)
            return fail_msg(msg, msgsz, "Cannot write ", path, NULL);
        if (!strcmp(kind, "dis"))
        {
            const uint16_t pcval = mach->cpu.pc;
            unsigned adr = 0;
            while (adr < CPU_SIZE)
            {
                const int cls = region_class(mach, adr);
                osidebug_line line;

                /* RAM and ROM only: the registers and open bus are not code */
                if (cls != RG_RAM && cls != RG_CARD0 && cls != RG_CARD1 && cls != RG_CARD2 &&
                    cls != RG_BASIC && cls != RG_SYN)
                {
                    adr++;
                    continue;
                }
                fill_line(dbg, mach, (uint16_t)adr, &line, pcval);
                if (line.label[0])
                    fprintf(file, "%s:\n", line.label);
                fprintf(file, "  %04X  %-9s %-16s%s%s\n", line.address, line.bytes, line.disasm,
                        line.comment[0] ? "; " : "", line.comment);
                adr += (unsigned)line.length;
            }
        }
        else
            save_regs(dbg, mach, file);
        fclose(file);
        if (msg && msgsz > 0)
            snprintf(msg, (size_t)msgsz, "Saved %s", path);
        return 0;
    }
    return fail_msg(msg, msgsz, "Unknown save kind ", kind,
                    " (dis, mem, vram, color, card, screen, raster, text, regs)");
}

int osidebug_save(osidebug *dbg, const char *kind, const char *path, char *msg, int msgsz)
{
    int res;
    osi_host_lock();
    res = save_locked(dbg, osidebug_machine(), kind, path, msg, msgsz);
    osi_host_unlock();
    return res;
}
