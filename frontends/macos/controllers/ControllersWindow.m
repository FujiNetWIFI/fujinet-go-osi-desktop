/*
 * OsiControllersWindow -- the AppKit Controllers panel: the Challenger 1P's
 * keyboard on its putty deck under the CHALLENGER 1P nameplate, and its two
 * joysticks, drawn from the session's layout (osisession_controls_layout)
 * with NSBezierPath, so every frontend shows the same machine; the gamepads
 * and the joystick each drives; and Map mode.
 *
 * One custom-drawn view (OsiConsoleView) paints the skin and takes the mouse;
 * the layout, the hit test (osisession_controls_hit) and the stick maths
 * (osisession_stick_from_vector) are the core's. Parts the machine sees held
 * -- host keyboard, gamepads and the mouse -- are filled with the accent, so
 * the panel doubles as an input tester. SHIFT LOCK is drawn pressed with its
 * lamp lit while it is latched.
 *
 * Mouse: a press on a key, SHIFT LOCK, BREAK, an arrow or a fire button holds
 * it until the button is released (osisession_pointer_press; SHIFT LOCK
 * toggles on the press); a drag from a stick's base is the joystick, eight
 * ways (osisession_pointer_joy). The pointer is its own input source, so the
 * panel lets go of everything it holds when it is hidden, rebuilt or loses key
 * status. Keys typed with the panel key go to the C1P as in the main window; no
 * view here takes the keyboard, so the panel itself is the first responder.
 *
 * FIXED SIZE: an NSPanel without a resize mask, sized from its contents. Only
 * a rebuild resizes it; the top edge stays put. Hidden at start, ordered out
 * rather than closed, so its position survives. The 30 Hz poll runs only
 * while the panel can be seen.
 *
 * MAP MODE: Map arms a two-step rebind -- click a part on the picture or
 * choose one from the list (every valid target, the keys with no part on the
 * picture and the app's own actions among them), then press a key or a gamepad
 * button; the next one is bound and whatever held it is told so in the status
 * line. Esc cancels the pick; typed keys are not typed while Map is armed.
 * Rebinding steals the key from its old target.
 *
 * Written to the family's AppKit pattern; built and verified on CI only (no
 * Apple toolchain here).
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#import "ControllersWindow.h"

#import "../KeyForward.h"
#import "../help/HelpWindow.h"

#include <math.h>
#include <string.h>

#define UNIT        36.0    /* points per layout unit (a key's pitch) */
#define MARGIN      14.0
#define MAX_CTL     128     /* room for the core's controls */
#define TITLE_H     18.0
#define ROW_H       26.0
#define EFF_W      130.0
#define POPUP_W    120.0
#define BTN_H       28.0
#define MAX_PAD_ROWS 3
#define SLOW_TICKS   8      /* the 30 Hz tick's 250 ms part */

static NSString *nsstr(const char *s)
{
    NSString *r = s ? [NSString stringWithUTF8String:s] : nil;
    return r ? r : @"";
}

static NSString *keyName(uint32_t keysym)
{
    char name[48];
    name[0] = '\0';
    if (keysym) osisession_keysym_name(keysym, name, (int)sizeof name);
    return nsstr(name);
}

static NSColor *rgb(uint32_t v)
{
    return [NSColor colorWithSRGBRed:((v >> 16) & 0xff) / 255.0
                               green:((v >> 8) & 0xff) / 255.0
                                blue:(v & 0xff) / 255.0
                               alpha:1.0];
}

/* A colour a part of the way (0..1) toward another. */
static NSColor *mix(uint32_t a, uint32_t b, double t)
{
    const double ar = ((a >> 16) & 0xff), ag = ((a >> 8) & 0xff), ab = (a & 0xff);
    const double br = ((b >> 16) & 0xff), bg = ((b >> 8) & 0xff), bb = (b & 0xff);
    return [NSColor colorWithSRGBRed:(ar + (br - ar) * t) / 255.0
                               green:(ag + (bg - ag) * t) / 255.0
                                blue:(ab + (bb - ab) * t) / 255.0
                               alpha:1.0];
}

/* Lines of text centred in r, the font shrunk (to 5 pt) until they fit. */
static void drawFitted(NSString *text, NSRect r, CGFloat size, NSFontWeight weight, NSColor *ink,
                       CGFloat kern)
{
    NSArray<NSString *> *lines = [text componentsSeparatedByString:@"\n"];
    const CGFloat nlines = (CGFloat)[lines count];
    NSMutableParagraphStyle *para = [[NSMutableParagraphStyle alloc] init];
    para.alignment = NSTextAlignmentCenter;
    para.lineBreakMode = NSLineBreakByClipping;
    NSDictionary *attrs = nil;
    CGFloat lineH = 0;
    for (;;) {
        NSFont *font = [NSFont systemFontOfSize:size weight:weight];
        attrs = @{ NSFontAttributeName: font,
                   NSParagraphStyleAttributeName: para,
                   NSKernAttributeName: @(kern),
                   NSForegroundColorAttributeName: ink };
        CGFloat w = 0;
        lineH = 0;
        for (NSString *l in lines) {
            const NSSize s = [l sizeWithAttributes:attrs];
            if (s.width > w) w = s.width;
            if (s.height > lineH) lineH = s.height;
        }
        if ((w <= r.size.width && lineH * nlines <= r.size.height + 2) || size <= 5) break;
        size -= 0.5;
    }
    CGFloat y = r.origin.y + floor((r.size.height - lineH * nlines) / 2);
    for (NSString *l in lines) {
        [l drawInRect:NSMakeRect(r.origin.x, y, r.size.width, lineH) withAttributes:attrs];
        y += lineH;
    }
}

