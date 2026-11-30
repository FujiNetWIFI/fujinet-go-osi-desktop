/*
 * DisplayExtras.inc -- the picture's shape comes from the machine and the
 * "aspect" setting (osisession_display_aspect), not from a TV on/off flag.
 * Included into the display view's @implementation (see DisplayGlue.h).
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

- (void)extraInit {}

/* The picture is the display area shown at the TV's shape or with square dots
 * (osisession_display_aspect). Call again when the area or the setting
 * changes. */
- (void)setArea:(int)area squarePixels:(BOOL)square
{
    int num = 4, den = 3;
    osisession_display_aspect(area, square ? 1 : 0, &num, &den);
    atomic_store(&s_fn_aspect_num, num > 0 ? num : 4);
    atomic_store(&s_fn_aspect_den, den > 0 ? den : 3);
    atomic_store(&_redraw, 1);
    [self setNeedsDisplay:YES];
}
