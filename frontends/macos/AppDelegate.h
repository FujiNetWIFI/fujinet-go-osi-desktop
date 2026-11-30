/*
 * The application delegate: the window, the menu bar, and the session.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#import <Cocoa/Cocoa.h>

#include "osisession.h"

@interface OsiAppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
/* mediaPath: a file named on the command line (a disk image, a tape, or
 * anything for the SD folder), or NULL. */
- (instancetype)initWithSession:(osisession *)session mediaPath:(const char *)mediaPath;
@end