/* An arrow head in r, pointing the way act says (1 << OSI_JOY_*). */
static NSBezierPath *arrowPath(NSRect r, unsigned act)
{
    const CGFloat cx = NSMidX(r), cy = NSMidY(r);
    const CGFloat s = fmin(r.size.width, r.size.height) * 0.28;
    NSBezierPath *p = [NSBezierPath bezierPath];
    if (act & (1u << OSI_JOY_UP)) {
        [p moveToPoint:NSMakePoint(cx, cy - s)];
        [p lineToPoint:NSMakePoint(cx + s, cy + s)];
        [p lineToPoint:NSMakePoint(cx - s, cy + s)];
    } else if (act & (1u << OSI_JOY_DOWN)) {
        [p moveToPoint:NSMakePoint(cx, cy + s)];
        [p lineToPoint:NSMakePoint(cx + s, cy - s)];
        [p lineToPoint:NSMakePoint(cx - s, cy - s)];
    } else if (act & (1u << OSI_JOY_LEFT)) {
        [p moveToPoint:NSMakePoint(cx - s, cy)];
        [p lineToPoint:NSMakePoint(cx + s, cy - s)];
        [p lineToPoint:NSMakePoint(cx + s, cy + s)];
    } else {
        [p moveToPoint:NSMakePoint(cx + s, cy)];
        [p lineToPoint:NSMakePoint(cx - s, cy - s)];
        [p lineToPoint:NSMakePoint(cx - s, cy + s)];
    }
    [p closePath];
    return p;
}

/* ---- views --------------------------------------------------------------------- */

/* Laid out from the top, like the other frontends' panels. */
@interface OsiFlippedView : NSView
@end

@implementation OsiFlippedView
- (BOOL)isFlipped { return YES; }
@end

/* Keys typed with the panel key go to its owner. */
@class OsiControllersWindow;
@interface OsiControllersPanel : NSPanel
@property (nonatomic, weak) OsiControllersWindow *owner;
@end

@interface OsiControllersWindow () <NSWindowDelegate>
- (void)mapPick:(int)target;
- (NSString *)legendForTarget:(int)target;
- (void)panelKeyDown:(NSEvent *)e;
- (void)panelKeyUp:(NSEvent *)e;
- (void)panelFlagsChanged:(NSEvent *)e;
@end

/* The skin: the deck, the nameplate, the keys and the two joysticks. Everything
 * on it is drawn here and hit-tested by the core. */
@interface OsiConsoleView : OsiFlippedView
@property (nonatomic) osisession *session;
@property (nonatomic, weak) OsiControllersWindow *owner;
@property (nonatomic) BOOL mapping;          /* Map armed: bindings shown, nothing lit */
@property (nonatomic) int mapTarget;         /* the part waiting for a key, or -1 */
@property (nonatomic) BOOL showKeys;         /* the bound host key as the small legend */
@property (nonatomic, readonly) NSSize contentSize;
- (void)configureForMachine:(int)machine;
/* Reads what the machine sees held; redraws when anything changed. */
- (void)poll;
/* Lets go of everything the pointer holds. */
- (void)letGo;
@end

@implementation OsiConsoleView {
    int _machine;
    const osi_control *_ctl;
    int _n;
    float _lw, _lh;
    NSSize _size;
    BOOL _lit[MAX_CTL];
    unsigned _dirs[OSI_PLAYERS];      /* each stick's held directions */

    /* the mouse */
    int _downIdx;                /* the part pressed, or -1 */
    int _downTarget;             /* the target the pointer holds down, or -1 */
    int _downPort;               /* the stick being dragged, or -1 */
    unsigned _downMask;
}

- (instancetype)initWithFrame:(NSRect)frame
{
    self = [super initWithFrame:frame];
    if (!self) return nil;
    _downIdx = -1;
    _downTarget = -1;
    _downPort = -1;
    _mapTarget = -1;
    return self;
}

- (BOOL)isOpaque { return NO; }
- (BOOL)acceptsFirstMouse:(NSEvent *)e { (void)e; return YES; }
- (BOOL)mouseDownCanMoveWindow { return NO; }

- (NSSize)contentSize { return _size; }

- (void)configureForMachine:(int)machine
{
    _machine = machine;
    _ctl = osisession_controls_layout(machine, &_n, &_lw, &_lh);
    if (!_ctl) _n = 0;
    if (_n > MAX_CTL) _n = MAX_CTL;
    _size = NSMakeSize(ceil(_lw * UNIT) + 2 * MARGIN, ceil(_lh * UNIT) + 2 * MARGIN);
    memset(_lit, 0, sizeof _lit);
    memset(_dirs, 0, sizeof _dirs);
    [self setNeedsDisplay:YES];
}

/* ---- geometry ------------------------------------------------------------------ */

- (NSRect)rectOf:(const osi_control *)c
{
    return NSMakeRect(MARGIN + c->x * UNIT, MARGIN + c->y * UNIT, c->w * UNIT, c->h * UNIT);
}

/* The STICK of a joystick: its centre and its radius, in view points. */
- (BOOL)stickOfPort:(int)port centre:(NSPoint *)centre radius:(CGFloat *)radius
{
    for (int i = 0; i < _n; i++) {
        const osi_control *c = &_ctl[i];
        if (c->kind != OSI_CTL_STICK || c->port != port) continue;
        const NSRect r = [self rectOf:c];
        *centre = NSMakePoint(NSMidX(r), NSMidY(r));
        *radius = r.size.width / 2;
        return YES;
    }
    return NO;
}

/* ---- the held state --------------------------------------------------------------- */

- (void)poll
{
    BOOL dirty = NO;
    unsigned dirs[OSI_PLAYERS] = { 0, 0 };
    for (int i = 0; i < _n; i++) {
        const osi_control *c = &_ctl[i];
        BOOL on = NO;
        switch (c->kind) {
        case OSI_CTL_KEY:
        case OSI_CTL_LATCH:
        case OSI_CTL_BREAK:
        case OSI_CTL_JOY_DIR:
        case OSI_CTL_JOY_FIRE:
            on = !self.mapping && c->target >= 0 && osisession_target_held(_session, c->target) != 0;
            break;
        default:
            break;
        }
        if (on && c->kind == OSI_CTL_JOY_DIR && c->port >= 0 && c->port < OSI_PLAYERS)
            dirs[c->port] |= c->act_mask;
        if (on != _lit[i]) {
            _lit[i] = on;
            dirty = YES;
        }
    }
    for (int p = 0; p < OSI_PLAYERS; p++) {
        if (dirs[p] != _dirs[p]) {
            _dirs[p] = dirs[p];
            dirty = YES;
        }
    }
    if (dirty) [self setNeedsDisplay:YES];
}

