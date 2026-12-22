/*
 * provision_test -- the FujiNet runtime tree the app keeps for the user
 * (core/src/paths.c): a first run copies fnconfig.ini, data/ and SD/; every
 * later start brings data/ up to the runtime's copy, file by file, except a
 * file the user (or the runtime, saving the settings) has changed since it was
 * placed; with no manifest yet (an install from v0.1.0), a file is replaced
 * only when it is one v0.1.0 shipped, which this test cannot make, so here
 * the unknown file is kept.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "session_internal.h"
#include "test_tmpdir.h"

static int failures;
static void check(int ok, const char *what)
{
    if (!ok) {
        printf("FAIL: %s\n", what);
        failures++;
    }
}

static void put(const char *root, const char *rel, const char *text)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    FILE *file = fopen(path, "wb");
    if (!file) {
        printf("FAIL: cannot write %s\n", path);
        failures++;
        return;
    }
    fputs(text, file);
    fclose(file);
}

/* 1 when root/rel holds exactly `text`. */
static int holds(const char *root, const char *rel, const char *text)
{
    char path[1024], buf[256];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    FILE *file = fopen(path, "rb");
    if (!file)
        return 0;
    size_t got = fread(buf, 1, sizeof buf - 1, file);
    fclose(file);
    buf[got] = 0;
    return !strcmp(buf, text);
}

static int exists(const char *root, const char *rel)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    FILE *file = fopen(path, "rb");
    if (file)
        fclose(file);
    return file != NULL;
}

static void remove_rel(const char *root, const char *rel)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    remove(path);
}

static void make_dir(const char *root, const char *rel)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    test_mkdir(path);
}

int main(void)
{
    char dir[512], config[600], data[600], assets[600], user[700];
    test_tmpdir(dir, sizeof dir, "provision");
    snprintf(config, sizeof config, "%s/config", dir);
    snprintf(data, sizeof data, "%s/data", dir);
    snprintf(assets, sizeof assets, "%s/assets", dir);
    snprintf(user, sizeof user, "%s/fujinet", data);

    /* The runtime as built: fnconfig.ini, data/ (CONFIG's disk, the flash's
     * settings, the web UI, the CA bundle), SD/. */
    test_mkdir(assets);
    make_dir(assets, "data");
    make_dir(assets, "data/www");
    make_dir(assets, "SD");
    put(assets, "fnconfig.ini", "[Host1]\nname=SD\n");
    put(assets, "data/autorun.65d", "CONFIG 2");
    put(assets, "data/fnconfig.ini", "flash 2");
    put(assets, "data/www/index.html", "web 2");
    put(assets, "data/ca.pem", "ca 2");
    put(assets, "SD/--- FujiNet SD Card ---", "");

    /* No library is loaded: any name lets provisioning run. */
    osisession_paths paths = {config, data, "provision-test-no-library", assets};
    osisession *s = osisession_new(&paths);
    check(s != NULL, "session");
    if (!s)
        return 1;

    /* First run: everything is copied and recorded. */
    check(paths_provision_fujinet(s) == 0, "first run provisions");
    check(holds(user, "fnconfig.ini", "[Host1]\nname=SD\n"), "first run: fnconfig.ini");
    check(holds(user, "data/autorun.65d", "CONFIG 2"), "first run: CONFIG's disk");
    check(holds(user, "data/www/index.html", "web 2"), "first run: a file in a data/ folder");
    check(exists(user, "SD/--- FujiNet SD Card ---"), "first run: SD/");
    check(exists(user, "manifest.txt"), "first run: the manifest");

    /* The user's own changes: hosts in fnconfig.ini, the settings saved to
     * the flash's copy, a file deleted from SD/ and one from data/. */
    put(user, "fnconfig.ini", "[Host1]\nname=MINE\n");
    put(user, "data/fnconfig.ini", "flash saved by the user");
    remove_rel(user, "SD/--- FujiNet SD Card ---");
    remove_rel(user, "data/ca.pem");

    /* A new runtime. */
    put(assets, "data/autorun.65d", "CONFIG 3");
    put(assets, "data/fnconfig.ini", "flash 3");
    put(assets, "data/www/index.html", "web 3");

    check(paths_provision_fujinet(s) == 0, "second run provisions");
    check(holds(user, "data/autorun.65d", "CONFIG 3"), "an update: CONFIG's disk as placed is replaced");
    check(holds(user, "data/www/index.html", "web 3"), "an update: a nested data/ file too");
    check(holds(user, "data/fnconfig.ini", "flash saved by the user"),
          "an update: the saved settings are kept");
    check(holds(user, "data/ca.pem", "ca 2"), "an update: a missing data/ file comes back");
    check(holds(user, "fnconfig.ini", "[Host1]\nname=MINE\n"), "an update: fnconfig.ini is kept");
    check(!exists(user, "SD/--- FujiNet SD Card ---"), "an update: SD/ is the user's");

    /* Saved settings stay saved at the next start too (the manifest holds the
     * runtime's copy, not the user's). */
    check(paths_provision_fujinet(s) == 0, "third run provisions");
    check(holds(user, "data/fnconfig.ini", "flash saved by the user"),
          "a later start: the saved settings are still kept");

    /* An install with no manifest (as v0.1.0 left it): a file that is not
     * one v0.1.0 shipped is somebody's, and stays. */
    remove_rel(user, "manifest.txt");
    put(user, "data/autorun.65d", "CONFIG of unknown origin");
    put(assets, "data/autorun.65d", "CONFIG 4");
    check(paths_provision_fujinet(s) == 0, "a run with no manifest provisions");
    check(holds(user, "data/autorun.65d", "CONFIG of unknown origin"),
          "no manifest: an unknown CONFIG disk is kept");
    check(exists(user, "manifest.txt"), "no manifest: one is written");

    osisession_free(s);
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("provision: OK\n");
    return 0;
}
