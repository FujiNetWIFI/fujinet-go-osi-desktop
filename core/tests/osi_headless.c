/*
 * osi_headless -- the whole app with no window: a session with the in-process
 * FujiNet, driven by a script of steps like a user, reading the screen as text.
 * The CONFIG and disk scenarios (core/tests/scenarios/*.steps) and the tests
 * that boot CONFIG run through it.
 *
 * usage: osi_headless [options] [--steps FILE]
 *   --config DIR, --data DIR   the settings and data folders (default: fresh
 *                              ones under $TMPDIR)
 *   --fujinet-lib PATH         libfujinet ("" for none; default: the session's search,
 *                              which finds the build tree's tools/fujinet/work/out)
 *   --set KEY=VALUE            a setting before the start (repeatable)
 *   --import FILE              Import Disk to SD before the start (repeatable)
 *   --seconds N                with no steps: run N seconds, print the screen
 *
 * Steps, one a line (';' starts a comment, as the firmware's MAME rig has them):
 *   wait "TEXT" SECONDS    until the screen shows TEXT, else FAIL
 *   must "TEXT"            the screen shows TEXT now, else FAIL
 *   type TEXT              type it (\r is RETURN, \e ESC; paste pacing)
 *   key NAME [SECONDS]     hold a C1P key ("SHIFT LOCK", "ESC", "RETURN", "P")
 *   break                  press BREAK
 *   sleep SECONDS
 *   set KEY VALUE          change a setting (takes effect at the next restart)
 *   restart                a power cycle
 *   dump                   print the screen
 *   shot FILE              the frame as a PPM
 *   pass                   end, PASS
 * Exit status: 0 PASS, 1 FAIL, 77 when FujiNet was wanted and is not built.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#include "osisession.h"

static osisession *s_sess;
/* FujiNet's runtime takes the process's stdout for its console log, and makes
 * its runtime root the working directory: the runner keeps a stream of its
 * own, and reads its steps before the start. */
static FILE *s_out;
static char *s_steps_text;

