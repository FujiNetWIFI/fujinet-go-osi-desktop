/*
 * The Controllers panel (F9 / Cmd+J): the Challenger 1P keyboard and its
 * two joysticks drawn from the session's layout (osisession_controls_*),
 * the gamepads with their assignments, and Map mode for rebinding. Hidden at
 * start; a fixed-size floating NSPanel.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#import <Cocoa/Cocoa.h>

#include "osisession.h"

/* The keys the app itself owns (F1, F9, F11, F12): called with the keysym of one
 * typed with the panel key; returns YES when it took it. */
typedef BOOL (^OsiAppKeyHandler)(uint32_t keysym);

@interface OsiControllersWindow : NSObject
- (instancetype)initWithSession:(osisession *)session appKeys:(OsiAppKeyHandler)appKeys;
/* Show, or hide when showing. */
- (void)toggle;
- (void)hide;
- (BOOL)isVisible;
/* The machine changed (Settings): the panel is rebuilt for it. */
- (void)refresh;
@end