/* ---- drawing -------------------------------------------------------------------------- */

- (BOOL)selected:(const osi_control *)c
{
    return self.mapping && c->target >= 0 && c->target == self.mapTarget;
}

/* A key: the black cap with a lighter top face, its label low and centred, the
 * shifted legend (or in Map mode the bound key) small above it. Held or picked
 * in the accent; SHIFT LOCK pressed in, with its lamp. */
- (void)drawKey:(const osi_control *)c lit:(BOOL)lit
{
    NSColor *accent = rgb(OSISESSION_ACCENT_RGB);
    const NSRect cap = [self rectOf:c];
    const BOOL latch = c->kind == OSI_CTL_LATCH;
    const BOOL picked = [self selected:c];
    const BOOL on = (lit && !latch) || picked;
    const BOOL down = latch && lit;
    NSRect r = NSInsetRect(cap, 0.5, 0.5);
    if (down) r = NSOffsetRect(r, 0, 1.5);
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:r xRadius:4.5 yRadius:4.5];
    [(on ? accent : rgb(OSI_SKIN_KEY_RGB)) setFill];
    [path fill];
    if (!on) {
        /* the top face: a lighter plate inside the cap (flatter when pressed) */
        const NSRect face = NSInsetRect(r, 2.5, 2.5);
        NSBezierPath *fp = [NSBezierPath bezierPathWithRoundedRect:face xRadius:3.5 yRadius:3.5];
        [mix(OSI_SKIN_KEY_RGB, 0xFFFFFF, down ? 0.04 : 0.11) setFill];
        [fp fill];
    }
    [(on ? [NSColor whiteColor] : mix(OSI_SKIN_KEY_RGB, 0x000000, 0.4)) setStroke];
    path.lineWidth = on ? 2 : 1;
    [path stroke];

    NSColor *ink = on ? rgb(0x1a1408) : rgb(OSI_SKIN_LEGEND_RGB);
    NSString *label = c->label ? nsstr(c->label) : @"";
    const BOOL showBinding = (self.mapping || self.showKeys) && c->target >= 0;
    NSString *legend = showBinding ? [self.owner legendForTarget:c->target]
                                   : (c->legend ? nsstr(c->legend) : nil);
    const NSRect inner = NSInsetRect(cap, 3, 2);
    BOOL multi = NO;
    if ([label rangeOfString:@" "].location != NSNotFound) {
        label = [label stringByReplacingOccurrencesOfString:@" " withString:@"\n"];
        multi = YES;
    }
    if (latch) {
        /* the lamp: lit while latched */
        const CGFloat d = 5.0;
        const NSRect lamp = NSMakeRect(NSMaxX(r) - d - 5, r.origin.y + 5, d, d);
        [(lit ? rgb(0xFF4B36) : rgb(0x3b1a17)) setFill];
        [[NSBezierPath bezierPathWithOvalInRect:lamp] fill];
    }
    if (legend.length && !multi) {
        /* shifted legend above, label below */
        const CGFloat top = floor(inner.size.height * 0.40);
        drawFitted(legend, NSMakeRect(inner.origin.x, inner.origin.y, inner.size.width, top), 9,
                   NSFontWeightRegular, on ? rgb(0x1a1408) : mix(OSI_SKIN_LEGEND_RGB, OSI_SKIN_KEY_RGB, 0.25), 0);
        drawFitted(label, NSMakeRect(inner.origin.x, inner.origin.y + top, inner.size.width,
                                     inner.size.height - top), 14, NSFontWeightSemibold, ink, 0);
    } else {
        NSRect lr = inner;
        if (legend.length && multi) {
            /* a two-line label has no room over it: the legend rides on the top edge */
            drawFitted(legend, NSMakeRect(inner.origin.x, inner.origin.y - 1, inner.size.width, 10), 8,
                       NSFontWeightRegular, ink, 0);
            lr.origin.y += 8;
            lr.size.height -= 8;
        }
        drawFitted(label, lr, multi ? 8.5 : 14, multi ? NSFontWeightSemibold : NSFontWeightSemibold,
                   ink, multi ? 0.3 : 0);
    }
}

- (void)drawStick:(const osi_control *)c
{
    const NSRect r = [self rectOf:c];
    const CGFloat cx = NSMidX(r), cy = NSMidY(r), rad = r.size.width / 2;
    [rgb(0x2b2b30) setFill];
    [[NSBezierPath bezierPathWithOvalInRect:r] fill];
    [rgb(0x131316) setStroke];
    NSBezierPath *rim = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(r, 0.5, 0.5)];
    rim.lineWidth = 2;
    [rim stroke];
    /* the dished top and the stick's knob, leaning the way it is held */
    [rgb(0x232327) setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSInsetRect(r, rad * 0.22, rad * 0.22)] fill];
    const unsigned d = (c->port >= 0 && c->port < OSI_PLAYERS) ? _dirs[c->port] : 0;
    const double dx = (double)((d >> OSI_JOY_RIGHT) & 1u) - (double)((d >> OSI_JOY_LEFT) & 1u);
    const double dy = (double)((d >> OSI_JOY_DOWN) & 1u) - (double)((d >> OSI_JOY_UP) & 1u);
    const double k = (dx != 0 && dy != 0) ? 0.7071 : 1.0;
    const CGFloat kr = rad * 0.26;
    const NSRect knob = NSMakeRect(cx + dx * k * rad * 0.24 - kr, cy + dy * k * rad * 0.24 - kr, 2 * kr, 2 * kr);
    [rgb(0x4a4a50) setFill];
    [[NSBezierPath bezierPathWithOvalInRect:knob] fill];
    [rgb(0x68686f) setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSInsetRect(knob, kr * 0.45, kr * 0.45)] fill];
}

