/*
 * help_test -- the Help covers what the app has: every context a Help button
 * opens, every setting the app writes, both machines, the display areas, the
 * keys a PC lacks, the ports, the debugger's tabs and its main prompt
 * commands, and the app's shortcuts as a PC and a Mac show them. Every miss
 * is listed before it fails.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "osihelp.h"
#include "osisession.h"

static const unsigned platforms[] = {OSIHELP_GNOME, OSIHELP_KDE, OSIHELP_WINDOWS, OSIHELP_MACOS};
static const char *const platform_names[] = {"GNOME", "KDE", "Windows", "macOS"};

/* What the frontends' Help buttons and menus open (UI-SPEC). */
static const char *const contexts[] = {
    "main", "import-sd", "cassette", "controllers", "fujilog",
    "prefs/Machine", "prefs/Display", "prefs/Input", "prefs/FujiNet",
    "debugger/console", "debugger/disassembly", "debugger/memory", "debugger/breakpoints",
    "debugger/watches", "debugger/card", "debugger/trace", "debugger/history",
    "debugger/video", "debugger/sound", "debugger/symbols", "debugger/fujinet",
};

/* Every key the settings file can hold. */
static const char *const settings_keys[] = {
    "machine", "ram_kb", "cpu_fast", "basic_fixed", "has630", "series1_dac", "card", "card_ram",
    "card_floppy", "card_saved", "card_prefs", "boot_fujinet", "shift_lock", "key_mode",
    "display_area", "phosphor", "aspect", "smooth", "volume", "enable_audio", "enable_gamepad",
    "pad_assign", "bindings", "enable_fujinet", "fujinet_external", "fujinet_external_addr",
};

/* The prompt's main commands. */
static const char *const debug_commands[] = {
    "step", "over", "out", "frame", "scanline", "run", "stop", "runto", "break", "bpr", "bpw",
    "bpa", "delete", "enable", "disable", "clear", "breaks", "print", "regs", "set", "mem", "poke",
    "stack", "video", "screen", "keys", "sound", "tape", "card", "floppy", "pipe", "label",
    "labels", "disasm", "trace", "watch", "unwatch", "find", "save",
};

/* The app's shortcuts: a PC's, and a Mac's. */
static const struct {
    const char *pc, *mac;
} shortcuts[] = {
    {"Ctrl+Shift+I", "⌘⇧I"}, {"Ctrl+Shift+C", "⌘C"}, {"Ctrl+Shift+V", "⌘V"},
    {"Ctrl+Shift+R", "⌘⇧R"}, {"Ctrl+,", "⌘,"},       {"Ctrl+Shift+H", "⌘?"},
    {"F9", "F9"},            {"F12", "F12"},
};

static int misses;
static char all[1 << 20];

static void gather(unsigned platform)
{
    size_t n = 0;
    all[0] = 0;
    for (int t = 0; t < osihelp_topic_count(); t++)
    {
        static char part[1 << 17];
        int len = osihelp_plain_text(platform, t, -1, part, sizeof part);
        if (n + (size_t)len + 2 >= sizeof all)
            break;
        memcpy(all + n, part, (size_t)len);
        n += (size_t)len;
        all[n++] = '\n';
        all[n] = 0;
    }
}

static void require(int p, const char *what, const char *text)
{
    if (!strstr(all, text))
    {
        fprintf(stderr, "MISSING (%s) %s: \"%s\"\n", platform_names[p], what, text);
        misses++;
    }
}

int main(void)
{
    for (size_t i = 0; i < sizeof contexts / sizeof contexts[0]; i++)
    {
        int t, b;
        if (osihelp_find(contexts[i], &t, &b) != 0)
        {
            fprintf(stderr, "MISSING context %s\n", contexts[i]);
            misses++;
        }
    }
    for (int p = 0; p < 4; p++)
    {
        char buf[64];
        gather(platforms[p]);
        for (size_t i = 0; i < sizeof settings_keys / sizeof settings_keys[0]; i++)
            require(p, "setting", settings_keys[i]);
        for (size_t i = 0; i < sizeof debug_commands / sizeof debug_commands[0]; i++)
            require(p, "prompt command", debug_commands[i]);
        for (int m = 0; m < OSI_MACHINE_COUNT; m++)
        {
            /* the machine page names each by its series */
            const char *name = osi_machine_name(m);
            require(p, "machine", strstr(name, "Series II") ? "Series II" : "Series I");
        }
        require(p, "display area", "Superboard III (32 x 28)");
        require(p, "display area", "Whole screen memory");
        require(p, "phosphor", "amber");
        static const char *const keys[] = {"RUB OUT", "LINE FEED", "REPEAT", "SHIFT LOCK",
                                           "BREAK", "CTRL", "ESC"};
        for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
            require(p, "C1P key", keys[i]);
        snprintf(buf, sizeof buf, "%d", OSISESSION_BOIP_PORT);
        require(p, "BoIP port", buf);
        snprintf(buf, sizeof buf, "%d", OSISESSION_WEBUI_PORT);
        require(p, "web UI port", buf);
        for (size_t i = 0; i < sizeof shortcuts / sizeof shortcuts[0]; i++)
            require(p, "shortcut", platforms[p] == OSIHELP_MACOS ? shortcuts[i].mac : shortcuts[i].pc);
        static const char *const tabs[] = {"Console", "Disassembly", "Memory", "Breakpoints",
                                           "Watches", "Card and I/O", "Trace", "History", "Video",
                                           "Sound", "Symbols", "FujiNet packets"};
        for (size_t i = 0; i < sizeof tabs / sizeof tabs[0]; i++)
            require(p, "debugger tab", tabs[i]);
    }
    if (misses)
    {
        fprintf(stderr, "help_test: %d miss(es)\n", misses);
        return 1;
    }
    printf("help_test: OK\n");
    return 0;
}