static void sleep_ms(int ms)
{
    struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

static int screen_has(const char *text)
{
    char buf[8192];
    osisession_screen_text(s_sess, buf, sizeof buf);
    return strstr(buf, text) != NULL;
}

static void dump(void)
{
    char buf[8192];
    osisession_screen_text(s_sess, buf, sizeof buf);
    fprintf(s_out, "---- screen (frame %llu) ----\n%s----\n",
            (unsigned long long)osisession_frame_count(s_sess), buf);
    fflush(s_out);
}

static int shot(const char *path)
{
    static uint32_t px[OSISESSION_FB_MAX_WIDTH * OSISESSION_FB_MAX_HEIGHT];
    uint64_t serial = 0;
    int w, h;
    osisession_copy_frame(s_sess, px, &serial);
    osisession_frame_size(s_sess, &w, &h);
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++)
    {
        unsigned char rgb[3] = {(unsigned char)(px[i] >> 16), (unsigned char)(px[i] >> 8),
                                (unsigned char)px[i]};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    return 0;
}

/* The quoted or bare argument after the command, with \r \n \e. */
/* `rest`: an unquoted argument runs to the end of the line (type); otherwise it
 * is one word. */
static void arg_text_ex(const char *p, char *out, int outsz, int rest)
{
    while (*p == ' ' || *p == '\t')
        p++;
    int quoted = *p == '"';
    if (quoted)
        p++;
    int n = 0;
    while (*p && n < outsz - 1)
    {
        if (quoted && *p == '"')
            break;
        if (!quoted && (*p == '\n' || *p == '\r' || (!rest && (*p == ' ' || *p == '\t'))))
            break;
        if (*p == '\\' && p[1])
        {
            p++;
            out[n++] = *p == 'r' ? '\r' : *p == 'n' ? '\n' : *p == 'e' ? 0x1B : *p;
            p++;
            continue;
        }
        out[n++] = *p++;
    }
    out[n] = '\0';
}

static void arg_text(const char *p, char *out, int outsz)
{
    arg_text_ex(p, out, outsz, 0);
}

static const char *after_text(const char *p)
{
    while (*p == ' ' || *p == '\t')
        p++;
    if (*p == '"')
    {
        p++;
        while (*p && *p != '"')
            p++;
        if (*p)
            p++;
    }
    else
        while (*p && *p != ' ' && *p != '\t')
            p++;
    return p;
}

static int key_target(const char *name)
{
    for (int r = 0; r < OSI_KEY_ROWS; r++)
        for (int c = 0; c < OSI_KEY_COLS; c++)
        {
            const char *k = osi_key_name(r, c);
            if (k && !strcmp(k, name))
                return OSI_TARGET_KEY(r, c);
        }
    if (!strcmp(name, "SHIFT"))
        return OSI_TARGET_LSHIFT;
    return -1;
}

static int run_steps(void)
{
    char line[512];
    int lineno = 0;
    const char *cursor = s_steps_text;
    while (cursor && *cursor)
    {
        const char *nl = strchr(cursor, '\n');
        size_t len = nl ? (size_t)(nl - cursor) : strlen(cursor);
        if (len >= sizeof line)
            len = sizeof line - 1;
        memcpy(line, cursor, len);
        line[len] = '\0';
        cursor = nl ? nl + 1 : cursor + len;
        lineno++;
        char *p = line;
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p || *p == ';' || *p == '\n' || *p == '#')
            continue;
        char text[256];
        if (!strncmp(p, "wait", 4))
        {
            arg_text(p + 4, text, sizeof text);
            double secs = atof(after_text(p + 4));
            int ms = (int)(secs * 1000.0);
            int waited = 0;
            while (!screen_has(text) && waited < ms)
            {
                sleep_ms(50);
                waited += 50;
            }
            if (!screen_has(text))
            {
                fprintf(s_out, "FAIL line %d: no \"%s\" after %.1f s\n", lineno, text, secs);
                dump();
                return 1;
            }
        }
        else if (!strncmp(p, "must", 4))
        {
            arg_text(p + 4, text, sizeof text);
            if (!screen_has(text))
            {
                fprintf(s_out, "FAIL line %d: no \"%s\"\n", lineno, text);
                dump();
                return 1;
            }
        }
        else if (!strncmp(p, "type", 4))
        {
            arg_text_ex(p + 4, text, sizeof text, 1);
            osisession_paste(s_sess, text);
            while (osisession_paste_pending(s_sess) > 0)
                sleep_ms(20);
        }
        else if (!strncmp(p, "key", 3))
        {
            arg_text(p + 3, text, sizeof text);
            double secs = atof(after_text(p + 3));
            int target = key_target(text);
            if (target < 0)
            {
                fprintf(s_out, "FAIL line %d: no key \"%s\"\n", lineno, text);
                return 1;
            }
            osisession_press(s_sess, target, 1);
            sleep_ms(secs > 0 ? (int)(secs * 1000) : 150);
            osisession_press(s_sess, target, 0);
            sleep_ms(100);
        }
        else if (!strncmp(p, "break", 5))
        {
            osisession_break(s_sess);
            sleep_ms(200);
        }
        else if (!strncmp(p, "sleep", 5))
            sleep_ms((int)(atof(p + 5) * 1000.0));
        else if (!strncmp(p, "set", 3))
        {
            char key[64];
            int value = 0;
            if (sscanf(p + 3, "%63s %d", key, &value) == 2)
                osisession_set_int(s_sess, key, value);
        }
        else if (!strncmp(p, "restart", 7))
            osisession_restart(s_sess);
        else if (!strncmp(p, "dump", 4))
            dump();
        else if (!strncmp(p, "shot", 4))
        {
            arg_text(p + 4, text, sizeof text);
            shot(text);
        }
        else if (!strncmp(p, "pass", 4))
        {
            fprintf(s_out, "PASS\n");
            return 0;
        }
        else
        {
            fprintf(s_out, "FAIL line %d: what is \"%s\"?\n", lineno, p);
            return 1;
        }
    }
    fprintf(s_out, "PASS\n");
    return 0;
}