- (void)drawArrow:(const osi_control *)c lit:(BOOL)lit
{
    NSColor *accent = rgb(OSISESSION_ACCENT_RGB);
    const NSRect r = [self rectOf:c];
    const BOOL on = lit || [self selected:c];
    NSBezierPath *p = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(r, 0.5, 0.5) xRadius:5 yRadius:5];
    [(on ? accent : rgb(0x3a3a40)) setFill];
    [p fill];
    [(on ? [NSColor whiteColor] : rgb(0x15151a)) setStroke];
    p.lineWidth = on ? 2 : 1;
    [p stroke];
    [(on ? rgb(0x1a1408) : rgb(0xe6e6ea)) setFill];
    [arrowPath(r, c->act_mask) fill];
    if (self.mapping || self.showKeys) {
        NSString *key = [self.owner legendForTarget:c->target];
        if (key.length)
            drawFitted(key, NSMakeRect(r.origin.x - 8, NSMaxY(r) + 1, r.size.width + 16, 11), 8,
                       NSFontWeightRegular, [NSColor secondaryLabelColor], 0);
    }
}

- (void)drawFire:(const osi_control *)c lit:(BOOL)lit
{
    NSColor *accent = rgb(OSISESSION_ACCENT_RGB);
    const NSRect r = [self rectOf:c];
    const BOOL on = lit || [self selected:c];
    NSBezierPath *outer = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(r, 0.5, 0.5)];
    [rgb(0x4a0e12) setFill];
    [outer fill];
    NSBezierPath *face = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(r, 3, 3)];
    [(on ? accent : rgb(0xC4262E)) setFill];
    [face fill];
    if (!on) {
        [rgb(0xE5545A) setFill];
        [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(r.origin.x + r.size.width * 0.28,
                                                           r.origin.y + r.size.height * 0.2,
                                                           r.size.width * 0.3, r.size.height * 0.2)] fill];
    }
    [(on ? [NSColor whiteColor] : rgb(0x15151a)) setStroke];
    outer.lineWidth = on ? 2 : 1;
    [outer stroke];
    NSString *text = (self.mapping || self.showKeys) ? [self.owner legendForTarget:c->target] : nil;
    if (!text.length) text = @"FIRE";
    drawFitted(text, NSInsetRect(r, 6, r.size.height * 0.3), 9, NSFontWeightBold,
               on ? rgb(0x1a1408) : [NSColor whiteColor], 0.5);
}

- (void)drawPlate:(const osi_control *)c
{
    const NSRect r = [self rectOf:c];
    NSBezierPath *p = [NSBezierPath bezierPathWithRoundedRect:r xRadius:3 yRadius:3];
    NSGradient *g = [[NSGradient alloc] initWithStartingColor:mix(OSI_SKIN_PLATE_RGB, 0xFFFFFF, 0.28)
                                                  endingColor:mix(OSI_SKIN_PLATE_RGB, 0x000000, 0.18)];
    [g drawInBezierPath:p angle:90];
    [mix(OSI_SKIN_PLATE_RGB, 0x000000, 0.45) setStroke];
    p.lineWidth = 1;
    [p stroke];
    drawFitted(nsstr(c->label), NSInsetRect(r, 14, 4), 24, NSFontWeightHeavy, rgb(OSI_SKIN_PLATE_TEXT), 2.0);
}

- (void)drawRect:(NSRect)dirty
{
    (void)dirty;
    /* the window's own colour behind (the captions sit on it) */
    [[NSColor windowBackgroundColor] setFill];
    NSRectFill([self bounds]);
    for (int i = 0; i < _n; i++) {
        const osi_control *c = &_ctl[i];
        const BOOL lit = _lit[i];
        switch (c->kind) {
        case OSI_CTL_DECK: {
            const NSRect r = [self rectOf:c];
            NSBezierPath *p = [NSBezierPath bezierPathWithRoundedRect:r xRadius:10 yRadius:10];
            [rgb(OSI_SKIN_DECK_RGB) setFill];
            [p fill];
            [rgb(OSI_SKIN_DECK_DARK) setStroke];
            p.lineWidth = 4;
            [[NSGraphicsContext currentContext] saveGraphicsState];
            [p addClip];
            [p stroke];
            [[NSGraphicsContext currentContext] restoreGraphicsState];
            break;
        }
        case OSI_CTL_PLATE:
            [self drawPlate:c];
            break;
        case OSI_CTL_KEY:
        case OSI_CTL_LATCH:
        case OSI_CTL_BREAK:
            [self drawKey:c lit:lit];
            break;
        case OSI_CTL_STICK:
            [self drawStick:c];
            break;
        case OSI_CTL_JOY_DIR:
            [self drawArrow:c lit:lit];
            break;
        case OSI_CTL_JOY_FIRE:
            [self drawFire:c lit:lit];
            break;
        case OSI_CTL_CAPTION: {
            const NSRect r = [self rectOf:c];
            NSDictionary *attrs = @{ NSFontAttributeName: [NSFont boldSystemFontOfSize:12],
                                     NSForegroundColorAttributeName: [NSColor labelColor] };
            [nsstr(c->label) drawAtPoint:NSMakePoint(r.origin.x + 2, r.origin.y + 2) withAttributes:attrs];
            break;
        }
        default:
            break;
        }
    }
}

/* ---- the mouse ------------------------------------------------------------------------- */

/* The part under a point (view points), or -1. */
- (int)partAt:(NSPoint)p
{
    if (!_ctl) return -1;
    return osisession_controls_hit(_machine, (float)((p.x - MARGIN) / UNIT), (float)((p.y - MARGIN) / UNIT));
}

- (void)setStickMask:(unsigned)mask
{
    if (mask == _downMask) return;
    _downMask = mask;
    osisession_pointer_joy(_session, _downPort, mask);
}

- (void)letGo
{
    if (_downTarget >= 0) osisession_pointer_press(_session, _downTarget, 0);
    if (_downPort >= 0) osisession_pointer_joy(_session, _downPort, 0);
    _downTarget = -1;
    _downPort = -1;
    _downMask = 0;
    _downIdx = -1;
}

