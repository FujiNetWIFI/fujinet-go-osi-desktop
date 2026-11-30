/*
 * The Preferences window: Machine, Display & Audio, Input and FujiNet pages,
 * the same settings (keys and defaults) as the other frontends' Preferences.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#import <Cocoa/Cocoa.h>

#include "osisession.h"

/* What the window needs the app to do for it. */
@protocol OsiSettingsDelegate <NSObject>
/* Live display changes (the app's menu and view follow). */
- (void)settingsSetAspect:(int)aspect;
- (void)settingsSetSmooth:(BOOL)smooth;
/* Typing or Positional (osi_keymode): live; the menu follows. */
- (void)settingsSetKeyMode:(int)mode;
- (void)settingsOpenWebUI;
/* The window closed. needsRestart: a machine or host option changed, so the
 * C1P is power-cycled (osisession_restart), once, and a toast says so. */
- (void)settingsClosed:(BOOL)needsRestart;
@end

@interface OsiSettingsWindow : NSObject <NSWindowDelegate, NSTabViewDelegate>
- (instancetype)initWithSession:(osisession *)session delegate:(id<OsiSettingsDelegate>)delegate;
- (void)show;
/* The Web UI line, after a restart. */
- (void)refresh;
/* The View menu changed the picture: the popup and the box follow. */
- (void)syncDisplay;
/* The Machine menu changed the key mode: the popup follows. */
- (void)syncInput;
@end