int main(int argc, char **argv)
{
    const char *config = NULL, *data = NULL, *steps = NULL, *lib = NULL;   /* the session finds the build's */
    const char *sets[32], *imports[32];
    int nsets = 0, nimports = 0;
    double seconds = 3.0;
    char tmp[512] = "";

    for (int i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "--config") && i + 1 < argc)
            config = argv[++i];
        else if (!strcmp(argv[i], "--data") && i + 1 < argc)
            data = argv[++i];
        else if (!strcmp(argv[i], "--steps") && i + 1 < argc)
            steps = argv[++i];
        else if (!strcmp(argv[i], "--fujinet-lib") && i + 1 < argc)
            lib = argv[++i];
        else if (!strcmp(argv[i], "--set") && i + 1 < argc && nsets < 32)
            sets[nsets++] = argv[++i];
        else if (!strcmp(argv[i], "--import") && i + 1 < argc && nimports < 32)
            imports[nimports++] = argv[++i];
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc)
            seconds = atof(argv[++i]);
        else
        {
            fprintf(stderr, "usage: osi_headless [--config DIR] [--data DIR] [--fujinet-lib PATH]\n"
                            "  [--set KEY=VALUE]... [--import DISK]... [--steps FILE | --seconds N]\n");
            return 2;
        }
    }
    if (!config || !data)
    {
        const char *t = getenv("TMPDIR");
        snprintf(tmp, sizeof tmp, "%s/osi_headless.XXXXXX", t && *t ? t : "/tmp");
#ifdef _WIN32
        if (!_mktemp(tmp))
            return 2;
        mkdir(tmp);
#else
        if (!mkdtemp(tmp))
            return 2;
#endif
    }
    s_out = fdopen(dup(fileno(stdout)), "w");
    if (!s_out)
        s_out = stdout;
    if (steps)
    {
        FILE *f = fopen(steps, "rb");
        if (!f)
        {
            fprintf(stderr, "%s: %s\n", steps, strerror(errno));
            return 2;
        }
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        s_steps_text = calloc(1, (size_t)n + 1);
        if (!s_steps_text || fread(s_steps_text, 1, (size_t)n, f) != (size_t)n)
            return 2;
        fclose(f);
    }
    char cfg_dir[600], dat_dir[600];
    snprintf(cfg_dir, sizeof cfg_dir, "%s", config ? config : tmp);
    snprintf(dat_dir, sizeof dat_dir, "%s%s", data ? data : tmp, data ? "" : "/data");

    osisession_paths paths = {cfg_dir, dat_dir, lib, NULL};
    s_sess = osisession_new(&paths);
    if (!s_sess)
    {
        fprintf(stderr, "osi_headless: no session\n");
        return 1;
    }
    for (int i = 0; i < nsets; i++)
    {
        char key[64];
        const char *eq = strchr(sets[i], '=');
        if (!eq || eq - sets[i] >= (long)sizeof key)
            continue;
        memcpy(key, sets[i], (size_t)(eq - sets[i]));
        key[eq - sets[i]] = '\0';
        if ((eq[1] >= '0' && eq[1] <= '9') || eq[1] == '-')
            osisession_set_int(s_sess, key, atoi(eq + 1));
        else
            osisession_set_str(s_sess, key, eq + 1);
    }
    osisession_start_opts opts;
    osisession_default_opts(s_sess, &opts);
    opts.enable_audio = 0;
    opts.enable_gamepad = 0;
    if (osisession_start(s_sess, &opts) != 0)
    {
        fprintf(stderr, "osi_headless: %s\n", osisession_last_error(s_sess));
        osisession_free(s_sess);
        return 1;
    }
    for (int i = 0; i < nimports; i++)
    {
        char dest[1024];
        if (osisession_import_disk_to_sd(s_sess, imports[i], dest, sizeof dest) != 0)
            fprintf(stderr, "osi_headless: %s: %s\n", imports[i], osisession_last_error(s_sess));
        else
            fprintf(s_out, "imported %s\n", dest);
    }
    if ((!lib || *lib) && !osisession_fujinet_running(s_sess) && opts.enable_fujinet &&
        !opts.external_fujinet)
    {
        fprintf(s_out, "SKIP: FujiNet did not start\n");
        osisession_free(s_sess);
        return 77;
    }

    int rc = 0;
    if (steps)
        rc = run_steps();
    else
    {
        sleep_ms((int)(seconds * 1000.0));
        dump();
    }
    osisession_free(s_sess);
    return rc;
}