- (void)mouseDown:(NSEvent *)e
{
    [self letGo];
    const NSPoint p = [self convertPoint:[e locationInWindow] fromView:nil];
    const int idx = [self partAt:p];
    if (idx < 0 || idx >= _n) return;
    const osi_control *c = &_ctl[idx];
    switch (c->kind) {
    case OSI_CTL_KEY:
    case OSI_CTL_LATCH:
    case OSI_CTL_BREAK:
    case OSI_CTL_JOY_DIR:
    case OSI_CTL_JOY_FIRE:
        if (c->target < 0) return;
        if (self.mapping) {
            [self.owner mapPick:c->target];
            return;
        }
        _downIdx = idx;
        _downTarget = c->target;
        osisession_pointer_press(_session, c->target, 1);
        break;
    case OSI_CTL_STICK:
        if (self.mapping || c->port < 0) return;
        _downIdx = idx;
        _downPort = c->port;
        [self dragTo:p];
        break;
    default:
        return;
    }
    [self poll];
}

- (void)dragTo:(NSPoint)p
{
    if (_downIdx < 0) return;
    if (_downPort >= 0) {
        NSPoint ctr;
        CGFloat R;
        if (![self stickOfPort:_downPort centre:&ctr radius:&R]) return;
        [self setStickMask:osisession_stick_from_vector((float)(p.x - ctr.x), (float)(p.y - ctr.y), (float)R)];
        [self poll];
        return;
    }
    /* a key or button: dragging off it lets go */
    if (!NSPointInRect(p, [self rectOf:&_ctl[_downIdx]])) {
        [self letGo];
        [self poll];
    }
}

- (void)mouseDragged:(NSEvent *)e
{
    [self dragTo:[self convertPoint:[e locationInWindow] fromView:nil]];
}

- (void)mouseUp:(NSEvent *)e
{
    (void)e;
    if (_downIdx < 0) return;
    [self letGo];
    [self poll];
}
@end

@implementation OsiControllersPanel
- (void)keyDown:(NSEvent *)e { [self.owner panelKeyDown:e]; }
- (void)keyUp:(NSEvent *)e { [self.owner panelKeyUp:e]; }
- (void)flagsChanged:(NSEvent *)e { [self.owner panelFlagsChanged:e]; }
/* Escape is a C1P key (or cancels a Map pick), not "close the panel". */
- (void)cancelOperation:(id)sender { (void)sender; }
@end

/* ---- the panel ------------------------------------------------------------------- */

@implementation OsiControllersWindow {
    osisession *_session;
    OsiAppKeyHandler _appKeys;
    OsiControllersPanel *_panel;
    OsiFlippedView *_content;
    OsiConsoleView *_console;
    NSTextField *_padsTitle;
    NSTextField *_noPads;
    NSTextField *_padName[MAX_PAD_ROWS];
    NSTextField *_padEff[MAX_PAD_ROWS];     /* each pad's "drives player N" */
    NSPopUpButton *_padAssign[MAX_PAD_ROWS];
    int _padRows;
    unsigned _padGeneration;
    NSButton *_mapButton;
    NSButton *_defaultsButton;
    NSButton *_showKeysBox;
    NSTextField *_pickLabel;
    NSPopUpButton *_pickPopup;              /* every valid target, for Map */
    NSMutableArray<NSNumber *> *_pickTargets;   /* the target of each popup item */
    NSButton *_helpButton;
    NSTextField *_hint;
    NSTimer *_timer;
    int _slow;
    int _builtMachine;
    uint32_t _swallowKey;                   /* the key Map took: its repeats and release too */
    /* -2 idle, -1 armed and waiting for a control, >= 0 waiting for a key or
     * gamepad button to bind to that target */
    int _mapState;
    BOOL _placed;
}

