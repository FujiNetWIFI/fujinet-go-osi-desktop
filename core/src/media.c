/*
 * media.c -- disks into FujiNet's SD folder, the cassette, and where a
 * dropped file goes.
 *
 * The C1P's disks are the FujiNet's: CONFIG mounts an image from a host (the
 * SD folder is the first) on the card's drive A or B. Import Disk to SD puts
 * one there:
 *   - a .65d as it is: OS-65D's layout, 1 to 80 tracks of 2304 bytes (the
 *     firmware's OSIDisk reads it, the card's 610 floppy plays it);
 *   - an osiemu .os5 (a 40-track 5.25" bit stream) converted to .65d, the
 *     frames of each track packed from byte 0, as the firmware's
 *     pico/osic1p/tools/mk65d.py from-os5 does;
 *   - a zip holding one of those.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "session_internal.h"
#include "host.h"
#include "zipread.h"

#define TRACK      2304
#define MAX_TRACKS 80
#define DISK_MAX   (TRACK * MAX_TRACKS)
#define OS5_TRACK  0x0D00
#define OS5_TRACKS 40
#define OS5_MAX    (256 * 4 + OS5_TRACK * 80)
#define TAPE_MAX   (1u << 20)
#define REV_BITS   25000
#define FRAME_BITS 11

static const char *const k_disk_exts[] = {".65d", ".os5", NULL};
static const char *const k_tape_exts[] = {".bas", ".lod", ".txt", NULL};

static const char *base_name(const char *path)
{
    const char *b = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\')
            b = p + 1;
    return b;
}

static int ext_is(const char *path, const char *const *exts)
{
    const char *dot = strrchr(base_name(path), '.');
    if (!dot)
        return 0;
    for (int i = 0; exts[i]; i++)
        if (!strcasecmp(dot, exts[i]))
            return 1;
    return 0;
}

static int is_zip(const char *path)
{
    const char *dot = strrchr(base_name(path), '.');
    return dot && !strcasecmp(dot, ".zip");
}

static uint8_t *read_whole(const char *path, uint32_t max, uint32_t *len, char *why, int whysz)
{
    FILE *f = fopen(path, "rb");
    if (!f)
    {
        snprintf(why, (size_t)whysz, "%s: %s", path, strerror(errno));
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || (uint32_t)size > max)
    {
        fclose(f);
        snprintf(why, (size_t)whysz, "%s is too big", base_name(path));
        return NULL;
    }
    uint8_t *buf = malloc(size ? (size_t)size : 1);
    if (!buf || fread(buf, 1, (size_t)size, f) != (size_t)size)
    {
        free(buf);
        fclose(f);
        snprintf(why, (size_t)whysz, "%s: read failed", base_name(path));
        return NULL;
    }
    fclose(f);
    *len = (uint32_t)size;
    return buf;
}

uint8_t *session_read_file(const char *path, const char *const *exts, uint32_t max,
                           uint32_t *len, char *entry_name, int namesz, char *why, int whysz)
{
    if (entry_name && namesz > 0)
        snprintf(entry_name, (size_t)namesz, "%s", base_name(path));
    if (!is_zip(path))
        return read_whole(path, max, len, why, whysz);

    zipread *z = zipread_open(path);
    if (!z)
    {
        snprintf(why, (size_t)whysz, "%s is not a zip this app can read", base_name(path));
        return NULL;
    }
    int found = -1, count = 0;
    for (int i = 0; i < zipread_count(z); i++)
    {
        const char *name = zipread_name(z, i);
        if (name && ext_is(name, exts))
        {
            found = i;
            count++;
        }
    }
    if (count != 1)
    {
        zipread_close(z);
        snprintf(why, (size_t)whysz, count ? "%s holds more than one image" : "%s holds no image",
                 base_name(path));
        return NULL;
    }
    if (entry_name && namesz > 0)
        snprintf(entry_name, (size_t)namesz, "%s", base_name(zipread_name(z, found)));
    uint32_t got = 0;
    uint8_t *buf = NULL;
    int bad = zipread_extract(z, found, &buf, &got, max);
    zipread_close(z);
    if (bad || !buf)
    {
        snprintf(why, (size_t)whysz, "%s: the image is damaged or too big", base_name(path));
        return NULL;
    }
    *len = got;
    return buf;
}

/* ---- .os5 -> .65d (mk65d.py from-os5) ---- */

