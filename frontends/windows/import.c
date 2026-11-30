/*
 * Choosing and importing disk images and cassette files: the common file
 * dialog (several files at once), each path through the session, then one
 * message box saying what came of it. Also Open SD Folder.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "import.h"

#include <commdlg.h>
#include <shlobj.h>
#include <stdio.h>
#include <string.h>

#include "win_common.h"

static const char k_disk_filter[] =
    "OS-65D disk images (*.65d;*.os5;*.zip)\0*.65d;*.os5;*.zip\0All files\0*.*\0\0";
static const char k_tape_filter[] =
    "Cassette files (*.bas;*.lod;*.txt)\0*.bas;*.lod;*.txt\0All files\0*.*\0\0";

UINT osi_import_help_msg(void)
{
    static UINT msg;
    if (!msg) msg = RegisterWindowMessageA(HELPMSGSTRING);
    return msg;
}

/* A GetOpenFileName multi-select buffer is "dir\0name\0name\0\0", or one full
 * path when a single file was chosen. Calls fn for each full path; 0 when the
 * chooser was cancelled. help: a Help button that tells the owner. */
static int pick_each(HWND owner, const char *filter, const char *title, int help,
                     void (*fn)(const char *path, void *ctx), void *ctx)
{
    static char buf[64 * 1024];
    OPENFILENAMEA ofn;
    const char *p;
    memset(&ofn, 0, sizeof ofn);
    buf[0] = buf[1] = '\0';
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = sizeof buf;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER |
                OFN_ALLOWMULTISELECT | (help ? OFN_SHOWHELP : 0);
    if (help) osi_import_help_msg();
    if (!GetOpenFileNameA(&ofn))
        return 0;
    p = buf + strlen(buf) + 1;
    if (!*p) {
        fn(buf, ctx);
        return 1;
    }
    for (; *p; p += strlen(p) + 1) {
        char path[2048];
        snprintf(path, sizeof path, "%.1000s\\%.1000s", buf, p);
        fn(path, ctx);
    }
    return 1;
}

int osi_pick_tape(HWND owner, char *path, DWORD pathsz)
{
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof ofn);
    path[0] = '\0';
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = k_tape_filter;
    ofn.lpstrFile = path;
    ofn.nMaxFile = pathsz;
    ofn.lpstrTitle = "Play Tape";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    return GetOpenFileNameA(&ofn) ? 1 : 0;
}

int osi_pick_tape_save(HWND owner, char *path, DWORD pathsz)
{
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof ofn);
    snprintf(path, pathsz, "%s", "recording.bas");
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = k_tape_filter;
    ofn.lpstrFile = path;
    ofn.nMaxFile = pathsz;
    ofn.lpstrTitle = "Save Recording";
    ofn.lpstrDefExt = "bas";
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_OVERWRITEPROMPT;
    return GetSaveFileNameA(&ofn) ? 1 : 0;
}

/* ---- disks for the SD host ---------------------------------------------------- */

typedef struct {
    osisession *session;
    int ok, failed;
    char first_name[MAX_PATH];
    char errors[2048];
} disk_log;

static const char *base_name(const char *path)
{
    const char *s = strrchr(path, '\\'), *t = strrchr(path, '/');
    if (t && (!s || t > s)) s = t;
    return s ? s + 1 : path;
}

static void import_disk(const char *path, void *ctx)
{
    disk_log *l = ctx;
    char dest[1024];
    dest[0] = '\0';
    if (osisession_import_disk_to_sd(l->session, path, dest, sizeof dest) == 0) {
        if (!l->ok)
            snprintf(l->first_name, sizeof l->first_name, "%s", base_name(dest[0] ? dest : path));
        l->ok++;
    } else {
        size_t len = strlen(l->errors);
        l->failed++;
        if (len < sizeof l->errors - 1)
            snprintf(l->errors + len, sizeof l->errors - len, "%s%s", len ? "\n" : "",
                     osisession_last_error(l->session));
    }
}

int osi_import_disks(HWND owner, osisession *session)
{
    static disk_log l;
    char note[2400];
    memset(&l, 0, sizeof l);
    l.session = session;
    if (!pick_each(owner, k_disk_filter, "Import Disk to SD", 1, import_disk, &l))
        return -1;
    if (l.failed) {
        if (l.ok)
            snprintf(note, sizeof note, "%d imported, %d failed.\n%s", l.ok, l.failed, l.errors);
        else
            snprintf(note, sizeof note, "%s", l.errors);
        osi_message(owner, note, "Import failed", MB_ICONWARNING | MB_OK | MB_HELP);
    } else if (l.ok == 1) {
        snprintf(note, sizeof note, "%s is on the SD host. Mount it from CONFIG.", l.first_name);
        osi_message(owner, note, "Imported", MB_ICONINFORMATION | MB_OK | MB_HELP);
    } else if (l.ok > 1) {
        snprintf(note, sizeof note, "%d files are on the SD host. Mount them from CONFIG.", l.ok);
        osi_message(owner, note, "Imported", MB_ICONINFORMATION | MB_OK | MB_HELP);
    }
    return l.ok;
}

int osi_import_dropped(HWND owner, osisession *session, const char *const *paths, int n, char *note,
                       int notesz)
{
    char errors[2048] = "";
    int ok = 0;
    if (note && notesz > 0) note[0] = '\0';
    for (int i = 0; i < n; i++) {
        char dest[1024];
        const int tape = osisession_media_is_tape(paths[i]);
        dest[0] = '\0';
        if (osisession_import_media(session, paths[i], dest, sizeof dest) == 0) {
            ok++;
            if (note && notesz > 0) {
                const size_t len = strlen(note);
                if (len < (size_t)notesz - 1)
                    snprintf(note + len, (size_t)notesz - len, "%s%s", len ? "; " : "",
                             tape ? "playing the tape (File > Cassette > Stop ends it)" : "");
                if (!tape && len < (size_t)notesz - 1) {
                    const size_t at = strlen(note);
                    snprintf(note + at, (size_t)notesz - at, "%s%s -> %s", len ? "; " : "", base_name(paths[i]),
                             dest[0] ? dest : "SD folder");
                }
            }
        } else {
            const size_t len = strlen(errors);
            if (len < sizeof errors - 1)
                snprintf(errors + len, sizeof errors - len, "%s%s: %s", len ? "\n" : "", base_name(paths[i]),
                         osisession_last_error(session));
        }
    }
    if (errors[0])
        osi_message(owner, errors, "Import failed", MB_ICONWARNING | MB_OK);
    return ok;
}

/* ---- the SD folder ------------------------------------------------------------- */

void osi_open_sd_folder(HWND owner, osisession *session)
{
    const char *sd = osisession_sd_path(session);
    char path[MAX_PATH * 2];
    snprintf(path, sizeof path, "%s", sd ? sd : "");
    for (char *c = path; *c; c++)
        if (*c == '/') *c = '\\';
    if (!path[0])
        return;
    SHCreateDirectoryExA(NULL, path, NULL);     /* it may not exist yet */
    ShellExecuteA(owner, "explore", path, NULL, NULL, SW_SHOWNORMAL);
}