- (instancetype)initWithSession:(osisession *)session appKeys:(OsiAppKeyHandler)appKeys
{
    self = [super init];
    if (!self) return nil;
    _session = session;
    _appKeys = [appKeys copy];
    _mapState = -2;
    _builtMachine = -1;
    _padGeneration = (unsigned)-1;

    _panel = [[OsiControllersPanel alloc]
        initWithContentRect:NSMakeRect(0, 0, 700, 560)
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskUtilityWindow)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    [_panel setTitle:@"Controllers"];
    /* Floats above the machine's window, a full-screen one too. */
    [_panel setLevel:NSFloatingWindowLevel];
    [_panel setCollectionBehavior:NSWindowCollectionBehaviorFullScreenAuxiliary];
    [_panel setReleasedWhenClosed:NO];
    [_panel setBecomesKeyOnlyIfNeeded:NO];
    _panel.owner = self;
    [_panel setDelegate:self];
    OsiSetHelpContext(_panel, @"controllers");

    _content = [[OsiFlippedView alloc] initWithFrame:NSMakeRect(0, 0, 700, 560)];
    [_content setAutoresizesSubviews:NO];
    [_panel setContentView:_content];

    _console = [[OsiConsoleView alloc] initWithFrame:NSZeroRect];
    _console.owner = self;
    _console.session = _session;
    _console.mapTarget = -1;
    {
        /* the older spellings are read when the key is absent */
        int saved = osisession_get_int(_session, "controllers_show_bindings", -1);
        if (saved < 0) saved = osisession_get_int(_session, "controllers_bindings", -1);
        if (saved < 0) saved = osisession_get_int(_session, "controllers_key_names", -1);
        if (saved < 0) saved = osisession_get_int(_session, "show_bindings", -1);
        _console.showKeys = saved > 0;
    }
    [_content addSubview:_console];

    /* Gamepads: one row per pad, its name, the player it drives and the one it
     * is set to; rows reserved, so pads coming and going keep the size. */
    _padsTitle = [NSTextField labelWithString:@"Gamepads"];
    [_padsTitle setFont:[NSFont boldSystemFontOfSize:12]];
    [_content addSubview:_padsTitle];
    _noPads = [NSTextField labelWithString:@"No gamepads connected"];
    [_noPads setTextColor:[NSColor secondaryLabelColor]];
    [_content addSubview:_noPads];
    for (int i = 0; i < MAX_PAD_ROWS; i++) {
        _padName[i] = [NSTextField labelWithString:@""];
        [_padName[i] setLineBreakMode:NSLineBreakByTruncatingTail];
        [_content addSubview:_padName[i]];
        _padEff[i] = [NSTextField labelWithString:@""];
        [_padEff[i] setTextColor:[NSColor secondaryLabelColor]];
        [_padEff[i] setAlignment:NSTextAlignmentRight];
        [_content addSubview:_padEff[i]];
        /* -1 = automatic (connection order), 0 and 1 = that player */
        _padAssign[i] = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
        [_padAssign[i] addItemsWithTitles:@[@"Automatic", @"Joystick 1", @"Joystick 2"]];
        _padAssign[i].tag = i;
        _padAssign[i].target = self;
        _padAssign[i].action = @selector(padAssignChanged:);
        [_padAssign[i] setRefusesFirstResponder:YES];
        [_content addSubview:_padAssign[i]];
    }

    _mapButton = [NSButton buttonWithTitle:@"Map" target:self action:@selector(toggleMap:)];
    [_mapButton setRefusesFirstResponder:YES];
    [_content addSubview:_mapButton];
    _defaultsButton = [NSButton buttonWithTitle:@"Reset Controls" target:self action:@selector(restoreDefaults:)];
    [_defaultsButton setRefusesFirstResponder:YES];
    [_content addSubview:_defaultsButton];
    _showKeysBox = [NSButton checkboxWithTitle:@"Show bindings" target:self action:@selector(toggleShowKeys:)];
    [_showKeysBox setState:_console.showKeys ? NSControlStateValueOn : NSControlStateValueOff];
    [_showKeysBox setRefusesFirstResponder:YES];
    [_content addSubview:_showKeysBox];
    _pickLabel = [NSTextField labelWithString:@"Control"];
    [_content addSubview:_pickLabel];
    _pickPopup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    _pickTargets = [NSMutableArray array];
    for (int t = 0; t < OSI_TARGET_COUNT; t++) {
        if (!osi_target_valid(t)) continue;
        [_pickTargets addObject:@(t)];
        [[_pickPopup menu] addItemWithTitle:nsstr(osi_target_name(t)) action:nil keyEquivalent:@""];
    }
    _pickPopup.target = self;
    _pickPopup.action = @selector(pickChanged:);
    [_pickPopup setRefusesFirstResponder:YES];
    [_content addSubview:_pickPopup];
    _helpButton = OsiHelpButton(@"controllers");
    [_helpButton setRefusesFirstResponder:YES];
    [_content addSubview:_helpButton];
    _hint = [NSTextField wrappingLabelWithString:@""];
    [_hint setFont:[NSFont systemFontOfSize:[NSFont smallSystemFontSize]]];
    [_hint setTextColor:[NSColor secondaryLabelColor]];
    [_hint setMaximumNumberOfLines:2];
    [[_hint cell] setTruncatesLastVisibleLine:YES];
    [_content addSubview:_hint];

    [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(occlusionChanged:)
                                                 name:NSWindowDidChangeOcclusionStateNotification
                                               object:_panel];

    [self setMapState:-2];
    [self rebuild];
    return self;
}

- (void)dealloc
{
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    [_timer invalidate];
    [_panel setDelegate:nil];
}

/* ---- the console ------------------------------------------------------------------- */

- (int)machineNow
{
    const int m = osisession_get_int(_session, "machine", OSI_MACHINE_C1P_SERIES2);
    return m >= 0 && m < OSI_MACHINE_COUNT ? m : OSI_MACHINE_C1P_SERIES2;
}

/* A new content size with the top-left corner where it was. */
- (void)fitPanel:(NSSize)size
{
    const NSRect frame = [_panel frame];
    NSRect content = [_panel contentRectForFrameRect:frame];
    if (NSEqualSizes(content.size, size)) return;
    content.size = size;
    NSRect next = [_panel frameRectForContentRect:content];
    next.origin.x = frame.origin.x;
    next.origin.y = NSMaxY(frame) - next.size.height;
    [_panel setFrame:next display:YES];
}

- (void)relayout
{
    const NSSize cs = _console.contentSize;
    const CGFloat w = cs.width;
    const CGFloat inner = w - 2 * MARGIN;
    const CGFloat padsY = cs.height + MARGIN;
    const CGFloat rowsY = padsY + TITLE_H;
    const CGFloat mapY = rowsY + MAX_PAD_ROWS * ROW_H + 8;
    const CGFloat hintY = mapY + BTN_H + 8;
    const CGFloat total = hintY + 34 + MARGIN;

    [self fitPanel:NSMakeSize(w, total)];
    [_console setFrame:NSMakeRect(0, 0, cs.width, cs.height)];
    [_padsTitle setFrame:NSMakeRect(MARGIN, padsY, 200, 16)];
    [_noPads setFrame:NSMakeRect(MARGIN, rowsY + 4, inner, 18)];
    for (int i = 0; i < MAX_PAD_ROWS; i++) {
        const CGFloat y = rowsY + i * ROW_H;
        [_padName[i] setFrame:NSMakeRect(MARGIN, y + 4, inner - POPUP_W - EFF_W - 16, 18)];
        [_padEff[i] setFrame:NSMakeRect(MARGIN + inner - POPUP_W - EFF_W - 8, y + 4, EFF_W, 18)];
        [_padAssign[i] setFrame:NSMakeRect(MARGIN + inner - POPUP_W, y, POPUP_W, 25)];
    }
    [_mapButton setFrame:NSMakeRect(MARGIN, mapY, 64, BTN_H)];
    [_defaultsButton setFrame:NSMakeRect(MARGIN + 70, mapY, 112, BTN_H)];
    [_showKeysBox setFrame:NSMakeRect(MARGIN + 192, mapY + 3, 120, 22)];
    [_pickLabel setFrame:NSMakeRect(MARGIN + 324, mapY + 5, 50, 18)];
    [_pickPopup setFrame:NSMakeRect(MARGIN + 376, mapY, 190, 25)];
    [_helpButton setFrameOrigin:NSMakePoint(w - MARGIN - _helpButton.frame.size.width, mapY + 2)];
    [_hint setFrame:NSMakeRect(MARGIN, hintY, inner, 34)];
    [_console setNeedsDisplay:YES];
}

