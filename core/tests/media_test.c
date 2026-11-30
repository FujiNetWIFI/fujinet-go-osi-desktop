/*
 * media_test -- Import Disk to SD and where a dropped file goes (core/src/
 * media.c), no machine: a .65d lands in the SD folder byte for byte, a file
 * that is not whole 2304-byte tracks is refused, an osiemu .os5 becomes the
 * .65d it was made from (the bit stream written here the way the firmware's
 * mk65d.py os5 writes it), a zip of one disk is unpacked under the entry's
 * name, and anything else is copied to SD.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "osisession.h"
#include "test_tmpdir.h"
#include "test_zip.h"

#define TRACK 2304
#define TRACKS 40
#define OS5_TRACK 0x0D00
#define SLOTS 2208
#define HOLE_BITS 687
#define LEAD_BITS 22

static int failures;
static void check(int ok, const char *what)
{
    if (!ok)
    {
        printf("FAIL: %s\n", what);
        failures++;
    }
}

static void put(const char *path, const uint8_t *buf, size_t len)
{
    FILE *f = fopen(path, "wb");
    fwrite(buf, 1, len, f);
    fclose(f);
}

static uint8_t *get(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    *len = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc(*len ? *len : 1);
    if (fread(buf, 1, *len, f) != *len)
        *len = 0;
    fclose(f);
    return buf;
}

static void put_bit(uint8_t *bits, int pos, int v)
{
    uint8_t mask = (uint8_t)(0x80 >> (pos & 7));
    if (v)
        bits[pos >> 3] |= mask;
    else
        bits[pos >> 3] &= (uint8_t)~mask;
}

int main(void)
{
    char dir[512], data[600], path[700], dest[1024];
    test_tmpdir(dir, sizeof dir, "media");
    snprintf(data, sizeof data, "%s/data", dir);
    osisession_paths paths = {dir, data, "", NULL};
    osisession *s = osisession_new(&paths);

    check(osisession_media_is_disk("x/OS65D33.65D"), ".65D is a disk");
    check(osisession_media_is_disk("a.os5") && osisession_media_is_disk("a.zip"), ".os5 and .zip too");
    check(osisession_media_is_tape("prog.bas") && osisession_media_is_tape("mon.lod"),
          ".bas and .lod are tapes");
    check(!osisession_media_is_disk("prog.bas") && !osisession_media_is_tape("a.65d"), "not both");

    /* a .65d, byte for byte */
    uint8_t *img = malloc(TRACK * TRACKS);
    for (int i = 0; i < TRACK * TRACKS; i++)
        img[i] = (uint8_t)(i * 7 + i / TRACK);
    for (int t = 0; t < TRACKS; t++)
        memset(img + t * TRACK + SLOTS, 0, TRACK - SLOTS);   /* the slots a track never plays */
    snprintf(path, sizeof path, "%s/disk.65d", dir);
    put(path, img, TRACK * TRACKS);
    check(osisession_import_disk_to_sd(s, path, dest, sizeof dest) == 0, "a .65d imports");
    size_t len = 0;
    uint8_t *got = get(dest, &len);
    check(got && len == TRACK * TRACKS && !memcmp(got, img, len), "byte for byte");
    check(strstr(dest, "/SD/disk.65d") != NULL, "into the SD folder");
    free(got);

    /* not whole tracks */
    snprintf(path, sizeof path, "%s/short.65d", dir);
    put(path, img, TRACK * 2 + 5);
    check(osisession_import_disk_to_sd(s, path, dest, sizeof dest) != 0, "a broken .65d is refused");
    check(strstr(osisession_last_error(s), "2304") != NULL, "and says why");

    /* an osiemu bit stream of the same disk */
    size_t os5_len = 256 + (size_t)TRACKS * OS5_TRACK;
    uint8_t *os5 = malloc(os5_len);
    memset(os5, 0xFF, os5_len);
    memcpy(os5, "OSIDISKBITSTREAM\x01\x00\x01", 19);
    for (int t = 0; t < TRACKS; t++)
    {
        uint8_t *bits = os5 + 256 + (size_t)t * OS5_TRACK;
        for (int slot = 0; slot < SLOTS; slot++)
        {
            uint8_t v = img[t * TRACK + slot];
            int pos = HOLE_BITS + LEAD_BITS + slot * 11, parity = 0;
            put_bit(bits, pos, 0);
            for (int b = 0; b < 8; b++)
            {
                put_bit(bits, pos + 1 + b, (v >> b) & 1);
                parity ^= (v >> b) & 1;
            }
            put_bit(bits, pos + 9, parity);
            put_bit(bits, pos + 10, 1);
        }
    }
    snprintf(path, sizeof path, "%s/emu.os5", dir);
    put(path, os5, os5_len);
    check(osisession_import_disk_to_sd(s, path, dest, sizeof dest) == 0, "an .os5 imports");
    check(strstr(dest, "/SD/emu.65d") != NULL, "as a .65d");
    got = get(dest, &len);
    check(got && len == TRACK * TRACKS && !memcmp(got, img, len), "the frames packed from byte 0");
    free(got);

    /* a zip of one */
    const char *names[] = {"games/STUD.65D"};
    const uint8_t *datas[] = {img};
    const uint32_t sizes[] = {TRACK * TRACKS};
    snprintf(path, sizeof path, "%s/stud.zip", dir);
    check(test_zip_write(path, 1, names, datas, sizes), "a zip written");
    check(osisession_import_disk_to_sd(s, path, dest, sizeof dest) == 0, "a zip of one imports");
    check(strstr(dest, "/SD/STUD.65D") != NULL, "under the entry's name");

    /* anything else goes to SD as it is */
    snprintf(path, sizeof path, "%s/notes.txt.gz", dir);
    put(path, (const uint8_t *)"hello", 5);
    check(osisession_import_media(s, path, dest, sizeof dest) == 0, "other files are copied");
    check(strstr(dest, "/SD/notes.txt.gz") != NULL, "to SD");

    /* a tape needs a running C1P */
    snprintf(path, sizeof path, "%s/prog.bas", dir);
    put(path, (const uint8_t *)"10 PRINT 1\n", 11);
    check(osisession_import_media(s, path, dest, sizeof dest) != 0, "no tape without a machine");

    free(img);
    free(os5);
    osisession_free(s);
    printf("media_test: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