static int get_bit(const uint8_t *bits, uint32_t pos)
{
    return (bits[pos >> 3] >> (7 - (pos & 7))) & 1;
}

static uint8_t *os5_to_65d(const uint8_t *raw, uint32_t len, uint32_t *out_len, char *why,
                           int whysz)
{
    if (len < 19 || memcmp(raw, "OSIDISKBITSTREAM", 16) || raw[16] != 1 || raw[17] != 0)
    {
        snprintf(why, (size_t)whysz, "not a 40-track 5.25\" osiemu image");
        return NULL;
    }
    const uint32_t first = (uint32_t)raw[18] * 256;
    if (first + (uint32_t)OS5_TRACKS * OS5_TRACK > len)
    {
        snprintf(why, (size_t)whysz, "the osiemu image is short");
        return NULL;
    }
    uint8_t *out = calloc(OS5_TRACKS, TRACK);
    if (!out)
    {
        snprintf(why, (size_t)whysz, "out of memory");
        return NULL;
    }
    for (int t = 0; t < OS5_TRACKS; t++)
    {
        const uint8_t *bits = raw + first + (uint32_t)t * OS5_TRACK;
        uint8_t *dst = out + t * TRACK;
        int n = 0;
        for (uint32_t pos = 0; pos + FRAME_BITS <= REV_BITS;)
        {
            if (get_bit(bits, pos))
            {
                pos++;
                continue;
            }
            uint8_t v = 0;
            for (int i = 0; i < 8; i++)
                v |= (uint8_t)(get_bit(bits, pos + 1 + (uint32_t)i) << i);
            if (n >= TRACK)
            {
                free(out);
                snprintf(why, (size_t)whysz, "track %d has more than %d bytes", t, TRACK);
                return NULL;
            }
            dst[n++] = v;
            pos += FRAME_BITS;
        }
    }
    *out_len = OS5_TRACKS * TRACK;
    return out;
}

/* ---- the SD folder ---- */

static int write_file(const char *path, const uint8_t *buf, uint32_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    int ok = fwrite(buf, 1, len, f) == len;
    ok &= fclose(f) == 0;
    return ok ? 0 : -1;
}

int osisession_media_is_disk(const char *path)
{
    return path && (ext_is(path, k_disk_exts) || is_zip(path));
}

int osisession_media_is_tape(const char *path)
{
    return path && ext_is(path, k_tape_exts);
}

int osisession_import_disk_to_sd(osisession *s, const char *src_path, char *dest_out, int dest_sz)
{
    char why[256], entry[256];
    uint32_t len = 0;

    if (!s->fujinet_sd[0])
        paths_provision_fujinet(s);
    if (!s->fujinet_sd[0])
    {
        session_set_error(s, "FujiNet's SD folder is not there (is FujiNet installed?)");
        return -1;
    }
    paths_mkdir_p(s->fujinet_sd);
    uint8_t *img = session_read_file(src_path, k_disk_exts, OS5_MAX > DISK_MAX ? OS5_MAX : DISK_MAX,
                                     &len, entry, sizeof entry, why, sizeof why);
    if (!img)
    {
        session_set_error(s, "%s", why);
        return -1;
    }
    char name[256];
    snprintf(name, sizeof name, "%s", entry);
    char *dot = strrchr(name, '.');
    if (dot && !strcasecmp(dot, ".os5"))
    {
        uint32_t out_len = 0;
        uint8_t *conv = os5_to_65d(img, len, &out_len, why, sizeof why);
        free(img);
        if (!conv)
        {
            session_set_error(s, "%s: %s", entry, why);
            return -1;
        }
        img = conv;
        len = out_len;
        strcpy(dot, ".65d");
    }
    if (len == 0 || len % TRACK || len > DISK_MAX)
    {
        free(img);
        session_set_error(s,
                          "%s is not a .65d disk: it must be whole tracks of %d bytes, "
                          "1 to %d of them",
                          entry, TRACK, MAX_TRACKS);
        return -1;
    }
    char dest[OSI_PATH_MAX];
    snprintf(dest, sizeof dest, "%s/%s", s->fujinet_sd, name);
    int rc = write_file(dest, img, len);
    free(img);
    if (rc != 0)
    {
        session_set_error(s, "cannot write %s", dest);
        return -1;
    }
    if (dest_out && dest_sz > 0)
        snprintf(dest_out, (size_t)dest_sz, "%s", dest);
    return 0;
}