- (void)rebuild
{
    [self letGo];
    _builtMachine = [self machineNow];
    [_console configureForMachine:_builtMachine];
    [self relayout];
    [self refreshLabels];
}

/* Lets go of what the mouse holds in this panel. */
- (void)letGo
{
    [_console letGo];
}

/* ---- Map mode --------------------------------------------------------------------- */

- (NSString *)legendForTarget:(int)target
{
    return keyName(osisession_binding_get(_session, target).keysym);
}

/* What is bound to a target, for the status line. */
- (NSString *)bindingText:(int)target
{
    const osi_binding b = osisession_binding_get(_session, target);
    NSString *key = keyName(b.keysym);
    NSString *text = key.length ? key : @"no key";
    if (b.button != OSI_PAD_BTN_NONE)
        text = [NSString stringWithFormat:@"%@, pad %@", text, nsstr(osi_pad_button_name(b.button))];
    return text;
}

/* In Map mode nothing is lit and every control shows what is bound to it. */
- (void)refreshLabels
{
    const BOOL mapping = _mapState != -2;
    _console.mapping = mapping;
    _console.mapTarget = _mapState >= 0 ? _mapState : -1;
    [_console setNeedsDisplay:YES];
    [_console poll];
}

- (void)setMapState:(int)state
{
    _mapState = state;
    if (state >= 0) {
        [self letGo];
        osisession_gamepad_capture_begin(_session);
        _hint.stringValue = [NSString stringWithFormat:@"Press a key or a gamepad button for %@ (now: %@). Esc cancels.",
                             nsstr(osi_target_name(state)), [self bindingText:state]];
    } else {
        osisession_gamepad_capture_cancel(_session);
        _hint.stringValue = state == -1
            ? @"Click a control, or choose one from the list, to remap it."
            : @"Click and hold keys, arrows and fire; drag a stick's base for the joystick. Held keys and "
              @"gamepad buttons light up.";
    }
    [_mapButton setTitle:(state == -2 ? @"Map" : @"Done")];
    _mapButton.bezelColor = state == -2 ? nil : rgb(OSISESSION_ACCENT_RGB);
    _pickPopup.enabled = state != -2;
    if (state >= 0) {
        const NSUInteger at = [_pickTargets indexOfObject:@(state)];
        if (at != NSNotFound) [_pickPopup selectItemAtIndex:(NSInteger)at];
    }
    [self refreshLabels];
}

/* A control clicked on the picture in Map mode. */
- (void)mapPick:(int)target
{
    if (_mapState != -2) [self setMapState:target];
}

- (void)pickChanged:(NSPopUpButton *)sender
{
    if (_mapState == -2) return;
    const NSInteger i = sender.indexOfSelectedItem;
    if (i >= 0 && i < (NSInteger)[_pickTargets count]) [self setMapState:[_pickTargets[(NSUInteger)i] intValue]];
}

- (void)showBound:(NSString *)name target:(int)target stolen:(const char *)stolen
{
    NSString *what = nsstr(osi_target_name(target));
    _hint.stringValue = stolen[0]
        ? [NSString stringWithFormat:@"%@ is now %@ (it was %@)", what, name, nsstr(stolen)]
        : [NSString stringWithFormat:@"%@ is now %@", what, name];
}

- (void)bindKey:(uint32_t)keysym swallow:(BOOL)swallow
{
    char stolen[128];
    stolen[0] = '\0';
    const int target = _mapState;
    osisession_binding_set_key(_session, target, keysym, stolen, (int)sizeof stolen);
    if (swallow) _swallowKey = keysym;
    [self setMapState:-1];   /* stay armed: remapping several in a row is normal */
    [self showBound:keyName(keysym) target:target stolen:stolen];
}

- (void)pollCapture
{
    int button = OSI_PAD_BTN_NONE;
    char stolen[128];
    if (_mapState < 0 || !osisession_gamepad_capture_poll(_session, &button)) return;
    stolen[0] = '\0';
    const int target = _mapState;
    osisession_binding_set_button(_session, target, button, stolen, (int)sizeof stolen);
    [self setMapState:-1];
    [self showBound:nsstr(osi_pad_button_name(button)) target:target stolen:stolen];
}

- (void)toggleMap:(id)sender
{
    (void)sender;
    [self setMapState:(_mapState == -2 ? -1 : -2)];
}

- (void)restoreDefaults:(id)sender
{
    (void)sender;
    osisession_bindings_reset(_session);
    [self refreshLabels];
    _hint.stringValue = @"Default bindings restored";
}

- (void)toggleShowKeys:(id)sender
{
    (void)sender;
    const BOOL on = [_showKeysBox state] == NSControlStateValueOn;
    osisession_set_int(_session, "controllers_show_bindings", on ? 1 : 0);
    _console.showKeys = on;
    [_console setNeedsDisplay:YES];
}

/* ---- gamepads ----------------------------------------------------------------------- */

- (void)refreshPadPorts
{
    for (int i = 0; i < _padRows; i++) {
        const int eff = osisession_gamepad_effective_port(_session, i);
        NSString *text = eff >= 0 ? [NSString stringWithFormat:@"drives joystick %d", eff + 1] : @"drives nothing";
        if (![_padEff[i].stringValue isEqualToString:text]) _padEff[i].stringValue = text;
    }
}

