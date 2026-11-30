/*
 * The emulator display.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#import <Cocoa/Cocoa.h>

#include "osisession.h"

@interface OsiDisplayView : NSView
- (instancetype)initWithSession:(osisession *)session;
/* The shape the picture is shown at: osisession_display_aspect for the
 * display area (the TV's shape, setting "aspect" 0, the default; or square
 * dots, 1). Call again when the area or the setting changes. */
- (void)setArea:(int)area squarePixels:(BOOL)square;
- (void)setSmooth:(BOOL)smooth;
/* Starts or stops the frame clock to match whether the window can be seen
 * (on screen, not occluded, not miniaturized, the app not hidden). It follows
 * the window's own notifications; call it after ordering the window in. */
- (void)updateVisibility;
- (void)stop;
@end