static int copy_to_sd(struct osisession *s, const char *src, char *dest_out, int dest_sz)
{
    char why[256];
    uint32_t len = 0;
    uint8_t *buf = read_whole(src, 64u << 20, &len, why, sizeof why);
    if (!buf)
    {
        session_set_error(s, "%s", why);
        return -1;
    }
    char dest[OSI_PATH_MAX];
    snprintf(dest, sizeof dest, "%s/%s", s->fujinet_sd, base_name(src));
    int rc = write_file(dest, buf, len);
    free(buf);
    if (rc != 0)
    {
        session_set_error(s, "cannot write %s", dest);
        return -1;
    }
    if (dest_out && dest_sz > 0)
        snprintf(dest_out, (size_t)dest_sz, "%s", dest);
    return 0;
}

int osisession_import_media(osisession *s, const char *src_path, char *dest_out, int dest_sz)
{
    if (osisession_media_is_tape(src_path))
    {
        if (osisession_tape_play(s, src_path) != 0)
            return -1;
        if (dest_out && dest_sz > 0)
            snprintf(dest_out, (size_t)dest_sz, "%s", src_path);
        return 0;
    }
    if (osisession_media_is_disk(src_path))
        return osisession_import_disk_to_sd(s, src_path, dest_out, dest_sz);
    if (!s->fujinet_sd[0])
        paths_provision_fujinet(s);
    if (!s->fujinet_sd[0])
    {
        session_set_error(s, "FujiNet's SD folder is not there");
        return -1;
    }
    return copy_to_sd(s, src_path, dest_out, dest_sz);
}

/* ---- the cassette ---- */

int osisession_tape_play(osisession *s, const char *path)
{
    char why[256];
    uint32_t len = 0;
    if (!s->running)
    {
        session_set_error(s, "the C1P is not running");
        return -1;
    }
    uint8_t *raw = read_whole(path, TAPE_MAX, &len, why, sizeof why);
    if (!raw)
    {
        session_set_error(s, "%s", why);
        return -1;
    }
    /* line ends become RETURN: CR LF, LF and CR alike */
    uint8_t *tape = malloc(len + 1);
    uint32_t n = 0;
    if (!tape)
    {
        free(raw);
        session_set_error(s, "out of memory");
        return -1;
    }
    for (uint32_t i = 0; i < len; i++)
    {
        if (raw[i] == '\r' && i + 1 < len && raw[i + 1] == '\n')
            continue;
        tape[n++] = raw[i] == '\n' ? '\r' : raw[i];
    }
    free(raw);
    osi_host_tape_play(tape, n);
    free(tape);
    return 0;
}

void osisession_tape_record(osisession *s)
{
    if (s->running)
        osi_host_tape_record();
}

void osisession_tape_stop(osisession *s)
{
    if (s->running)
        osi_host_tape_stop();
}

int osisession_tape_save(osisession *s, const char *path)
{
    uint32_t len = 0;
    uint8_t *rec = s->running ? osi_host_tape_take(&len) : NULL;
    FILE *f = fopen(path, "wb");
    if (!f)
    {
        free(rec);
        session_set_error(s, "cannot write %s: %s", path, strerror(errno));
        return -1;
    }
    for (uint32_t i = 0; i < len; i++)
    {
        if (rec[i] == 0)
            continue;                   /* SAVE pads lines with NULs */
        if (rec[i] == '\r')
            fputc('\n', f);
        else if (rec[i] != '\n')        /* the LF after a CR */
            fputc(rec[i], f);
    }
    free(rec);
    if (fclose(f) != 0)
    {
        session_set_error(s, "cannot write %s", path);
        return -1;
    }
    return 0;
}

void osisession_tape_state(osisession *s, osi_tape_state *out)
{
    memset(out, 0, sizeof *out);
    if (!s->running)
        return;
    bool playing, recording;
    osi_host_tape_state(&playing, &recording, &out->pos, &out->len, &out->recorded);
    out->playing = playing;
    out->recording = recording;
}
