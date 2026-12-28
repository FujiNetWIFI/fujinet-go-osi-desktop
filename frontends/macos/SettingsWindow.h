/*
 * OsiSettingsWindow -- the Settings window: Machine, Display & Audio, Input
 * and FujiNet. See SettingsWindow.m, and settings/ for what every machine
 * shares.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#import "settings/SettingsPanes.h"

#include "osisession.h"

@interface OsiSettingsWindow : FujiSettingsPanes
- (instancetype)initWithSession:(osisession *)session;

/* The key mode was picked: it applies at once, and the menu follows. */
@property (nonatomic, copy) void (^onKeyMode)(int mode);
/* The Machine menu changed the key mode: the pop-ups follow. */
- (void)refreshInput;
@end
