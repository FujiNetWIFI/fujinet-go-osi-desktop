/*
 * settings_test: every pane of the Settings window is laid out cleanly; what applies
 * at once does; changes that wait for the window restart once when it closes;
 * and the controls still work when it is opened again.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#import "SettingsWindow.h"
#import "settings/SettingsChecks.h"

#include <string.h>

static void test(BOOL window, NSString *config, NSString *data, NSString *folder)
{
    osisession_paths paths;
    memset(&paths, 0, sizeof paths);
    paths.config_dir = config.fileSystemRepresentation;
    paths.data_dir = data.fileSystemRepresentation;
    paths.fujinet_lib = "";
    osisession *session = osisession_new(&paths);
    check(session != NULL, @"a session");
    if (!session) return;

    __block int restarts = 0, displays = 0, opened = 0;
    OsiSettingsWindow *settings = [[OsiSettingsWindow alloc] initWithSession:session];
    settings.onRestart = ^{ restarts++; };
    settings.onDisplay = ^{ displays++; };
    settings.onControls = ^(BOOL open) { opened += open; };

    __block int mode = 0;
    settings.onKeyMode = ^(int picked) { mode = picked; };
    checkPanes(settings, window, folder, @"osi");
    if (window) {
        [settings showPane:@"Display & Audio"];
        check(choose(settings.pane, @"Square dots") && displays == 1 &&
              osisession_get_int(session, "aspect", 0) == 1, @"the aspect ratio applies at once");
        osisession_set_int(session, "smooth", 1);
        [settings refreshDisplay];
        check(toggle(settings.pane, @"Smooth scaling") && osisession_get_int(session, "smooth", 1) == 0,
              @"the pane followed the View menu");
        [settings showPane:@"Input"];
        check(choose(settings.pane, @"Positional") && mode == 1, @"the key mode applies at once");
        [settings showPane:@"Machine"];
        check(!toggle(settings.pane, @"Series I sound on the keyboard port"), @"a Series II has no Series I sound");
        check(choose(settings.pane, @"4 KB") && osisession_get_int(session, "ram_kb", 8) == 4, @"the RAM is stored in KB");
        check(toggle(settings.pane, @"FujiNet card on J1") && !toggle(settings.pane, @"Card RAM, 24K"),
              @"without the card its switches are off limits");
        [settings.window close];
        check(restarts == 1, @"the machine waited for the window to close");
        restarts = 0;
        [settings.window close];
        check(restarts == 0, @"what applies at once restarts nothing");

        [settings showPane:@"FujiNet"];
        check(toggle(settings.pane, @"Use external FujiNet") && restarts == 0,
              @"nothing restarts while the window is open");
        [settings.window close];
        check(restarts == 1, @"closing restarts once");
        [settings showPane:@"Input"];
        check(toggle(settings.pane, @"Open Controllers") && opened == 1,
              @"the Input pane works after the window was closed");
        [settings.window close];
        check(restarts == 1, @"closing with nothing to apply restarts nothing");
    }
    osisession_free(session);
}

int main(int argc, const char *argv[])
{
    return settingsTestMain(argc, argv, test);
}