- (void)refreshPads
{
    const int n = osisession_gamepad_count(_session);
    _padGeneration = osisession_gamepad_generation(_session);
    _padRows = n < MAX_PAD_ROWS ? (n > 0 ? n : 0) : MAX_PAD_ROWS;
    _noPads.hidden = n > 0;
    for (int i = 0; i < MAX_PAD_ROWS; i++) {
        const BOOL shown = i < _padRows;
        _padName[i].hidden = !shown;
        _padEff[i].hidden = !shown;
        _padAssign[i].hidden = !shown;
        if (!shown) continue;
        char name[128];
        name[0] = '\0';
        osisession_gamepad_name(_session, i, name, (int)sizeof name);
        _padName[i].stringValue = nsstr(name);
        _padName[i].toolTip = nsstr(name);
        const int assign = osisession_gamepad_assignment(_session, i);
        [_padAssign[i] selectItemAtIndex:(assign < 0 || assign >= OSI_PLAYERS ? 0 : assign + 1)];
    }
    [self refreshPadPorts];
}

- (void)padAssignChanged:(NSPopUpButton *)sender
{
    const int sel = (int)sender.indexOfSelectedItem;
    osisession_gamepad_assign(_session, (int)sender.tag, sel <= 0 ? -1 : sel - 1);
    [self refreshPadPorts];
}

/* ---- the poll ----------------------------------------------------------------------- */

/* 30 Hz while the panel can be seen: what is held and the gamepad capture;
 * every 250 ms the hot-plugged pads, auto-assignment and a machine change in
 * Settings. */
- (void)tick
{
    if (_mapState >= 0) [self pollCapture];
    if (++_slow >= SLOW_TICKS) {
        _slow = 0;
        if (osisession_gamepad_generation(_session) != _padGeneration) [self refreshPads];
        else [self refreshPadPorts];
        if ([self machineNow] != _builtMachine) [self rebuild];
    }
    [_console poll];
}

/* The timer runs only while the panel is on screen and not occluded or
 * hidden with its app. */
- (void)updateTimer
{
    const BOOL want = [_panel isVisible] && ([_panel occlusionState] & NSWindowOcclusionStateVisible);
    if (want && !_timer) {
        __weak OsiControllersWindow *weakSelf = self;
        _timer = [NSTimer scheduledTimerWithTimeInterval:1.0 / 30 repeats:YES block:^(NSTimer *t) {
            (void)t;
            [weakSelf tick];
        }];
        _timer.tolerance = 0.005;
    } else if (!want && _timer) {
        [_timer invalidate];
        _timer = nil;
    }
}

- (void)occlusionChanged:(NSNotification *)note
{
    (void)note;
    [self updateTimer];
}

/* ---- the keyboard ------------------------------------------------------------------- */

- (void)panelKeyDown:(NSEvent *)e
{
    if ([e modifierFlags] & NSEventModifierFlagCommand) return;
    const uint32_t ks = OsiKeysymFromEvent(e);
    if (!ks) return;
    if (_swallowKey && ks == _swallowKey) return;
    if ([e isARepeat] && _mapState != -2) return;
    if (ks == OSI_KEYSYM_F1 || ks == OSI_KEYSYM_F9 || ks == OSI_KEYSYM_F11 || ks == OSI_KEYSYM_F12) {
        if ([e isARepeat]) return;
        if (_appKeys) _appKeys(ks);
        return;
    }
    if (_mapState >= 0) {
        /* the next key is the binding; Esc backs out of the pick */
        if (ks == OSI_KEYSYM_ESCAPE) [self setMapState:-1];
        else [self bindKey:ks swallow:YES];
        return;
    }
    if (_mapState == -1) return;    /* armed: typing does nothing */
    /* a key bound to a system action goes to the app's queue, as a gamepad's does */
    const int sa = osisession_key_sysaction(_session, ks);
    if (sa >= 0) {
        if (![e isARepeat]) osisession_sysaction_post(_session, sa);
        return;
    }
    osisession_key_event(_session, ks, OsiUnicodeFromEvent(e), 1, OsiModsFromFlags([e modifierFlags]),
                         [e isARepeat] ? 1 : 0);
}

- (void)panelKeyUp:(NSEvent *)e
{
    const uint32_t ks = OsiKeysymFromEvent(e);
    if (!ks) return;
    if (_swallowKey && ks == _swallowKey) {
        _swallowKey = 0;
        return;
    }
    osisession_key_event(_session, ks, OsiUnicodeFromEvent(e), 0, OsiModsFromFlags([e modifierFlags]), 0);
}

/* Shift, Control and Option bind too (Command is the menus'); otherwise
 * they are the console's. A release always goes through. */
- (void)panelFlagsChanged:(NSEvent *)e
{
    int down = 0;
    const uint32_t ks = OsiKeysymFromFlagsChange(e, &down);
    if (!ks) return;
    if (_mapState >= 0 && down) {
        [self bindKey:ks swallow:NO];
        return;
    }
    if (_mapState != -2 && down) return;
    osisession_key_event(_session, ks, 0, down, OsiModsFromFlags([e modifierFlags]), 0);
}

/* ---- the window --------------------------------------------------------------------- */

/* Hidden: Map disarmed, nothing held, no polling. */
- (void)quiesce
{
    [self setMapState:-2];
    [self letGo];
    _swallowKey = 0;
    [_timer invalidate];
    _timer = nil;
}

- (void)show
{
    if ([self machineNow] != _builtMachine) [self rebuild];
    [self refreshPads];
    [self setMapState:-2];
    if (!_placed) {
        [_panel center];
        _placed = YES;
    }
    [_panel makeFirstResponder:nil];    /* the panel itself takes the keys */
    [_panel makeKeyAndOrderFront:nil];
    [self updateTimer];
}

- (void)hide
{
    [_panel orderOut:nil];
    [self quiesce];
}

- (void)toggle
{
    if ([self isVisible]) [self hide];
    else [self show];
}

- (BOOL)isVisible
{
    return [_panel isVisible];
}

- (void)refresh
{
    if ([self isVisible]) {
        [self rebuild];
        [self refreshPads];
    } else {
        _builtMachine = -1;     /* rebuilt when next shown */
    }
}

/* Only what this panel's mouse holds: the main window releases its own. */
- (void)windowDidResignKey:(NSNotification *)note
{
    (void)note;
    [self letGo];
    _swallowKey = 0;    /* its release goes elsewhere */
}

- (void)windowWillClose:(NSNotification *)note
{
    (void)note;
    [self quiesce];
}
@end
