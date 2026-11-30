/*
 * Debugger window (AppKit) over this app's Challenger 1P (6502) debugger
 * engine, via core/include/osidebug.h, osimemtools.h and osividtab.h. Mirrors
 * the family's other debuggers tab for tab: Console, Disassembly, Memory,
 * Breakpoints, Watches, Card & I/O, Trace, History, Video, Sound, Symbols,
 * FujiNet. The registers sit in a strip under the tabs (A X Y S, P with its
 * N V B D I Z C bits as letters, PC; editable while stopped; the cycle, frame
 * and line counters and JAM / in-reset read-only); any tab can be popped out
 * into a window of its own (Pop Out / Dock).
 *
 * The Memory tab has the four address spaces (CPU, Screen, Colour, Card RAM).
 * Go To, Find, Poke, the highlights, the watches and Show in Memory all work
 * in the space that is selected; CPU rows are labelled by the memory map's
 * region, screen and colour rows with their row and column.
 *
 * Opening the window attaches the engine, which stops the machine; closing
 * it (F12, the close button, the menu) detaches, and the machine runs on.
 *
 * A 100 ms NSTimer polls osidebug_generation() and refreshes only the tab
 * on show, and only when the generation changed (a stop, a resume, a step, a
 * command, an edit). While the machine runs, that tab's live values refresh
 * twice a second (every fifth tick). After a step the window waits a moment
 * (~40 ms) for the stop to settle before it reads anything back; a longer run
 * (Frame, Step Out) is picked up by the poll when it stops. A new
 * osidebug_stop_serial() (not a mere refresh) puts the Disassembly back on
 * the PC and the Memory tab on it too, and the status line says why it stopped.
 *
 * Keys work anywhere in the window (a local key monitor, so the console's
 * field takes them too): F5 stop/run, F7 step, F8 step over, Shift+F8 step
 * out, F12 close. F1 (and the Help button) open the tab's Help.
 *
 * OSI_DEBUGGER_TAB picks the tab shown first: an index (0 Console,
 * 1 Disassembly, 2 Memory, 3 Breakpoints, 4 Watches, 5 Card & I/O, 6 Trace,
 * 7 History, 8 Video, 9 Sound, 10 Symbols, 11 FujiNet) or the start of a tab's
 * name ("card", "memory"; "prompt" for the console, "io" for Card & I/O). For
 * captures: OSI_WATCH (a comma list; an item may start "vram:", "color:" or
 * "card:" for another space), OSI_WATCH_BREAK, OSI_MEM_GOTO (the same
 * prefixes), OSI_HISTORY=1 and OSI_POPOUT=<tab>. The Video tab reads
 * OSI_DEBUGGER_VIDEO_*.
 *
 * Highlights: the PC's line is the putty accent with dark ink on it, an
 * enabled breakpoint's marker a red dot and a disabled one's a grey ring,
 * labels and comments grey; the Run button is the accent while stopped.
 *
 * The Video tab (VideoTab.m, over osividtab.h) shows the picture in six views
 * with overlays, hover/pin inspection, the registers, the colours, the
 * character rows, the write log and the timing. The FujiNet tab shows every
 * FujiBus packet between the C1P's card and FujiNet, both ways, with hex,
 * beside the card's link state (osidebug_fujinet_*).
 *
 * NOT COMPILED OR RUN HERE (no Cocoa SDK on the Linux dev box): checked on
 * the macOS CI runner and against a hand-written Cocoa stub.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#import "DebuggerWindow.h"

#import "../KeyForward.h"
#import "../help/HelpWindow.h"
#import "VideoTab.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "osidebug.h"
#include "osimemtools.h"

#define DISASM_WINDOW 48
#define MAX_BPS 64
#define NUM_REGS 6             /* A X Y S P PC */
#define NUM_FLAGS 7            /* N V B D I Z C */
#define NUM_SPACES 4           /* CPU, Screen, Colour, Card RAM */
#define MEM_ROWS 40            /* the hex dump: 16 bytes a row */
#define MEM_BYTES (MEM_ROWS * 16)
#define MAX_REGIONS 64
#define FUJI_PACKETS_MAX 512   /* FujiNet packets shown */
#define IOEV_MAX 400           /* I/O register accesses shown */
#define SNDEV_FETCH 2000       /* I/O events read to find the sound ones */
#define SNDEV_MAX 200          /* sound register writes shown */
#define TAB_CONSOLE 0          /* the tabs, in order */
#define TAB_DISASM 1
#define TAB_MEMORY 2
#define TAB_BREAKS 3
#define TAB_WATCHES 4
#define TAB_CART 5
#define TAB_TRACE 6
#define TAB_HIST 7
#define TAB_VIDEO 8
#define TAB_SOUND 9
#define TAB_SYMBOLS 10
#define TAB_FUJINET 11
#define NUM_TABS 12
#define HIST_RING 65536        /* the engine's trace ring */
#define HIST_SHOWN 2000        /* the newest matching lines a tab shows */
#define TRACE_TICKS 4          /* 4 x 100 ms: the Trace tab's live refresh */
#define LIVE_TICKS 5           /* 5 x 100 ms: the live refresh while running */
#define SOUND_LEVEL_MAX 255    /* the DAC's full scale */

static OsiDebuggerWindow *g_debugger;

/* The ink on the accent fill: the putty is light, so the text on it is dark. */
static NSColor *accentInk(void)
{
    return [NSColor colorWithSRGBRed:((OSISESSION_ACCENT_DARK_RGB >> 16) & 0xff) / 255.0
                               green:((OSISESSION_ACCENT_DARK_RGB >> 8) & 0xff) / 255.0
                                blue:(OSISESSION_ACCENT_DARK_RGB & 0xff) / 255.0
                               alpha:1.0];
}

/* Toggled-on look for a push button: accent bezel and a dark title. Off
 * restores the plain bezel and title. Call again after setting a new title
 * on a button that is on (a plain title drops the attributed one). */
static void setButtonAccent(NSButton *button, BOOL on)
{
    if (!button) return;
    NSString *title = [button.title copy];
    if (on) {
        NSMutableParagraphStyle *para = [[NSMutableParagraphStyle alloc] init];
        para.alignment = NSTextAlignmentCenter;
        button.bezelColor = OsiAccentColor();
        button.attributedTitle = [[NSAttributedString alloc]
            initWithString:title
                attributes:@{
                    NSFontAttributeName: button.font ?: [NSFont systemFontOfSize:[NSFont systemFontSize]],
                    NSForegroundColorAttributeName: accentInk(),
                    NSParagraphStyleAttributeName: para
                }];
    } else {
        button.bezelColor = nil;
        button.title = title;       /* drops the attributed title */
    }
}

/* An enabled breakpoint's marker: the same red in every toolkit's debugger. */
static NSColor *breakpointRed(void)
{
    return [NSColor colorWithSRGBRed:0xE0 / 255.0 green:0x1B / 255.0 blue:0x24 / 255.0 alpha:1.0];
}

/* A monospace text view for rows: a click reports its line, column and click
 * count; the wheel browses by row. The disassembly and the memory dump. */
@interface DasmTextView : NSTextView
@property (nonatomic, copy) void (^onClick)(int line, int column, NSInteger clicks);
@property (nonatomic, copy) void (^onScroll)(int rows);
@end

@implementation DasmTextView {
    CGFloat _wheel;     /* the wheel's fraction not yet scrolled */
}

- (void)mouseDown:(NSEvent *)event
{
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    NSUInteger index = [self characterIndexForInsertionAtPoint:point];
    NSString *text = self.string;
    if (index > text.length) index = text.length;
    int line = 0;
    NSUInteger lineStart = 0;
    for (NSUInteger i = 0; i < index; i++)
        if ([text characterAtIndex:i] == '\n') { line++; lineStart = i + 1; }
    if (self.onClick) self.onClick(line, (int)(index - lineStart), event.clickCount);
}

- (void)scrollWheel:(NSEvent *)event
{
    /* a notch is a few rows; a trackpad's pixels are many */
    _wheel += event.hasPreciseScrollingDeltas ? -event.scrollingDeltaY / 8.0 : -event.scrollingDeltaY * 3.0;
    const int rows = (int)_wheel;
    if (rows == 0) return;
    _wheel -= rows;
    if (self.onScroll) self.onScroll(rows);
}
@end

/* The Symbols list: a click reports the clicked line (the wheel scrolls it
 * as any text view does). */
@interface SymbolTextView : NSTextView
@property (nonatomic, copy) void (^onClickLine)(int line);
@end

@implementation SymbolTextView
- (void)mouseDown:(NSEvent *)event
{
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    NSUInteger index = [self characterIndexForInsertionAtPoint:point];
    NSString *text = self.string;
    if (index > text.length) index = text.length;
    int line = 0;
    for (NSUInteger i = 0; i < index; i++)
        if ([text characterAtIndex:i] == '\n') line++;
    if (self.onClickLine) self.onClickLine(line);
}
@end

/* ---- the keyboard matrix -------------------------------------------------------- */

#define KM_HDR_W   16.0
#define KM_HDR_H   14.0
#define KM_CELL_W  66.0
#define KM_CELL_H  22.0

/* The C1P's 8 x 8 keyboard matrix: a cell a key (named by osi_key_name), filled
 * in the accent while the machine sees it down, the selected row (a 0 in its
 * bit of $DF00) outlined; the joysticks share the matrix's wires. */
@interface OsiKeyMatrixView : NSView
- (void)setIo:(const osidebug_io *)io;
@end

@implementation OsiKeyMatrixView {
    uint8_t _matrix[8];
    uint8_t _select;
    BOOL _lock, _break, _have;
}
- (BOOL)isFlipped { return YES; }
- (NSSize)intrinsicContentSize
{
    return NSMakeSize(KM_HDR_W + 8 * KM_CELL_W + 2, KM_HDR_H + 8 * KM_CELL_H + 2);
}

- (void)setIo:(const osidebug_io *)io
{
    if (_have && !memcmp(_matrix, io->matrix, 8) && _select == io->row_select &&
        _lock == (io->shift_lock != 0) && _break == (io->break_held != 0))
        return;
    memcpy(_matrix, io->matrix, 8);
    _select = io->row_select;
    _lock = io->shift_lock != 0;
    _break = io->break_held != 0;
    _have = YES;
    [self setNeedsDisplay:YES];
}

- (void)drawRect:(NSRect)dirty
{
    (void)dirty;
    NSDictionary *head = @{ NSFontAttributeName: [NSFont monospacedSystemFontOfSize:9 weight:NSFontWeightRegular],
                            NSForegroundColorAttributeName: NSColor.secondaryLabelColor };
    NSMutableParagraphStyle *para = [[NSMutableParagraphStyle alloc] init];
    para.alignment = NSTextAlignmentCenter;
    para.lineBreakMode = NSLineBreakByClipping;
    NSDictionary *off = @{ NSFontAttributeName: [NSFont systemFontOfSize:9],
                           NSParagraphStyleAttributeName: para,
                           NSForegroundColorAttributeName: NSColor.labelColor };
    NSDictionary *on = @{ NSFontAttributeName: [NSFont boldSystemFontOfSize:9],
                          NSParagraphStyleAttributeName: para,
                          NSForegroundColorAttributeName: accentInk() };
    for (int i = 0; i < 8; i++) {
        [[NSString stringWithFormat:@"%d", i] drawAtPoint:NSMakePoint(KM_HDR_W + i * KM_CELL_W + KM_CELL_W / 2 - 3, 0)
                                           withAttributes:head];
        [[NSString stringWithFormat:@"%d", i] drawAtPoint:NSMakePoint(4, KM_HDR_H + i * KM_CELL_H + KM_CELL_H / 2 - 6)
                                           withAttributes:head];
    }
    for (int row = 0; row < 8; row++) {
        for (int col = 0; col < 8; col++) {
            const NSRect cell = NSMakeRect(KM_HDR_W + col * KM_CELL_W, KM_HDR_H + row * KM_CELL_H,
                                           KM_CELL_W, KM_CELL_H);
            const char *name = osi_key_name(row, col);
            const BOOL down = ((_matrix[row] >> col) & 1u) != 0;
            NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(cell, 1, 1) xRadius:3 yRadius:3];
            [(down ? OsiAccentColor() : (name ? NSColor.controlBackgroundColor
                                              : [NSColor colorWithWhite:0.5 alpha:0.12])) setFill];
            [path fill];
            [NSColor.separatorColor setStroke];
            [path stroke];
            if (!name) continue;
            NSString *text = [NSString stringWithUTF8String:name] ?: @"";
            NSDictionary *attrs = down ? on : off;
            const NSSize size = [text sizeWithAttributes:attrs];
            [text drawInRect:NSMakeRect(cell.origin.x + 1, NSMidY(cell) - size.height / 2, cell.size.width - 2,
                                        size.height)
              withAttributes:attrs];
        }
        /* the row the program selected: a 0 in its bit of $DF00 */
        if (!((_select >> row) & 1u)) {
            NSBezierPath *ring = [NSBezierPath bezierPathWithRect:
                NSMakeRect(KM_HDR_W + 0.5, KM_HDR_H + row * KM_CELL_H + 0.5, 8 * KM_CELL_W, KM_CELL_H - 1)];
            ring.lineWidth = 1.5;
            [OsiAccentTextColor() setStroke];
            [ring stroke];
        }
    }
}
@end

@interface OsiDebuggerWindow () <NSTabViewDelegate>
- (instancetype)initWithSession:(osisession *)session;
- (void)show;
- (void)refreshNow;
@end

@implementation OsiDebuggerWindow {
    osisession *_session;
    osidebug *_dbg;
    NSWindow *_window;
    NSTimer *_tick;
    id _keyMonitor;
    unsigned _seenGen;
    BOOL _wasStopped;
    int _liveTicks;
    NSTabView *_tabs;

    NSButton *_runBtn;
    NSTextField *_status;
    NSTextField *_breakAt;

    NSTextView *_conOut;
    NSTextField *_conIn;
    NSMutableArray<NSString *> *_history;
    NSInteger _historyPos;

    NSTextField *_reg[NUM_REGS];
    NSButton *_flag[NUM_FLAGS]; /* N V B D I Z C, the bits of P */
    NSTextField *_beam;

    /* Memory: the four spaces */
    NSPopUpButton *_memSpace;
    DasmTextView *_mem;
    NSScrollView *_memScroll;
    NSTextField *_memGoto, *_memWrite;
    uint32_t _memBase[NUM_SPACES];      /* the dump's first address in each space */
    BOOL _memHl;                /* a range is highlighted: Go to, a hit, a watch */
    int _memHlSpace;
    uint32_t _memHlLo, _memHlHi;
    BOOL _holdMemOnce;          /* OSI_MEM_GOTO: the first stop leaves the dump alone */
    NSPopUpButton *_srchKind;
    NSTextField *_srchEntry, *_srchNote;

    uint64_t _seenStop;         /* osidebug_stop_serial() last acted on */
    BOOL _scrolledAway;         /* the wheel moved the disassembly off the PC */
    int _traceTicks;

    NSStackView *_wtList;
    NSString *_wtSig;
    NSTextField *_wtEntry;
    NSPopUpButton *_wtSpace;

    NSTextView *_cardText, *_ioLog;
    OsiKeyMatrixView *_keyMatrix;
    NSTextField *_soundMode, *_soundInfo;
    NSProgressIndicator *_soundLevel;
    NSTextView *_soundLog;
    NSButton *_hRec[2];         /* Trace (0) and History (1) share one ring */
    NSPopUpButton *_hFilter[2];
    NSTextField *_hRange[2], *_hNote[2];
    NSTextView *_hText[2];

    NSTextField *_symFilter, *_symCount;
    SymbolTextView *_symList;
    NSMutableArray<NSNumber *> *_symAddrs;      /* the address of each line shown */
    NSMutableArray<NSNumber *> *_symBanks;      /* and its bank (-1 for none) */

    NSTabViewItem *_items[NUM_TABS];    /* each tab's item, in order */
    NSWindow *_popped[NUM_TABS];        /* its own window while popped out */

    NSButton *_followPc;
    NSTextField *_jump;
    DasmTextView *_disasm;
    uint16_t _disasmAddr;
    uint16_t _lineAddr[DISASM_WINDOW];
    int _lineCount;
    int _selAddr;               /* the Disassembly line picked for Run to Cursor, or -1 */

    OsiVideoTab *_video;            /* the Video tab (VideoTab.m) */
    BOOL _videoShown;               /* it was on show at the last refresh */

    NSPopUpButton *_bpType;
    NSTextField *_bpStart, *_bpEnd, *_bpCond, *_bpErr, *_bpStop;
    NSStackView *_bpList;
    NSString *_bpSig;

    NSTextField *_fujiNote;
    NSTextView *_fujiText, *_fujiState;
    uint64_t _fujiLast;
    int _fujiCount;             /* what the log shows: -1 forces a rebuild */
}


/* The register fields, in the strip's order, each with its osidebug_reg and
 * the hex digits it shows. */
static const struct { NSString *__unsafe_unretained name; int reg; int digits; } kRegs[NUM_REGS] = {
    { @"A", OSI_REG_A, 2 }, { @"X", OSI_REG_X, 2 }, { @"Y", OSI_REG_Y, 2 },
    { @"S", OSI_REG_S, 2 }, { @"P", OSI_REG_P, 2 }, { @"PC", OSI_REG_PC, 4 },
};

/* P's bits as checkboxes (letters N V - B D I Z C), and the register each sets. */
static const struct { NSString *__unsafe_unretained name; int reg; } kFlags[NUM_FLAGS] = {
    { @"N", OSI_REG_N }, { @"V", OSI_REG_V }, { @"B", OSI_REG_B }, { @"D", OSI_REG_D },
    { @"I", OSI_REG_I }, { @"Z", OSI_REG_Z }, { @"C", OSI_REG_C },
};

#define NUM_FILE_KINDS 9
static const char *const kFileKinds[NUM_FILE_KINDS] = {
    "dis", "mem", "vram", "color", "card", "screen", "raster", "text", "regs"
};
static NSString *const kFileTitles[NUM_FILE_KINDS] = {
    @"Disassembly…", @"Memory ($0000-$FFFF)…", @"Screen memory…", @"Colour memory…", @"Card RAM (24K)…",
    @"Screen picture (PPM)…", @"Whole raster (PPM)…", @"Screen text…", @"Registers…"
};
static NSString *const kFileNames[NUM_FILE_KINDS] = {
    @"disassembly.asm", @"memory.bin", @"screen.bin", @"colour.bin", @"card.bin", @"screen.ppm",
    @"raster.ppm", @"screen.txt", @"registers.txt"
};

/* OSI_DEBUGGER_TAB takes an index or the start of one of these. */
static const char *const kTabNames[NUM_TABS] = {
    "console", "disassembly", "memory", "breakpoints", "watches", "card", "trace", "history", "video", "sound",
    "symbols", "fujinet"
};
static NSString *const kTabTitles[NUM_TABS] = {
    @"Console", @"Disassembly", @"Memory", @"Breakpoints", @"Watches", @"Card & I/O", @"Trace", @"History",
    @"Video", @"Sound", @"Symbols", @"FujiNet"
};
/* Help's contexts (data/help/help.md), one per tab */
static NSString *const kHelpTabs[NUM_TABS] = {
    @"console", @"disassembly", @"memory", @"breakpoints", @"watches", @"card", @"trace", @"history", @"video",
    @"sound", @"symbols", @"fujinet"
};

/* The Memory tab's spaces, in osidebug_space order. */
static NSString *const kSpaceTitles[NUM_SPACES] = {
    @"CPU (the CPU's view, $0000-$FFFF)", @"Screen (offset into $D000-$D3FF)",
    @"Colour (the 630's $D400-$D7FF)", @"Card RAM (offset into the card's 24K)"
};

/* A tab by index or by the start of its name; -1 for none. */
static int tabFromText(const char *tab)
{
    if (!tab || !*tab) return -1;
    if (tab[0] >= '0' && tab[0] <= '9') return atoi(tab);
    if (!strncasecmp(tab, "prompt", strlen(tab)) && strlen(tab) > 1) return TAB_CONSOLE;
    if (!strcasecmp(tab, "cpu") || !strcasecmp(tab, "ram")) return TAB_MEMORY;
    if (!strncasecmp(tab, "io", 2) || !strncasecmp(tab, "i/o", 3) || !strncasecmp(tab, "cart", 4)) return TAB_CART;
    for (int i = 0; i < NUM_TABS; i++)
        if (!strncasecmp(tab, kTabNames[i], strlen(tab))) return i;
    return -1;
}

/* ---- helpers --------------------------------------------------------------- */

/* The engine's text as a string: control bytes dropped (a console's CRs and
 * escapes), UTF-8 if it is, otherwise Latin-1. */
static NSString *cstr(const char *text)
{
    if (!text) return @"";
    const size_t length = strlen(text);
    char *copy = malloc(length + 1);
    if (!copy) return @"";
    size_t used = 0;
    for (size_t i = 0; i < length; i++) {
        const unsigned char c = (unsigned char)text[i];
        if (c >= 0x20 || c == '\n' || c == '\t') copy[used++] = (char)c;
    }
    copy[used] = '\0';
    NSString *result = [NSString stringWithUTF8String:copy];
    if (!result) result = [[NSString alloc] initWithBytes:copy length:used encoding:NSISOLatin1StringEncoding];
    free(copy);
    return result ?: @"";
}

/* Pads a column to width (never cuts a longer one). */
static NSString *padTo(NSString *text, NSUInteger width)
{
    return text.length >= width ? text : [text stringByPaddingToLength:width withString:@" " startingAtIndex:0];
}

/* $hex, 0xhex, hexh, #dec, or bare hex. */
static BOOL parseNum(NSString *text, long *out)
{
    NSString *t = [text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    int base = 16;
    if ([t hasPrefix:@"$"]) t = [t substringFromIndex:1];
    else if ([t.lowercaseString hasPrefix:@"0x"]) t = [t substringFromIndex:2];
    else if ([t hasPrefix:@"#"]) { t = [t substringFromIndex:1]; base = 10; }
    else if (t.length > 1 && [t.lowercaseString hasSuffix:@"h"]) t = [t substringToIndex:t.length - 1];
    if (t.length == 0) return NO;
    char *end;
    long value = strtol(t.UTF8String, &end, base);
    if (*end) return NO;
    *out = value;
    return YES;
}

/* A value as the fields take it: a label, or $hex, 0xhex, hexh, #dec or bare
 * hex digits. On failure the reason is in *why. */
- (BOOL)evaluate:(NSString *)text into:(long *)out why:(NSString **)why
{
    NSString *t = [text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    long value;
    if (t.length == 0) {
        if (why) *why = @"nothing entered";
        return NO;
    }
    const int label = osidebug_label_address(_dbg, t.UTF8String);
    if (label >= 0) {
        *out = label;
        return YES;
    }
    if (parseNum(t, &value)) {
        *out = value;
        return YES;
    }
    if (why) *why = @"not a number or label";
    return NO;
}

/* An address: the above, within $0000-$FFFF. -1 when it is not one. */
- (int)resolveAddr:(NSString *)text why:(NSString **)why
{
    long value;
    if (![self evaluate:text into:&value why:why]) return -1;
    if (value < 0 || value > 0xFFFF) {
        if (why) *why = @"out of range ($0000-$FFFF)";
        return -1;
    }
    return (int)value;
}

/* A space by its short name ("cpu", "vram", "color", "card"); -1 for none. */
static int spaceFromName(NSString *name)
{
    if (name.length == 0) return -1;
    for (int space = 0; space < NUM_SPACES; space++)
        if ([[NSString stringWithUTF8String:osimem_space_name(space)] caseInsensitiveCompare:name] == NSOrderedSame)
            return space;
    return -1;
}

/* "vram:4,5" is space VRAM and "4,5"; any other text keeps `fallback`. */
static int splitSpace(NSString *item, int fallback, NSString **rest)
{
    NSString *text = [item stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    const NSRange colon = [text rangeOfString:@":"];
    if (colon.location != NSNotFound) {
        const int space = spaceFromName([[text substringToIndex:colon.location]
            stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]]);
        if (space >= 0) {
            *rest = [[text substringFromIndex:colon.location + 1]
                stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
            return space;
        }
    }
    *rest = text;
    return fallback;
}

/* Hex digits of an address in a space's dump. */
static int memDigits(int space)
{
    return space == OSI_SPACE_CPU || space == OSI_SPACE_CARD ? 4 : 3;
}

static NSFont *monoFont(void)
{
    return [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
}

static NSDictionary *monoAttrs(void)
{
    return @{ NSFontAttributeName: monoFont(), NSForegroundColorAttributeName: NSColor.textColor };
}

/* The accent fill with dark ink on it: the PC's line, a marked row. */
static NSDictionary *accentAttrs(void)
{
    return @{ NSBackgroundColorAttributeName: OsiAccentColor(), NSForegroundColorAttributeName: accentInk() };
}

static NSTextView *monoView(NSScrollView **scrollOut, BOOL wrap)
{
    NSScrollView *scroll = [[NSScrollView alloc] init];
    scroll.hasVerticalScroller = YES;
    scroll.hasHorizontalScroller = !wrap;
    NSTextView *view = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 400, 300)];
    view.editable = NO;
    view.richText = NO;
    view.font = monoFont();
    if (wrap) {
        view.autoresizingMask = NSViewWidthSizable;
    } else {
        view.horizontallyResizable = YES;
        view.textContainer.widthTracksTextView = NO;
        view.textContainer.containerSize = NSMakeSize(FLT_MAX, FLT_MAX);
        view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    }
    scroll.documentView = view;
    *scrollOut = scroll;
    return view;
}

/* A monospace row view in a scroll view with no vertical bar: the wheel and
 * the clicks are the view's own (the disassembly, the memory dump). */
static DasmTextView *rowView(NSScrollView **scrollOut)
{
    NSScrollView *scroll = [[NSScrollView alloc] init];
    scroll.hasVerticalScroller = NO;
    scroll.hasHorizontalScroller = YES;
    DasmTextView *view = [[DasmTextView alloc] initWithFrame:NSMakeRect(0, 0, 600, 600)];
    view.editable = NO;
    view.richText = NO;
    view.selectable = NO;
    view.font = monoFont();
    view.horizontallyResizable = YES;
    view.textContainer.widthTracksTextView = NO;
    view.textContainer.containerSize = NSMakeSize(FLT_MAX, FLT_MAX);
    view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    scroll.documentView = view;
    *scrollOut = scroll;
    return view;
}

/* Whether a view's reader is at its end (a log then follows new lines). */
static BOOL atEnd(NSTextView *view)
{
    NSScrollView *scroll = view.enclosingScrollView;
    if (!scroll) return YES;
    return NSMaxY(scroll.contentView.documentVisibleRect) >= NSHeight(view.frame) - 4;
}

/* Replaces a view's text where the reader left it (a refresh must not throw
 * a scrolled view back to its top), or, following, at its end. */
static void setText(NSTextView *view, NSString *text, BOOL follow)
{
    if (![view.string isEqualToString:text]) {
        NSScrollView *scroll = view.enclosingScrollView;
        const NSPoint at = scroll ? scroll.contentView.bounds.origin : NSZeroPoint;
        view.string = text;
        if (scroll && !follow) {
            [scroll.contentView scrollToPoint:at];
            [scroll reflectScrolledClipView:scroll.contentView];
        }
    }
    if (follow) [view scrollRangeToVisible:NSMakeRange(view.string.length, 0)];
}

/* The same for styled text, always where the reader left it. */
static void setStyledText(NSTextView *view, NSAttributedString *text)
{
    NSScrollView *scroll = view.enclosingScrollView;
    const NSPoint at = scroll ? scroll.contentView.bounds.origin : NSZeroPoint;
    [view.textStorage setAttributedString:text];
    if (scroll) {
        [scroll.contentView scrollToPoint:at];
        [scroll reflectScrolledClipView:scroll.contentView];
    }
}

- (NSButton *)button:(NSString *)title action:(SEL)sel
{
    NSButton *b = [NSButton buttonWithTitle:title target:self action:sel];
    [b setRefusesFirstResponder:YES];
    return b;
}

- (NSTextField *)label:(NSString *)text
{
    return [NSTextField labelWithString:text];
}

- (NSTextField *)hint:(NSString *)text
{
    NSTextField *l = [self label:text];
    l.textColor = NSColor.secondaryLabelColor;
    /* a long hint gives way to a narrow window instead of widening it */
    l.lineBreakMode = NSLineBreakByTruncatingTail;
    [l setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                forOrientation:NSLayoutConstraintOrientationHorizontal];
    return l;
}

- (NSTextField *)field:(NSString *)placeholder width:(CGFloat)width action:(SEL)sel
{
    NSTextField *f = [[NSTextField alloc] init];
    f.placeholderString = placeholder;
    f.font = monoFont();
    f.target = self;
    f.action = sel;
    if (width > 0) [f.widthAnchor constraintEqualToConstant:width].active = YES;
    return f;
}

/* A pull-down button: `title` on its face, `items` underneath (each one's
 * tag is its index). */
- (NSPopUpButton *)pullDown:(NSString *)title items:(NSArray<NSString *> *)items action:(SEL)sel
{
    NSPopUpButton *p = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:YES];
    [p addItemWithTitle:title];
    p.lastItem.tag = -1;
    for (NSUInteger i = 0; i < items.count; i++) {
        [p addItemWithTitle:items[i]];
        p.lastItem.tag = (NSInteger)i;
    }
    p.target = self;
    p.action = sel;
    [p setRefusesFirstResponder:YES];
    return p;
}

static NSStackView *hstack(NSArray<NSView *> *views)
{
    NSStackView *s = [NSStackView stackViewWithViews:views];
    s.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    s.spacing = 6;
    return s;
}

static NSStackView *vstack(NSArray<NSView *> *views)
{
    NSStackView *s = [NSStackView stackViewWithViews:views];
    s.orientation = NSUserInterfaceLayoutOrientationVertical;
    s.alignment = NSLayoutAttributeLeading;
    s.spacing = 6;
    return s;
}

static void fill(NSStackView *stack, NSView *view)
{
    [view.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
}

/* A drawn view at its own size: the stacks then neither squeeze nor
 * stretch it. */
static void fixSize(NSView *view)
{
    const NSSize size = view.intrinsicContentSize;
    [view.widthAnchor constraintEqualToConstant:size.width].active = YES;
    [view.heightAnchor constraintEqualToConstant:size.height].active = YES;
}

/* ---- lifetime -------------------------------------------------------------- */

+ (void)showForSession:(osisession *)session
{
    if (!g_debugger) g_debugger = [[OsiDebuggerWindow alloc] initWithSession:session];
    [g_debugger show];
}

+ (void)toggleForSession:(osisession *)session
{
    if (g_debugger && [g_debugger->_window isVisible]) {
        /* windowWillClose: detaches */
        [g_debugger->_window close];
        return;
    }
    [self showForSession:session];
}

- (void)show
{
    if (_window.isMiniaturized) [_window deminiaturize:nil];
    [_window makeKeyAndOrderFront:nil];
    for (int t = 0; t < NUM_TABS; t++)
        if (_popped[t]) [_popped[t] orderFront:nil];
    const unsigned gen = osidebug_generation(_dbg);
    osidebug_attach(_dbg);
    [self settleFrom:gen];
    [self refreshNow];
    if ([self currentTab] == TAB_CONSOLE) [_window makeFirstResponder:_conIn];
}

- (instancetype)initWithSession:(osisession *)session
{
    self = [super init];
    if (!self) return nil;
    _session = session;
    _dbg = osisession_debugger(session);
    _fujiCount = -1;
    _symAddrs = [NSMutableArray array];
    _symBanks = [NSMutableArray array];
    _history = [NSMutableArray array];
    [self buildWindow];

    /* For captures and tests, like OSI_DEBUGGER_TAB */
    {
        const char *watch = getenv("OSI_WATCH");
        const char *watchBreak = getenv("OSI_WATCH_BREAK");
        const char *gotoText = getenv("OSI_MEM_GOTO");
        const char *history = getenv("OSI_HISTORY");
        const char *popOut = getenv("OSI_POPOUT");
        uint32_t lo, hi;
        NSString *rest = nil;
        if (watch && *watch) {
            for (NSString *item in [cstr(watch) componentsSeparatedByString:@","]) {
                const int space = splitSpace(item, OSI_SPACE_CPU, &rest);
                if (rest.length) osiwatch_add(space, rest.UTF8String);
            }
        }
        if (watchBreak && *watchBreak) {
            const int space = splitSpace(cstr(watchBreak), OSI_SPACE_CPU, &rest);
            osiwatch_add(space, rest.UTF8String);
            if (osisym_parse_range(_dbg, space, rest.UTF8String, &lo, &hi)) [self breakOnChangeSpace:space lo:lo hi:hi];
        }
        if (gotoText && *gotoText) {
            const int space = splitSpace(cstr(gotoText), OSI_SPACE_CPU, &rest);
            if (osisym_parse_range(_dbg, space, rest.UTF8String, &lo, &hi)) {
                _holdMemOnce = YES;
                [self showSpace:space lo:lo hi:hi];
            }
        }
        if (history && *history) osidebug_trace_enable(_dbg, 1);
        if (popOut && *popOut) {
            const int t = tabFromText(popOut);
            if (t >= 0 && t < NUM_TABS) [self popOutTab:t];
        }
    }

    __weak OsiDebuggerWindow *weakSelf = self;
    _tick = [NSTimer timerWithTimeInterval:0.1 repeats:YES block:^(NSTimer *t) {
        (void)t;
        [weakSelf onTick];
    }];
    [[NSRunLoop mainRunLoop] addTimer:_tick forMode:NSRunLoopCommonModes];

    /* F5/F7/F8/F12 wherever the focus is in this window, the console's
     * field included */
    _keyMonitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                                        handler:^NSEvent *(NSEvent *event) {
        OsiDebuggerWindow *strongSelf = weakSelf;
        if (!strongSelf || ![strongSelf ownsWindow:event.window] || !strongSelf->_window.isVisible) return event;
        return [strongSelf handleKey:event] ? nil : event;
    }];
    return self;
}

- (void)dealloc
{
    [_tick invalidate];
    if (_keyMonitor) [NSEvent removeMonitor:_keyMonitor];
}

- (void)windowWillClose:(NSNotification *)note
{
    if (note.object != _window) return;
    osidebug_detach(_dbg);
    for (int t = 0; t < NUM_TABS; t++)
        [_popped[t] orderOut:nil];     /* they come back with the window */
}

/* Closing a popped-out tab's window docks the tab again. */
- (BOOL)windowShouldClose:(NSWindow *)sender
{
    for (int t = 0; t < NUM_TABS; t++)
        if (sender == _popped[t]) {
            [self dockTab:t];
            return NO;
        }
    return YES;
}

/* The debugger's main window or one of its popped-out tabs. */
- (BOOL)ownsWindow:(NSWindow *)window
{
    if (!window) return NO;
    if (window == _window) return YES;
    for (int t = 0; t < NUM_TABS; t++)
        if (_popped[t] == window) return YES;
    return NO;
}

/* The tab the main window's notebook shows, by its place in the full order
 * (-1 if none). */
- (NSInteger)currentTab
{
    NSTabViewItem *selected = _tabs.selectedTabViewItem;
    for (int t = 0; t < NUM_TABS; t++)
        if (_items[t] == selected) return t;
    return -1;
}

/* On screen: the notebook's page, or a window of its own. */
- (BOOL)tabVisible:(int)tab
{
    return _popped[tab] != nil || [self currentTab] == tab;
}

/* A new stop (a pause, a breakpoint, a step): every view goes to the current
 * spot, even if the reader scrolled away. The History and Trace logs always
 * follow their newest line. */
- (void)recentreViews
{
    _scrolledAway = NO;
    _followPc.state = NSControlStateValueOn;
    if (_holdMemOnce) {
        _holdMemOnce = NO;      /* OSI_MEM_GOTO's first look stays */
        return;
    }
    osidebug_cpu cpu;
    osidebug_cpu_get(_dbg, &cpu);
    const uint32_t pcRow = (uint32_t)(cpu.pc & 0xFFF0);
    _memBase[OSI_SPACE_CPU] = pcRow >= 32 ? pcRow - 2 * 16 : 0;
    _memHl = NO;
    _selAddr = -1;
}

/* The poll: refresh on a stop, a resume or a command (the generation), and
 * the visible tab's live values twice a second while the machine runs. The
 * FujiNet tab also follows the trace twice a second while stopped, as the
 * FujiNet's packets arrive on their own. */
- (void)onTick
{
    if (![_window isVisible]) return;
    const unsigned gen = osidebug_generation(_dbg);
    const BOOL stopped = osidebug_is_stopped(_dbg) != 0;
    const uint64_t stopSerial = osidebug_stop_serial(_dbg);
    if (gen != _seenGen || stopped != _wasStopped || stopSerial != _seenStop) {
        if (stopSerial != _seenStop) {
            _seenStop = stopSerial;
            [self recentreViews];
        }
        [self refreshNow];
    } else if (++_liveTicks >= LIVE_TICKS) {
        _liveTicks = 0;
        if (!stopped) {
            [self refreshStatus];
            [self refreshTab];
        } else if ([self tabVisible:TAB_FUJINET]) {
            [self refreshFujinet:NO];
        }
    } else if (!stopped && [self tabVisible:TAB_TRACE] && ++_traceTicks >= TRACE_TICKS) {
        _traceTicks = 0;        /* the Trace tab follows the machine */
        [self refreshHist:0];
    } else if (!stopped && [self tabVisible:TAB_VIDEO]) {
        [self refreshVideo];    /* the picture runs at the poll's rate */
    } else if (!stopped && [self tabVisible:TAB_SOUND]) {
        [self refreshSound];    /* and so does the level meter */
    }
}

/* Waits up to ~40 ms for a stop to land after the engine was asked to move:
 * the generation moves on and the machine reads as stopped. */
- (void)settleFrom:(unsigned)gen
{
    for (int i = 0; i < 20; i++) {
        if (osidebug_generation(_dbg) != gen && osidebug_is_stopped(_dbg)) break;
        usleep(2000);
    }
}

- (void)updateHelpContext
{
    const NSInteger index = [self currentTab];
    if (index >= 0 && index < NUM_TABS)
        OsiSetHelpContext(_window, [@"debugger/" stringByAppendingString:kHelpTabs[index]]);
}

- (void)tabView:(NSTabView *)tabView didSelectTabViewItem:(NSTabViewItem *)item
{
    (void)tabView;
    (void)item;
    [self updateHelpContext];
    [self refreshTab];
    if ([self currentTab] == TAB_CONSOLE) [_window makeFirstResponder:_conIn];
}

/* ---- keys -------------------------------------------------------------------- */

- (BOOL)handleKey:(NSEvent *)event
{
    NSString *chars = event.charactersIgnoringModifiers;
    if (chars.length != 1) return NO;
    const NSEventModifierFlags mods = event.modifierFlags;
    if (mods & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption)) return NO;
    const BOOL shift = (mods & NSEventModifierFlagShift) != 0;
    switch ([chars characterAtIndex:0]) {
    case NSF1FunctionKey: [[OsiHelpWindow shared] showFor:event.window ?: _window]; return YES;
    case NSF5FunctionKey: [self toggleRun:nil]; return YES;
    case NSF7FunctionKey: [self step:nil]; return YES;
    case NSF8FunctionKey: if (shift) [self stepOut:nil]; else [self stepOver:nil]; return YES;
    case NSF12FunctionKey: [_window performClose:nil]; return YES;
    default: return NO;
    }
}

/* ---- construction ------------------------------------------------------------ */

- (NSView *)buildConsole
{
    NSScrollView *outScroll;
    _conOut = monoView(&outScroll, YES);
    _conOut.string = @"Debugger console. Type 'help' for every command; Tab completes, Up/Down walk the history.\n";
    _conIn = [self field:@"command (help, step, break $FD00, bpw $D085, print a, mem vram 0 64, regs, ...) — Tab completes, ↑↓ history"
                   width:0 action:@selector(runCommand:)];
    _conIn.delegate = self;

    NSStackView *v = vstack(@[outScroll, _conIn]);
    fill(v, outScroll);
    fill(v, _conIn);
    return v;
}

/* The registers, under the tabs on every one of them: A X Y S and P (hex) and
 * PC (editable while stopped), P's bits as letters, and below them the
 * machine's state: the beam, the counters, JAM and reset. */
- (NSView *)buildRegStrip
{
    NSMutableArray *row1 = [NSMutableArray array];
    for (int i = 0; i < NUM_REGS; i++) {
        const int digits = kRegs[i].digits;
        [row1 addObject:[self label:kRegs[i].name]];
        _reg[i] = [self field:@"" width:digits == 4 ? 52 : 36 action:@selector(applyRegister:)];
        _reg[i].tag = i;
        _reg[i].toolTip = @"Edit while the machine is stopped (hex, $hex or a label), then Enter";
        [row1 addObject:_reg[i]];
        if (i == 4) {
            /* P's bits sit beside P */
            for (int bit = 0; bit < NUM_FLAGS; bit++) {
                _flag[bit] = [NSButton checkboxWithTitle:kFlags[bit].name target:self action:@selector(flagClicked:)];
                _flag[bit].tag = bit;
                _flag[bit].toolTip = @"Click while the machine is stopped to change it";
                [_flag[bit] setRefusesFirstResponder:YES];
                [row1 addObject:_flag[bit]];
            }
        }
    }
    _beam = [self hint:@""];
    return vstack(@[hstack(row1), _beam]);
}

/* The four spaces, one dump, Go To, Find and Poke. */
- (NSView *)buildMemory
{
    NSScrollView *memScroll;
    _mem = rowView(&memScroll);
    _memScroll = memScroll;
    __weak OsiDebuggerWindow *weakSelf = self;
    _mem.onScroll = ^(int rows) {
        OsiDebuggerWindow *strongSelf = weakSelf;
        if (!strongSelf || rows == 0) return;
        const int space = (int)strongSelf->_memSpace.indexOfSelectedItem;
        if (space < 0 || space >= NUM_SPACES) return;
        const int64_t base = (int64_t)strongSelf->_memBase[space] + (int64_t)rows * 16;
        strongSelf->_memBase[space] = base < 0 ? 0 : (uint32_t)base;
        [strongSelf refreshMem];
    };

    _memSpace = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [_memSpace addItemsWithTitles:[NSArray arrayWithObjects:kSpaceTitles count:NUM_SPACES]];
    _memSpace.target = self;
    _memSpace.action = @selector(memSpaceChanged:);
    [_memSpace setRefusesFirstResponder:YES];
    _memGoto = [self field:@"address, label, expression or lo-hi" width:230 action:@selector(gotoMem:)];
    NSButton *go = [self button:@"Go To" action:@selector(gotoMem:)];
    NSButton *prev = [self button:@"◀" action:@selector(memPrev:)];
    NSButton *next = [self button:@"▶" action:@selector(memNext:)];
    NSStackView *memHead = hstack(@[[self label:@"Space"], _memSpace, [self label:@"Go to"], _memGoto, go, prev, next]);

    _srchKind = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [_srchKind addItemsWithTitles:@[@"Hex", @"Text"]];
    _srchKind.toolTip = @"Hex bytes (A9 00) or text, one byte per character (any case)";
    [_srchKind setRefusesFirstResponder:YES];
    _srchEntry = [self field:@"hex bytes or text" width:220 action:@selector(searchNext:)];
    _srchNote = [self hint:@""];
    NSStackView *searchRow = hstack(@[[self label:@"Search"], _srchKind, _srchEntry,
                                      [self button:@"Find Next" action:@selector(searchNext:)],
                                      [self button:@"Find Previous" action:@selector(searchPrev:)], _srchNote]);

    _memWrite = [self field:@"address value" width:170 action:@selector(writeMem:)];
    NSStackView *edit = hstack(@[[self label:@"Poke"], _memWrite,
                                 [self hint:@"RAM, the screen, the colour memory, the card's RAM and $D800 take it; ROM and "
                                            @"the I/O registers do not. Several values go to consecutive addresses"]]);

    NSStackView *v = vstack(@[memHead, searchRow, memScroll, edit]);
    fill(v, memScroll);
    return v;
}

- (NSView *)buildDisasm
{
    _followPc = [NSButton checkboxWithTitle:@"Follow PC" target:self action:@selector(followToggled:)];
    _followPc.state = NSControlStateValueOn;
    _jump = [self field:@"address or label" width:150 action:@selector(jumpTo:)];
    _selAddr = -1;
    NSStackView *row = hstack(@[_followPc, [self label:@"Jump to"], _jump,
                                [self hint:@"Click a line to pick it (Run to Cursor); click its dot or double-click it "
                                           @"for a breakpoint (red dot on, grey ring off); scroll to browse"]]);

    NSScrollView *scroll;
    _disasm = rowView(&scroll);
    __weak OsiDebuggerWindow *weakSelf = self;
    _disasm.onClick = ^(int line, int column, NSInteger clicks) {
        OsiDebuggerWindow *strongSelf = weakSelf;
        if (!strongSelf || line < 0 || line >= strongSelf->_lineCount) return;
        strongSelf->_selAddr = strongSelf->_lineAddr[line];
        /* the gutter and a double click set the breakpoint; any other click picks the line */
        if (column < 2 || clicks >= 2) {
            osidebug_breakpoint_toggle(strongSelf->_dbg, strongSelf->_lineAddr[line]);
            if ([strongSelf tabVisible:TAB_BREAKS]) [strongSelf refreshBps];
        }
        [strongSelf refreshDisasm];
    };
    _disasm.onScroll = ^(int rows) {
        OsiDebuggerWindow *strongSelf = weakSelf;
        if (!strongSelf || rows == 0) return;
        strongSelf->_followPc.state = NSControlStateValueOff;
        strongSelf->_scrolledAway = YES;
        strongSelf->_disasmAddr = (uint16_t)osidebug_row_address(strongSelf->_dbg, strongSelf->_disasmAddr, rows);
        [strongSelf refreshDisasm];
    };

    NSStackView *v = vstack(@[row, scroll]);
    fill(v, row);
    fill(v, scroll);
    return v;
}

/* The Video tab: a controller (core osividtab.h) behind its own views. */
- (NSView *)buildVideo
{
    _video = [[OsiVideoTab alloc] initWithDebugger:_dbg];
    return _video.view;
}

/* One table cell: a fixed-width monospace label, or (width 0) the flexible
 * one that takes what is left. */
static NSTextField *tableCell(NSString *text, CGFloat width, BOOL bold)
{
    NSTextField *l = [NSTextField labelWithString:text];
    l.font = bold ? [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightSemibold] : monoFont();
    l.lineBreakMode = NSLineBreakByTruncatingTail;
    if (width > 0) {
        [l.widthAnchor constraintEqualToConstant:width].active = YES;
    } else {
        [l setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
        [l setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                    forOrientation:NSLayoutConstraintOrientationHorizontal];
    }
    return l;
}

- (NSView *)buildBreaks
{
    /* the table's rows scroll: a session can collect more breakpoints than
     * the tab is tall. The stack is the scroll view's document, pinned to
     * the top and to the clip view's width so rows keep the tab's width. */
    _bpStop = [self label:@""];
    _bpStop.textColor = NSColor.secondaryLabelColor;
    NSStackView *header = hstack(@[tableCell(@"On  #", 70, YES), tableCell(@"Breakpoint", 0, YES),
                                   tableCell(@"Hits", 60, YES), tableCell(@"", 70, YES)]);
    header.distribution = NSStackViewDistributionFill;
    _bpList = vstack(@[]);
    _bpList.translatesAutoresizingMaskIntoConstraints = NO;
    NSScrollView *bpScroll = [[NSScrollView alloc] init];
    bpScroll.hasVerticalScroller = YES;
    bpScroll.drawsBackground = NO;
    bpScroll.documentView = _bpList;
    NSClipView *clip = bpScroll.contentView;
    [_bpList.topAnchor constraintEqualToAnchor:clip.topAnchor].active = YES;
    [_bpList.leadingAnchor constraintEqualToAnchor:clip.leadingAnchor].active = YES;
    [_bpList.widthAnchor constraintEqualToAnchor:clip.widthAnchor].active = YES;

    _bpType = [[NSPopUpButton alloc] init];
    [_bpType addItemsWithTitles:@[@"Exec", @"Read", @"Write", @"Access"]];
    _bpType.toolTip = @"Exec: an instruction about to run. Read, Write, Access (either): a data access to a CPU address";
    _bpStart = [self field:@"$FD00, lo-hi, a label" width:250 action:@selector(addBreakpoint:)];
    _bpEnd = [self field:@"end (optional)" width:120 action:@selector(addBreakpoint:)];
    _bpCond = [self field:@"condition (optional): a == 5" width:0 action:@selector(addBreakpoint:)];
    NSButton *add = [self button:@"Add" action:@selector(addBreakpoint:)];
    NSButton *clearHits = [self button:@"Clear Hits" action:@selector(clearHits:)];
    NSButton *clear = [self button:@"Clear Breakpoints" action:@selector(clearBreaks:)];
    NSStackView *row = hstack(@[_bpType, [self label:@"Start"], _bpStart, [self label:@"End"], _bpEnd,
                                [self label:@"Condition"], _bpCond, add, clearHits, clear]);
    row.distribution = NSStackViewDistributionFill;
    _bpErr = [self label:@""];
    _bpErr.textColor = NSColor.systemRedColor;
    NSTextField *hint = [self hint:@"Untick to disable. Addresses are the CPU's ($D000-$D3FF is the screen). A condition "
                                   @"is an expression, e.g. a == 5 or value != old (addr is the address, value what is "
                                   @"read or written, old the value before a write); the end defaults to the start."];

    NSStackView *v = vstack(@[_bpStop, header, bpScroll, hint, row, _bpErr]);
    fill(v, header);
    fill(v, bpScroll);
    fill(v, row);
    [bpScroll setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationVertical];
    return v;
}

/* Watches: an entry, then a row for each with its value and three buttons. */
- (NSView *)buildWatches
{
    _wtEntry = [self field:@"address, label, expression or lo-hi (row,col in Screen and Colour)" width:0
                    action:@selector(addWatch:)];
    _wtSpace = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    for (int space = 0; space < NUM_SPACES; space++)
        [_wtSpace addItemWithTitle:[NSString stringWithUTF8String:osimem_space_name(space)]];
    _wtSpace.toolTip = @"The space the watch reads (it follows the Memory tab's)";
    [_wtSpace setRefusesFirstResponder:YES];
    NSStackView *row = hstack(@[[self label:@"Watch"], _wtSpace, _wtEntry, [self button:@"Add" action:@selector(addWatch:)]]);
    row.distribution = NSStackViewDistributionFill;

    _wtList = vstack(@[]);
    _wtList.translatesAutoresizingMaskIntoConstraints = NO;
    NSScrollView *scroll = [[NSScrollView alloc] init];
    scroll.hasVerticalScroller = YES;
    scroll.drawsBackground = NO;
    scroll.documentView = _wtList;
    NSClipView *clip = scroll.contentView;
    [_wtList.topAnchor constraintEqualToAnchor:clip.topAnchor].active = YES;
    [_wtList.leadingAnchor constraintEqualToAnchor:clip.leadingAnchor].active = YES;
    [_wtList.widthAnchor constraintEqualToAnchor:clip.widthAnchor].active = YES;

    NSTextField *hint = [self hint:@"Values show while the machine is stopped. Show in Memory shows the watch in the Memory "
                                   @"tab, in its own space; Break on Change stops when the machine writes a different "
                                   @"value there (any space)."];
    NSStackView *v = vstack(@[row, scroll, hint]);
    fill(v, row);
    fill(v, scroll);
    [scroll setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationVertical];
    return v;
}

/* Card & I/O: the keyboard matrix drawn above the text of the FujiNet card (its
 * RAM blocks, DIP switches, floppy PIA/ACIA, drives, pipe) and the I/O
 * registers, the memory map below; the I/O register accesses right. */
- (NSView *)buildCart
{
    NSScrollView *scroll, *ioScroll;
    _cardText = monoView(&scroll, NO);
    _ioLog = monoView(&ioScroll, NO);

    _keyMatrix = [[OsiKeyMatrixView alloc] initWithFrame:NSZeroRect];
    fixSize(_keyMatrix);
    NSTextField *padHint = [self hint:@"Filled: a key (or joystick contact) the machine sees down; outlined: the row "
                                      @"$DF00 selects (a 0 in its bit)."];
    NSStackView *left = vstack(@[_keyMatrix, padHint, scroll]);
    left.distribution = NSStackViewDistributionFill;   /* the text takes the rest of the height */
    fill(left, scroll);

    NSTextField *ioTitle = [self label:@"I/O register accesses (newest last)"];
    ioTitle.font = [NSFont boldSystemFontOfSize:[NSFont systemFontSize]];
    NSStackView *ioHead = hstack(@[ioTitle, [self button:@"Clear" action:@selector(ioClear:)]]);
    NSStackView *right = vstack(@[ioHead, ioScroll]);
    right.distribution = NSStackViewDistributionFill;
    fill(right, ioScroll);

    NSStackView *h = hstack(@[left, right]);
    h.alignment = NSLayoutAttributeTop;
    h.spacing = 12;
    [left.widthAnchor constraintGreaterThanOrEqualToConstant:560].active = YES;
    [right.widthAnchor constraintEqualToConstant:400].active = YES;
    [left.heightAnchor constraintEqualToAnchor:h.heightAnchor].active = YES;
    [right.heightAnchor constraintEqualToAnchor:h.heightAnchor].active = YES;
    return h;
}

/* Sound: the DAC and the 630's tone, a level meter, and the timeline of
 * writes to the sound registers. */
- (NSView *)buildSound
{
    NSTextField *title = [self label:@"DAC ($DF00 writes, enabled by $D800 bit 4) and the Model 630's tone ($F7C0, $F7E0)"];
    title.font = [NSFont boldSystemFontOfSize:[NSFont systemFontSize]];
    _soundMode = [self label:@""];
    _soundMode.font = [NSFont monospacedSystemFontOfSize:13 weight:NSFontWeightMedium];
    _soundLevel = [[NSProgressIndicator alloc] init];
    _soundLevel.indeterminate = NO;
    _soundLevel.minValue = 0;
    _soundLevel.maxValue = SOUND_LEVEL_MAX;
    [_soundLevel.widthAnchor constraintEqualToConstant:360].active = YES;
    _soundInfo = [self label:@""];
    _soundInfo.font = monoFont();
    NSStackView *head = hstack(@[[self label:@"DAC"], _soundLevel, _soundInfo]);
    NSTextField *logTitle = [self label:@"Sound register writes ($DF00, $D800, $F7C0, $F7E0; newest last)"];
    logTitle.font = [NSFont boldSystemFontOfSize:[NSFont systemFontSize]];
    NSScrollView *scroll;
    _soundLog = monoView(&scroll, NO);
    NSStackView *v = vstack(@[title, _soundMode, head, logTitle, scroll]);
    v.distribution = NSStackViewDistributionFill;
    fill(v, scroll);
    return v;
}

/* Trace (idx 0) and History (idx 1): two views of the engine's one ring. */
- (NSView *)buildHist:(int)idx
{
    _hRec[idx] = [self button:@"Record" action:@selector(histRec:)];
    [_hRec[idx] setButtonType:NSButtonTypePushOnPushOff];
    _hRec[idx].toolTip = @"Record every instruction the CPU runs (the machine runs a little slower)";
    _hFilter[idx] = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [_hFilter[idx] addItemsWithTitles:@[@"All instructions", @"Branches only", @"In range"]];
    _hFilter[idx].target = self;
    _hFilter[idx].action = @selector(histChanged:);
    [_hFilter[idx] setRefusesFirstResponder:YES];
    _hRange[idx] = [self field:@"range: lo-hi or a label" width:180 action:@selector(histChanged:)];
    _hNote[idx] = [self hint:@""];
    NSStackView *bar = hstack(@[_hRec[idx], _hFilter[idx], _hRange[idx],
                                [self button:@"Clear" action:@selector(histClear:)], _hNote[idx]]);
    NSScrollView *scroll;
    _hText[idx] = monoView(&scroll, NO);
    NSStackView *v = vstack(@[bar, scroll]);
    fill(v, bar);
    fill(v, scroll);
    return v;
}

/* Symbols: a filter over the table (built-ins and loaded), a click on a row
 * goes to its address in the Disassembly. */
- (NSView *)buildSymbols
{
    _symFilter = [self field:@"Filter by name (Enter to apply)" width:260 action:@selector(symFilterChanged:)];
    _symCount = [self hint:@""];
    NSStackView *bar = hstack(@[[self label:@"Filter"], _symFilter, _symCount]);

    NSScrollView *scroll = [[NSScrollView alloc] init];
    scroll.hasVerticalScroller = YES;
    scroll.hasHorizontalScroller = YES;
    _symList = [[SymbolTextView alloc] initWithFrame:NSMakeRect(0, 0, 600, 400)];
    _symList.editable = NO;
    _symList.richText = NO;
    _symList.selectable = NO;
    _symList.font = monoFont();
    _symList.horizontallyResizable = YES;
    _symList.textContainer.widthTracksTextView = NO;
    _symList.textContainer.containerSize = NSMakeSize(FLT_MAX, FLT_MAX);
    _symList.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    __weak OsiDebuggerWindow *weakSelf = self;
    _symList.onClickLine = ^(int line) {
        OsiDebuggerWindow *strongSelf = weakSelf;
        if (!strongSelf || line < 0 || line >= (int)strongSelf->_symAddrs.count) return;
        [strongSelf activateSymbol:line];
    };
    scroll.documentView = _symList;

    NSTextField *hint = [self hint:@"Click a symbol to show its address in the Disassembly. Load Symbols adds a file's "
                                   @"labels (ld65 -Ln .lbl, a .map, or an \"AAAA name\" list); Clear Symbols drops the "
                                   @"loaded ones (the built-ins stay); Break at: sets an execute breakpoint."];
    NSStackView *v = vstack(@[bar, scroll, hint]);
    fill(v, scroll);
    return v;
}

/* The packets left (a note and Clear over them), the card's link, pipe and
 * floppy state right. */
- (NSView *)buildFujinet
{
    _fujiNote = [self label:@""];
    _fujiNote.textColor = NSColor.secondaryLabelColor;
    _fujiNote.lineBreakMode = NSLineBreakByTruncatingTail;
    [_fujiNote setContentHuggingPriority:NSLayoutPriorityDefaultLow
                          forOrientation:NSLayoutConstraintOrientationHorizontal];
    [_fujiNote setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                        forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView *row = hstack(@[_fujiNote, [self button:@"Clear" action:@selector(fujiClear:)]]);

    NSScrollView *fujiScroll, *stateScroll;
    _fujiText = monoView(&fujiScroll, NO);
    _fujiState = monoView(&stateScroll, NO);
    NSTextField *title = [self label:@"FujiBus packets (SLIP-decoded)"];
    title.font = [NSFont boldSystemFontOfSize:[NSFont systemFontSize]];
    NSStackView *left = vstack(@[title, row, fujiScroll]);
    left.distribution = NSStackViewDistributionFill;   /* the log takes the column's height */
    fill(left, row);
    fill(left, fujiScroll);
    NSTextField *stateTitle = [self label:@"The card's link, pipe and floppy"];
    stateTitle.font = [NSFont boldSystemFontOfSize:[NSFont systemFontSize]];
    NSStackView *right = vstack(@[stateTitle, stateScroll]);
    right.distribution = NSStackViewDistributionFill;
    fill(right, stateScroll);

    NSStackView *h = hstack(@[left, right]);
    h.alignment = NSLayoutAttributeTop;
    h.spacing = 12;
    [left.widthAnchor constraintGreaterThanOrEqualToConstant:520].active = YES;
    [right.widthAnchor constraintEqualToConstant:320].active = YES;
    [left.heightAnchor constraintEqualToAnchor:h.heightAnchor].active = YES;
    [right.heightAnchor constraintEqualToAnchor:h.heightAnchor].active = YES;
    return h;
}

- (void)buildWindow
{
    _window = [[NSWindow alloc]
        initWithContentRect:NSMakeRect(0, 0, 1180, 840)
                  styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                            NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable
                    backing:NSBackingStoreBuffered
                      defer:NO];
    _window.title = @"Challenger 1P Debugger";
    _window.releasedWhenClosed = NO;
    _window.delegate = self;

    /* Toolbar rows. The keys are handled by the key monitor, not as the
     * buttons' key equivalents, so they work wherever the focus is. */
    _runBtn = [self button:@"Stop (F5)" action:@selector(toggleRun:)];
    NSButton *step = [self button:@"Step (F7)" action:@selector(step:)];
    NSButton *over = [self button:@"Step Over (F8)" action:@selector(stepOver:)];
    NSButton *outBtn = [self button:@"Step Out (⇧F8)" action:@selector(stepOut:)];
    NSButton *scan = [self button:@"Scanline" action:@selector(scanline:)];
    NSButton *frame = [self button:@"Frame" action:@selector(frame:)];
    NSButton *toCursor = [self button:@"Run to Cursor" action:@selector(runToCursor:)];
    toCursor.toolTip = @"Run until the Disassembly line you picked is reached";
    NSButton *clearBps = [self button:@"Clear Breakpoints" action:@selector(clearBreaks:)];
    NSButton *popBtn = [self button:@"Pop Out" action:@selector(popOutCurrent:)];
    popBtn.toolTip = @"Move the tab that shows into a window of its own; Dock puts it back";
    NSButton *helpBtn = OsiHelpButton(nil);
    [helpBtn setRefusesFirstResponder:YES];
    NSStackView *toolbar = hstack(@[_runBtn, step, over, outBtn, frame, scan, toCursor, clearBps, popBtn, helpBtn]);

    _breakAt = [self field:@"symbol or hex address" width:170 action:@selector(breakAt:)];
    NSButton *breakBtn = [self button:@"Break" action:@selector(breakAt:)];
    breakBtn.toolTip = @"Set an execute breakpoint at the symbol or address";
    NSButton *symbols = [self button:@"Load Symbols…" action:@selector(loadSymbols:)];
    symbols.toolTip = @"ld65 -Ln label file, a ca65/ld65 map, or an \"AAAA name\" list";
    NSButton *clearSymbols = [self button:@"Clear Symbols" action:@selector(clearSymbols:)];
    NSMutableArray *saveTitles = [NSMutableArray array];
    for (int i = 0; i < NUM_FILE_KINDS; i++) [saveTitles addObject:kFileTitles[i]];
    NSPopUpButton *save = [self pullDown:@"Save…" items:saveTitles action:@selector(saveFile:)];
    NSStackView *toolbar2 = hstack(@[[self label:@"Break at:"], _breakAt, breakBtn, symbols, clearSymbols, save]);

    /* the stop reason gets a row of its own, so it is never cut short */
    _status = [self label:@"Running"];
    _status.textColor = NSColor.secondaryLabelColor;
    _status.lineBreakMode = NSLineBreakByTruncatingTail;
    [_status setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                      forOrientation:NSLayoutConstraintOrientationHorizontal];

    _tabs = [[NSTabView alloc] init];
    NSArray *pages = @[ [self buildConsole], [self buildDisasm], [self buildMemory], [self buildBreaks],
                        [self buildWatches], [self buildCart], [self buildHist:0], [self buildHist:1],
                        [self buildVideo], [self buildSound], [self buildSymbols], [self buildFujinet] ];
    for (int i = 0; i < NUM_TABS; i++) {
        NSTabViewItem *item = [[NSTabViewItem alloc] initWithIdentifier:kHelpTabs[i]];
        item.label = kTabTitles[i];
        NSView *content = pages[(NSUInteger)i];
        NSView *holder = [[NSView alloc] init];
        [holder addSubview:content];
        content.translatesAutoresizingMaskIntoConstraints = NO;
        [content.leadingAnchor constraintEqualToAnchor:holder.leadingAnchor constant:6].active = YES;
        [content.trailingAnchor constraintEqualToAnchor:holder.trailingAnchor constant:-6].active = YES;
        [content.topAnchor constraintEqualToAnchor:holder.topAnchor constant:6].active = YES;
        [content.bottomAnchor constraintEqualToAnchor:holder.bottomAnchor constant:-6].active = YES;
        item.view = holder;
        _items[i] = item;
        [_tabs addTabViewItem:item];
    }
    const int first = tabFromText(getenv("OSI_DEBUGGER_TAB"));
    if (first >= 0 && first < (int)_tabs.numberOfTabViewItems) [_tabs selectTabViewItemAtIndex:first];
    _tabs.delegate = self;
    [self updateHelpContext];

    /* the registers sit under every tab */
    NSView *strip = [self buildRegStrip];
    NSStackView *root = vstack(@[toolbar, toolbar2, _status, _tabs, strip]);
    root.edgeInsets = NSEdgeInsetsMake(8, 8, 8, 8);
    [toolbar.widthAnchor constraintEqualToAnchor:root.widthAnchor constant:-16].active = YES;
    [toolbar2.widthAnchor constraintEqualToAnchor:root.widthAnchor constant:-16].active = YES;
    [_status.widthAnchor constraintEqualToAnchor:root.widthAnchor constant:-16].active = YES;
    [_tabs.widthAnchor constraintEqualToAnchor:root.widthAnchor constant:-16].active = YES;
    [strip.widthAnchor constraintEqualToAnchor:root.widthAnchor constant:-16].active = YES;
    _window.contentView = root;
    [_window center];
}

/* ---- actions ------------------------------------------------------------------ */

/* A line for the status label (and the console's log, when asked). */
- (void)message:(NSString *)text console:(BOOL)console
{
    _status.stringValue = text;
    if (console) [self appendConsole:[text stringByAppendingString:@"\n"]];
}

- (void)toggleRun:(id)sender
{
    (void)sender;
    const unsigned gen = osidebug_generation(_dbg);
    if (osidebug_is_stopped(_dbg)) osidebug_resume(_dbg); else osidebug_stop(_dbg);
    [self settleFrom:gen];
    [self refreshNow];
}

/* An action that moves the machine: the stop settles (or the poll catches
 * it, for a long run), then everything shown is read back. */
- (void)moved:(unsigned)gen
{
    [self settleFrom:gen];
    [self refreshNow];
}

- (void)step:(id)sender { (void)sender; const unsigned gen = osidebug_generation(_dbg); osidebug_step(_dbg); [self moved:gen]; }
- (void)stepOver:(id)sender { (void)sender; const unsigned gen = osidebug_generation(_dbg); osidebug_step_over(_dbg); [self moved:gen]; }
- (void)stepOut:(id)sender { (void)sender; const unsigned gen = osidebug_generation(_dbg); osidebug_step_out(_dbg); [self moved:gen]; }
- (void)scanline:(id)sender { (void)sender; const unsigned gen = osidebug_generation(_dbg); osidebug_scanline(_dbg, 1); [self moved:gen]; }
- (void)frame:(id)sender { (void)sender; const unsigned gen = osidebug_generation(_dbg); osidebug_frame(_dbg, 1); [self moved:gen]; }

/* Runs to the Disassembly line that was picked. */
- (void)runToCursor:(id)sender
{
    (void)sender;
    if (_selAddr < 0) {
        [self message:@"Pick a line in the Disassembly first (click it)" console:NO];
        return;
    }
    const unsigned gen = osidebug_generation(_dbg);
    osidebug_run_to(_dbg, (uint16_t)_selAddr);
    [self moved:gen];
}

- (void)ioClear:(id)sender
{
    (void)sender;
    osidebug_io_events_clear(_dbg);
    [self refreshCart];
}

- (void)fujiClear:(id)sender
{
    (void)sender;
    osidebug_fujinet_trace_clear(_dbg);
    [self refreshFujinet:YES];
}

- (void)appendConsole:(NSString *)text
{
    const BOOL follow = atEnd(_conOut);     /* a reader scrolled back keeps their place */
    [_conOut.textStorage appendAttributedString:[[NSAttributedString alloc] initWithString:text attributes:monoAttrs()]];
    if (follow) [_conOut scrollRangeToVisible:NSMakeRange(_conOut.string.length, 0)];
}

- (void)runCommand:(id)sender
{
    (void)sender;
    static char out[65536];
    NSString *cmd = [_conIn.stringValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    if (cmd.length == 0) return;
    if (![_history.lastObject isEqualToString:cmd]) [_history addObject:cmd];
    _historyPos = (NSInteger)_history.count;
    [self appendConsole:[NSString stringWithFormat:@"> %@\n", cmd]];
    out[0] = '\0';
    const unsigned gen = osidebug_generation(_dbg);
    osidebug_command(_dbg, cmd.UTF8String, out, (int)sizeof out);
    NSString *text = cstr(out);
    if (text.length) [self appendConsole:[text hasSuffix:@"\n"] ? text : [text stringByAppendingString:@"\n"]];
    _conIn.stringValue = @"";
    [self settleFrom:gen];
    [self refreshNow];
}

/* In the console, Tab completes instead of moving the focus, and Up/Down
 * walk the history. */
- (BOOL)control:(NSControl *)control textView:(NSTextView *)textView doCommandBySelector:(SEL)sel
{
    (void)textView;
    if (control != _conIn) return NO;
    if (sel == @selector(moveUp:) || sel == @selector(moveDown:)) {
        const NSInteger count = (NSInteger)_history.count;
        if (count == 0) return YES;
        _historyPos += sel == @selector(moveUp:) ? -1 : 1;
        if (_historyPos < 0) _historyPos = 0;
        if (_historyPos > count) _historyPos = count;
        _conIn.stringValue = _historyPos < count ? _history[(NSUInteger)_historyPos] : @"";
        [_conIn.currentEditor setSelectedRange:NSMakeRange(_conIn.stringValue.length, 0)];
        return YES;
    }
    if (sel != @selector(insertTab:)) return NO;
    NSString *text = _conIn.stringValue;
    const NSRange space = [text rangeOfString:@" " options:NSBackwardsSearch];
    NSString *word = space.location == NSNotFound ? text : [text substringFromIndex:space.location + 1];
    char comps[4096];
    comps[0] = '\0';
    const int count = osidebug_completions(_dbg, word.UTF8String, comps, (int)sizeof comps);
    NSString *list = cstr(comps);
    if (count == 1) {
        NSString *completion = [list componentsSeparatedByString:@"\n"][0];
        NSString *head = space.location == NSNotFound ? @"" : [text substringToIndex:space.location + 1];
        _conIn.stringValue = [NSString stringWithFormat:@"%@%@ ", head, completion];
        [_conIn.currentEditor setSelectedRange:NSMakeRange(_conIn.stringValue.length, 0)];
    } else if (count > 1) {
        if (![list hasSuffix:@"\n"]) list = [list stringByAppendingString:@"\n"];
        [self appendConsole:list];
    }
    return YES;
}

/* Load Symbols…: a file's labels (ld65 -Ln, a map, a plain list). */
- (void)loadSymbols:(id)sender
{
    (void)sender;
    char msg[512];
    msg[0] = '\0';
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.title = @"Load Symbols (ld65 -Ln .lbl, a .map, or an \"AAAA name\" list)";
    if ([panel runModal] != NSModalResponseOK) return;
    osidebug_load_symbols(_dbg, [[panel URL] fileSystemRepresentation], msg, (int)sizeof msg);
    [self message:cstr(msg) console:YES];
    [self refreshNow];
}

- (void)clearSymbols:(id)sender
{
    (void)sender;
    osidebug_clear_symbols(_dbg);
    [self message:@"Loaded symbols cleared" console:YES];
    [self refreshNow];
}

- (void)saveFile:(NSPopUpButton *)sender
{
    const NSInteger kind = sender.selectedItem.tag;
    if (kind < 0 || kind >= NUM_FILE_KINDS) return;
    NSSavePanel *panel = [NSSavePanel savePanel];
    panel.title = [NSString stringWithFormat:@"Save %@", kFileTitles[kind]];
    [panel setNameFieldStringValue:kFileNames[kind]];
    if ([panel runModal] != NSModalResponseOK) return;
    char msg[512];
    msg[0] = '\0';
    osidebug_save(_dbg, kFileKinds[kind], [[panel URL] fileSystemRepresentation], msg, (int)sizeof msg);
    [self message:cstr(msg) console:YES];
}

- (void)applyRegister:(NSTextField *)sender
{
    long value;
    NSString *why = nil;
    [_window makeFirstResponder:nil];       /* leave the field, so the refresh may rewrite it */
    if (!osidebug_is_stopped(_dbg)) {
        [self message:@"Stop the machine (F5) to edit registers" console:NO];
    } else if (sender.tag < 0 || sender.tag >= NUM_REGS) {
        /* not one of ours */
    } else if ([self evaluate:sender.stringValue into:&value why:&why]) {
        osidebug_cpu_set(_dbg, kRegs[sender.tag].reg, (int)value);
    } else {
        [self message:[NSString stringWithFormat:@"Register: %@", why] console:NO];
    }
    [self refreshCpu];
    if ([self tabVisible:TAB_DISASM]) [self refreshDisasm];
    if ([self tabVisible:TAB_MEMORY]) [self refreshMem];
}

/* A bit of P clicked (stopped only). */
- (void)flagClicked:(NSButton *)sender
{
    if (!osidebug_is_stopped(_dbg)) {
        [self message:@"Stop the machine (F5) to change a flag" console:NO];
    } else if (sender.tag >= 0 && sender.tag < NUM_FLAGS) {
        osidebug_cpu_set(_dbg, kFlags[sender.tag].reg, sender.state == NSControlStateValueOn ? 1 : 0);
    }
    [self refreshCpu];
}

/* The space the Memory tab shows. */
- (int)memSpaceIndex
{
    const NSInteger index = _memSpace.indexOfSelectedItem;
    return index >= 0 && index < NUM_SPACES ? (int)index : OSI_SPACE_CPU;
}

/* Brings a range into the dump of a space (a couple of rows down from the
 * top) and highlights it. */
- (void)showSpace:(int)space lo:(uint32_t)lo hi:(uint32_t)hi
{
    if (space < 0 || space >= NUM_SPACES) return;
    if ((int)_memSpace.indexOfSelectedItem != space) {
        [_memSpace selectItemAtIndex:space];
        [self applySpaceChange];
    }
    _memBase[space] = (lo & ~0xFu) >= 32 ? (lo & ~0xFu) - 2 * 16 : 0;
    _memHl = YES;
    _memHlSpace = space;
    _memHlLo = lo;
    _memHlHi = hi;
    [self refreshMem];
}

/* A new Memory space: the Watches' own space follows. */
- (void)applySpaceChange
{
    [_wtSpace selectItemAtIndex:[self memSpaceIndex]];
}

- (void)memSpaceChanged:(id)sender
{
    (void)sender;
    [self applySpaceChange];
    [self refreshMem];
}

- (void)gotoMem:(id)sender
{
    (void)sender;
    const int space = [self memSpaceIndex];
    uint32_t lo, hi;
    if (!osisym_parse_range(_dbg, space, _memGoto.stringValue.UTF8String, &lo, &hi)) {
        [self message:[NSString stringWithFormat:@"Go to %@: not an address, label or range in %s", _memGoto.stringValue,
                                                 osimem_space_name(space)]
              console:NO];
        return;
    }
    [self showSpace:space lo:lo hi:hi];
}

- (void)memPrev:(id)sender
{
    (void)sender;
    const int space = [self memSpaceIndex];
    _memBase[space] = _memBase[space] >= MEM_BYTES ? _memBase[space] - MEM_BYTES : 0;
    [self refreshMem];
}

- (void)memNext:(id)sender
{
    (void)sender;
    _memBase[[self memSpaceIndex]] += MEM_BYTES;
    [self refreshMem];
}

/* "address value [value...]": the values land at consecutive addresses of the
 * space shown. */
- (void)writeMem:(id)sender
{
    (void)sender;
    const int space = [self memSpaceIndex];
    NSArray<NSString *> *words = [_memWrite.stringValue componentsSeparatedByCharactersInSet:
        [NSCharacterSet whitespaceCharacterSet]];
    NSMutableArray<NSString *> *tokens = [NSMutableArray array];
    for (NSString *word in words)
        if (word.length) [tokens addObject:word];
    uint32_t first = 0, last = 0;
    if (tokens.count < 2 || !osisym_parse_range(_dbg, space, tokens[0].UTF8String, &first, &last)) {
        [self message:[NSString stringWithFormat:@"Poke: address value [value...] in %s", osimem_space_name(space)]
              console:NO];
        return;
    }
    const int size = osidebug_space_size(_dbg, space);
    for (NSUInteger i = 1; i < tokens.count; i++) {
        long value;
        NSString *why = nil;
        if (![self evaluate:tokens[i] into:&value why:&why] || value < 0 || value > 0xFF ||
            (long)first + (long)i - 1 >= size) {
            [self message:[NSString stringWithFormat:@"Not a byte (or past the space): %@", tokens[i]] console:NO];
            return;
        }
        osidebug_write(_dbg, space, first + (uint32_t)i - 1, (uint8_t)value);
    }
    _memWrite.stringValue = @"";
    if (first < _memBase[space] || first >= _memBase[space] + MEM_BYTES)
        [self showSpace:space lo:first hi:first];
    else
        [self refreshMem];
    [self refreshCpu];
}

- (void)followToggled:(id)sender
{
    (void)sender;
    _scrolledAway = NO;
    [self refreshDisasm];
}

- (void)jumpTo:(id)sender
{
    (void)sender;
    NSString *why = nil;
    const int addr = [self resolveAddr:_jump.stringValue why:&why];
    if (addr < 0) {
        [self message:[NSString stringWithFormat:@"Jump to %@: %@", _jump.stringValue, why] console:NO];
        return;
    }
    [self showDisassemblyAt:(uint16_t)addr];
}

/* The Disassembly from an address on (off the PC, until the next stop). */
- (void)showDisassemblyAt:(uint16_t)addr
{
    _followPc.state = NSControlStateValueOff;
    _scrolledAway = YES;
    _disasmAddr = addr;
    [self showTab:TAB_DISASM];
    [self refreshDisasm];
}

/* The toolbar's "Break at:": a symbol or hex address gets an execute
 * breakpoint (one already there is left as it is). */
- (void)breakAt:(id)sender
{
    (void)sender;
    NSString *why = nil;
    const int addr = [self resolveAddr:_breakAt.stringValue why:&why];
    if (addr < 0) {
        [self message:[NSString stringWithFormat:@"Break at %@: %@", _breakAt.stringValue, why] console:NO];
        return;
    }
    if (osidebug_breakpoint_check(_dbg, (uint16_t)addr)) {
        [self message:[NSString stringWithFormat:@"A breakpoint is already set at $%04X", addr] console:NO];
        return;
    }
    osidebug_breakpoint_toggle(_dbg, (uint16_t)addr);
    _breakAt.stringValue = @"";
    [self message:[NSString stringWithFormat:@"Breakpoint at $%04X", addr] console:NO];
    [self refreshNow];
}

- (void)symFilterChanged:(id)sender
{
    (void)sender;
    [self refreshSymbols];
}

/* A click on a symbol: the Disassembly at its address. */
- (void)activateSymbol:(int)line
{
    if (line < 0 || line >= (int)_symAddrs.count) return;
    [self showDisassemblyAt:(uint16_t)_symAddrs[(NSUInteger)line].intValue];
}

- (void)addBreakpoint:(id)sender
{
    (void)sender;
    static const int types[4] = { OSIDEBUG_BP_EXEC, OSIDEBUG_BP_READ, OSIDEBUG_BP_WRITE, OSIDEBUG_BP_ACCESS };
    const NSInteger sel = _bpType.indexOfSelectedItem;
    const int type = types[sel >= 0 && sel < 4 ? sel : 0];
    NSString *startText = [_bpStart.stringValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    NSString *endText = [_bpEnd.stringValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    if (startText.length == 0) {
        _bpErr.stringValue = @"Give an address";
        return;
    }
    uint32_t start = 0, end = 0, ignored = 0;
    BOOL ok;
    if (endText.length) {
        ok = osisym_parse_range(_dbg, OSI_SPACE_CPU, startText.UTF8String, &start, &ignored) &&
             osisym_parse_range(_dbg, OSI_SPACE_CPU, endText.UTF8String, &end, &ignored);
    } else {
        /* one field: a number, a symbol or a range lo-hi */
        ok = osisym_parse_range(_dbg, OSI_SPACE_CPU, startText.UTF8String, &start, &end);
    }
    if (!ok || end < start || end > 0xFFFF) {
        _bpErr.stringValue = [NSString stringWithFormat:@"Bad address range: %@%@%@", startText,
                              endText.length ? @" - " : @"", endText];
        return;
    }
    const int bpId = osidebug_breakpoint_add(_dbg, type, (uint16_t)start, (uint16_t)end,
                                             _bpCond.stringValue.UTF8String);
    if (bpId < 0) {
        _bpErr.stringValue = @"The breakpoint was refused: check the condition and the range";
        return;
    }
    _bpErr.stringValue = @"";
    _bpStart.stringValue = @"";
    _bpEnd.stringValue = @"";
    _bpCond.stringValue = @"";
    [self refreshNow];
}

- (void)bpEnabled:(NSButton *)sender
{
    osidebug_breakpoint_enable(_dbg, (int)sender.tag, sender.state == NSControlStateValueOn);
    [self refreshNow];
}

- (void)bpRemove:(NSButton *)sender
{
    osidebug_breakpoint_remove(_dbg, (int)sender.tag);
    [self refreshNow];
}

- (void)clearBreaks:(id)sender
{
    (void)sender;
    osidebug_breakpoint_clear(_dbg);
    [self refreshNow];
}

- (void)clearHits:(id)sender
{
    (void)sender;
    osidebug_breakpoint_clear_hits(_dbg);
    _bpSig = nil;       /* the hit counts redraw */
    [self refreshNow];
}

/* ---- watches, search, trace, pop out ---------------------------------------------- */

- (void)addWatch:(id)sender
{
    (void)sender;
    NSString *text = [_wtEntry.stringValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    NSString *rest = nil;
    const int space = splitSpace(text, (int)_wtSpace.indexOfSelectedItem, &rest);
    if (text.length == 0 || osiwatch_add(space >= 0 ? space : OSI_SPACE_CPU, rest.UTF8String) < 0) {
        [self message:@"Type an address, label, expression or lo-hi range to watch" console:NO];
        return;
    }
    _wtEntry.stringValue = @"";
    [self refreshWatches];
    if ([self tabVisible:TAB_MEMORY]) [self refreshMem];
}

/* A write breakpoint over lo..hi of a space that fires when the value
 * changes. The screen, colour and card spaces map onto their CPU addresses. */
- (void)breakOnChangeSpace:(int)space lo:(uint32_t)lo hi:(uint32_t)hi
{
    uint32_t base;
    switch (space) {
    case OSI_SPACE_CPU:   base = 0; break;
    case OSI_SPACE_VRAM:  base = 0xD000; break;
    case OSI_SPACE_COLOR: base = 0xD400; break;
    default:              base = 0x2000; break;     /* the card's RAM */
    }
    if (hi < lo || base + hi > 0xFFFF ||
        osidebug_breakpoint_add(_dbg, OSIDEBUG_BP_WRITE, (uint16_t)(base + lo), (uint16_t)(base + hi),
                                "value != old") < 0) {
        [self message:@"The breakpoint was refused" console:NO];
        return;
    }
    [self message:@"Breaking when it changes" console:NO];
    [self refreshNow];
}

/* Selects a tab, or raises the window it was popped out into. */
- (void)showTab:(int)tab
{
    if (_popped[tab]) {
        [_popped[tab] makeKeyAndOrderFront:nil];
        return;
    }
    [_tabs selectTabViewItem:_items[tab]];
}

- (void)wtMemory:(NSButton *)sender
{
    uint32_t lo, hi;
    if (!osiwatch_range(_dbg, (int)sender.tag, &lo, &hi)) {
        [self message:@"That watch does not resolve" console:NO];
        return;
    }
    [self showTab:TAB_MEMORY];
    [self showSpace:osiwatch_space((int)sender.tag) lo:lo hi:hi];
}

- (void)wtBreak:(NSButton *)sender
{
    uint32_t lo, hi;
    if (!osiwatch_range(_dbg, (int)sender.tag, &lo, &hi)) {
        [self message:@"That watch does not resolve" console:NO];
        return;
    }
    [self breakOnChangeSpace:osiwatch_space((int)sender.tag) lo:lo hi:hi];
}

- (void)wtRemove:(NSButton *)sender
{
    osiwatch_remove((int)sender.tag);
    [self refreshWatches];
    if ([self tabVisible:TAB_MEMORY]) [self refreshMem];
}

- (void)searchBackward:(BOOL)backward
{
    uint8_t pattern[OSISEARCH_MAX], mask = 0xFF;
    int length = 0, flags = 0;
    const int space = [self memSpaceIndex];
    if (!osisearch_parse((int)_srchKind.indexOfSelectedItem, _srchEntry.stringValue.UTF8String, pattern, &length,
                         &mask, &flags) || length <= 0) {
        _srchNote.stringValue = @"Type hex bytes (A9 00) or some text.";
        return;
    }
    if (!osidebug_is_stopped(_dbg)) {
        _srchNote.stringValue = @"Stop the machine first.";
        return;
    }
    /* from the highlighted hit, else from the top of the dump (the match is
     * strictly after or before `from`, wrapping once) */
    uint32_t from = _memBase[space] ? _memBase[space] - 1 : 0;
    if (_memHl && _memHlSpace == space) from = _memHlLo;
    uint32_t found = 0;
    const int result = osidebug_search_next(_dbg, space, pattern, length, mask, flags, from, backward ? 1 : 0, &found);
    if (result < 0) {
        _srchNote.stringValue = @"Stop the machine first.";
    } else if (result == 0) {
        _srchNote.stringValue = [NSString stringWithFormat:@"Not found in %s.", osimem_space_name(space)];
    } else {
        _srchNote.stringValue = [NSString stringWithFormat:@"Found at $%0*X", memDigits(space), found];
        [self showSpace:space lo:found hi:found + (uint32_t)length - 1];
    }
}

- (void)searchNext:(id)sender { (void)sender; [self searchBackward:NO]; }
- (void)searchPrev:(id)sender { (void)sender; [self searchBackward:YES]; }

/* Both Record buttons follow the engine's one recorder. */
- (void)syncRecord:(BOOL)on
{
    for (int k = 0; k < 2; k++) {
        const NSInteger want = on ? NSControlStateValueOn : NSControlStateValueOff;
        if (_hRec[k].state != want) {
            _hRec[k].state = want;
            setButtonAccent(_hRec[k], on);
        }
    }
}

- (void)histRec:(NSButton *)sender
{
    osidebug_trace_enable(_dbg, sender.state == NSControlStateValueOn);
    [self syncRecord:osidebug_trace_enabled(_dbg) != 0];
    [self refreshTab];
}

- (void)histChanged:(id)sender
{
    (void)sender;
    [self refreshTab];
}

- (void)histClear:(id)sender
{
    (void)sender;
    osidebug_trace_clear(_dbg);
    [self refreshTab];
}

- (void)popOutCurrent:(id)sender
{
    (void)sender;
    const NSInteger tab = [self currentTab];
    if (tab >= 0) [self popOutTab:(int)tab];
}

/* Moves a tab into a window of its own. One tab always stays. */
- (void)popOutTab:(int)tab
{
    if (tab < 0 || tab >= NUM_TABS || _popped[tab] || _tabs.numberOfTabViewItems <= 1) return;
    NSTabViewItem *item = _items[tab];
    NSView *view = item.view;
    [_tabs removeTabViewItem:item];

    NSWindow *win = [[NSWindow alloc]
        initWithContentRect:NSMakeRect(0, 0, 820, 580)
                  styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                            NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable
                    backing:NSBackingStoreBuffered
                      defer:NO];
    win.title = [@"Challenger 1P Debugger - " stringByAppendingString:kTabTitles[tab]];
    win.releasedWhenClosed = NO;
    win.delegate = self;
    NSButton *dockBtn = [self button:@"Dock" action:@selector(dockButton:)];
    dockBtn.tag = tab;
    dockBtn.toolTip = @"Put this tab back in the debugger";
    NSView *root = [[NSView alloc] init];
    dockBtn.translatesAutoresizingMaskIntoConstraints = NO;
    view.translatesAutoresizingMaskIntoConstraints = NO;
    [root addSubview:dockBtn];
    [root addSubview:view];
    [dockBtn.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:8].active = YES;
    [dockBtn.topAnchor constraintEqualToAnchor:root.topAnchor constant:8].active = YES;
    [view.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:8].active = YES;
    [view.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-8].active = YES;
    [view.topAnchor constraintEqualToAnchor:dockBtn.bottomAnchor constant:6].active = YES;
    [view.bottomAnchor constraintEqualToAnchor:root.bottomAnchor constant:-8].active = YES;
    win.contentView = root;
    OsiSetHelpContext(win, [@"debugger/" stringByAppendingString:kHelpTabs[tab]]);
    _popped[tab] = win;
    [win center];
    [win makeKeyAndOrderFront:nil];
    [self updateHelpContext];
    [self refreshTab];
}

- (void)dockButton:(id)sender
{
    [self dockTab:(int)((NSButton *)sender).tag];
}

/* Puts a popped-out tab back where it was in the order. */
- (void)dockTab:(int)tab
{
    if (tab < 0 || tab >= NUM_TABS) return;
    NSWindow *win = _popped[tab];
    if (!win) return;
    NSTabViewItem *item = _items[tab];
    NSView *view = item.view;
    int position = 0;
    _popped[tab] = nil;
    win.delegate = nil;
    [view removeFromSuperview];
    view.translatesAutoresizingMaskIntoConstraints = YES;     /* the tab view sizes it again */
    item.view = view;
    for (int t = 0; t < tab; t++)
        if (!_popped[t]) position++;
    [_tabs insertTabViewItem:item atIndex:position];
    [_tabs selectTabViewItem:item];
    [win orderOut:nil];
    [self updateHelpContext];
    [self refreshTab];
}

/* ---- refreshers ------------------------------------------------------------------ */

/* Everything the window shows, read back now: the status and the visible
 * tab. The poll compares against what was seen here. */
- (void)refreshNow
{
    _seenGen = osidebug_generation(_dbg);
    _wasStopped = osidebug_is_stopped(_dbg) != 0;
    _liveTicks = 0;
    [self refreshStatus];
    [self refreshTab];
}

/* The registers, and each tab on show (the notebook's page and any popped-out
 * window): the others refresh when they are selected. */
- (void)refreshTab
{
    [self refreshCpu];
    if (![self tabVisible:TAB_VIDEO]) _videoShown = NO;
    for (int t = 0; t < NUM_TABS; t++)
        if ([self tabVisible:t]) [self refreshTabAt:t];
}

- (void)refreshTabAt:(int)tab
{
    switch (tab) {
    case TAB_DISASM: [self refreshDisasm]; break;
    case TAB_MEMORY: [self refreshMem]; break;
    case TAB_BREAKS: [self refreshBps]; break;
    case TAB_WATCHES: [self refreshWatches]; break;
    case TAB_CART: [self refreshCart]; break;
    case TAB_TRACE: [self refreshHist:0]; break;
    case TAB_HIST: [self refreshHist:1]; break;
    case TAB_VIDEO: [self refreshVideo]; break;
    case TAB_SOUND: [self refreshSound]; break;
    case TAB_SYMBOLS: [self refreshSymbols]; break;
    case TAB_FUJINET: [self refreshFujinet:NO]; break;
    default: break;
    }
}

- (void)refreshStatus
{
    char reason[160];
    int addr = -1;
    const BOOL stopped = osidebug_is_stopped(_dbg) != 0;
    reason[0] = '\0';
    osidebug_stop_reason(_dbg, reason, (int)sizeof reason, &addr);
    NSString *why = cstr(reason);
    _status.stringValue = stopped ? [NSString stringWithFormat:@"Stopped%@%@", why.length ? @": " : @"", why] : @"Running";
    _runBtn.title = stopped ? @"Run (F5)" : @"Stop (F5)";
    setButtonAccent(_runBtn, stopped);    /* the accent while stopped */
}

- (void)refreshCpu
{
    osidebug_cpu c;
    osidebug_cpu_get(_dbg, &c);
    const unsigned vals[NUM_REGS] = { c.a, c.x, c.y, c.s, c.p, (unsigned)c.pc };
    for (int i = 0; i < NUM_REGS; i++) {
        if (_reg[i].currentEditor) continue;        /* never over a field being edited */
        _reg[i].stringValue = kRegs[i].digits == 4
            ? [NSString stringWithFormat:@"%04X", vals[i] & 0xffff]
            : [NSString stringWithFormat:@"%02X", vals[i] & 0xff];
    }
    const int flags[NUM_FLAGS] = { c.n, c.v, c.b, c.d, c.i, c.z, c.c };
    for (int i = 0; i < NUM_FLAGS; i++) _flag[i].state = flags[i] ? NSControlStateValueOn : NSControlStateValueOff;
    NSMutableString *stack = [NSMutableString string];
    for (int i = 0; i < c.stack_n && i < (int)sizeof c.stack; i++) [stack appendFormat:@" %02X", c.stack[i]];
    NSMutableString *line = [NSMutableString stringWithFormat:
        @"%s   line %d  cycle %d  frame %u   cycles %llu  instructions %llu  undocumented %llu   %.3f MHz   stack%@",
        osi_machine_name(c.machine), c.vpos, c.hpos, c.frame, (unsigned long long)c.cycles,
        (unsigned long long)c.instructions, (unsigned long long)c.undocumented, c.cpu_hz / 1.0e6,
        stack.length ? stack : @" (empty)"];
    if (c.jammed) [line appendString:@"   JAM (BREAK frees it)"];
    if (c.in_reset) [line appendString:@"   IN RESET (BREAK held)"];
    if (c.irq) [line appendString:@"   IRQ"];
    if (c.nmi) [line appendString:@"   NMI"];
    _beam.stringValue = line;
}

/* The Memory tab: a hex dump of the space chosen a page at a time. A CPU row
 * ends with the name of the region it lies in (one osidebug_memory_map per
 * refresh), a screen or colour row with its row and column. The highlighted
 * range is the accent fill, the watched ranges the selection colour. */
- (void)refreshMem
{
    static osidebug_region regions[MAX_REGIONS];
    const int space = [self memSpaceIndex];
    const uint32_t size = (uint32_t)osidebug_space_size(_dbg, space);
    uint32_t base = _memBase[space];
    if (size > MEM_BYTES && base > size - MEM_BYTES) base = size - MEM_BYTES;
    if (size <= MEM_BYTES) base = 0;
    base &= ~0xFu;
    _memBase[space] = base;
    const int digits = memDigits(space);

    uint8_t data[MEM_BYTES];
    memset(data, 0, sizeof data);
    const int got = osidebug_read(_dbg, space, base, data, MEM_BYTES);
    int regionCount = 0;
    int cols = 32;
    if (space == OSI_SPACE_CPU) {
        regionCount = osidebug_memory_map(_dbg, regions, MAX_REGIONS);
        if (regionCount < 0) regionCount = 0;
        if (regionCount > MAX_REGIONS) regionCount = MAX_REGIONS;
    } else if (space == OSI_SPACE_VRAM || space == OSI_SPACE_COLOR) {
        osidebug_video v;
        memset(&v, 0, sizeof v);
        osidebug_video_get(_dbg, &v);
        if (v.cols > 0) cols = v.cols;
    }

    uint32_t watchLo[OSIWATCH_MAX], watchHi[OSIWATCH_MAX];
    int watchCount = 0;
    for (int i = 0; i < osiwatch_count() && watchCount < OSIWATCH_MAX; i++) {
        uint32_t lo, hi;
        if (osiwatch_space(i) == space && osiwatch_range(_dbg, i, &lo, &hi)) {
            watchLo[watchCount] = lo;
            watchHi[watchCount] = hi;
            watchCount++;
        }
    }

    NSMutableString *text = [NSMutableString stringWithFormat:@"%*s  0  1  2  3  4  5  6  7   8  9  A  B  C  D  E  F\n",
                                                             digits, ""];
    NSMutableArray<NSValue *> *marks = [NSMutableArray array];          /* the highlighted bytes' cells */
    NSMutableArray<NSValue *> *watchMarks = [NSMutableArray array];     /* the watched ones */
    const BOOL hl = _memHl && _memHlSpace == space;
    for (int row = 0; row < MEM_ROWS; row++) {
        const uint32_t rowBase = base + (uint32_t)row * 16;
        if (rowBase >= size) break;
        [text appendFormat:@"%0*X  ", digits, rowBase];
        for (int pass = 0; pass < 2; pass++) {
            for (int col = 0; col < 16; col++) {
                const uint32_t addr = rowBase + (uint32_t)col;
                if (pass == 0 && col == 8) [text appendString:@" "];
                NSMutableArray<NSValue *> *target = nil;
                if (hl && addr >= _memHlLo && addr <= _memHlHi) {
                    target = marks;
                } else {
                    for (int w = 0; w < watchCount; w++)
                        if (addr >= watchLo[w] && addr <= watchHi[w]) { target = watchMarks; break; }
                }
                const uint8_t byte = data[row * 16 + col];
                if (target) [target addObject:[NSValue valueWithRange:NSMakeRange(text.length, pass == 0 ? 2 : 1)]];
                if (pass == 0) [text appendFormat:@"%02X ", byte];
                else [text appendFormat:@"%c", (byte >= 0x20 && byte < 0x7F) ? (char)byte : '.'];
            }
            if (pass == 0) [text appendString:@" "];
        }
        if (space == OSI_SPACE_CPU) {
            char region[64];
            region[0] = '\0';
            osimem_region_name(regions, regionCount, (uint16_t)rowBase, region, (int)sizeof region);
            [text appendFormat:@"  %s\n", region];
        } else if (space == OSI_SPACE_VRAM || space == OSI_SPACE_COLOR) {
            [text appendFormat:@"  row %u col %u\n", rowBase / (uint32_t)cols, rowBase % (uint32_t)cols];
        } else {
            [text appendString:@"\n"];
        }
    }
    if (got <= 0) [text appendString:@"\n(the machine is not running)\n"];
    NSMutableAttributedString *styled = [[NSMutableAttributedString alloc] initWithString:text attributes:monoAttrs()];
    for (NSValue *value in watchMarks)
        [styled addAttribute:NSBackgroundColorAttributeName value:NSColor.selectedTextBackgroundColor
                       range:value.rangeValue];
    for (NSValue *value in marks) [styled addAttributes:accentAttrs() range:value.rangeValue];
    setStyledText(_mem, styled);
}

- (void)refreshDisasm
{
    static osidebug_line lines[DISASM_WINDOW];
    int pcLine = -1;
    if (_followPc.state == NSControlStateValueOn) {
        osidebug_cpu c;
        osidebug_cpu_get(_dbg, &c);
        /* the PC a third of the way down */
        _disasmAddr = (uint16_t)osidebug_row_address(_dbg, (uint16_t)c.pc, -(DISASM_WINDOW / 3));
    }
    int n = osidebug_disassemble(_dbg, _disasmAddr, lines, DISASM_WINDOW, &pcLine);
    if (n < 0) n = 0;
    if (n > DISASM_WINDOW) n = DISASM_WINDOW;
    _lineCount = n;

    /* "●> FD00  AD 00 DF    LABEL            LDA   $DF00  ; note": the
     * ranges are the line, its label and its comment, for the colours */
    NSMutableString *text = [NSMutableString string];
    NSRange ranges[DISASM_WINDOW], labels[DISASM_WINDOW], notes[DISASM_WINDOW];
    for (int i = 0; i < n; i++) {
        _lineAddr[i] = lines[i].address;
        /* a red dot for a breakpoint, a grey ring for a disabled one */
        NSString *gutter = lines[i].has_breakpoint ? @"●" : (lines[i].bp_disabled ? @"○" : @" ");
        NSString *label = cstr(lines[i].label), *comment = cstr(lines[i].comment);
        NSMutableString *line = [NSMutableString stringWithFormat:@"%@%c %04X  ", gutter,
                                 lines[i].is_pc ? '>' : ' ', lines[i].address];
        [line appendString:padTo(cstr(lines[i].bytes), 11)];
        [line appendString:@"  "];
        labels[i] = NSMakeRange(text.length + line.length, label.length);
        [line appendString:padTo(label, 16)];
        [line appendString:@" "];
        [line appendString:padTo(cstr(lines[i].disasm), 24)];
        notes[i] = NSMakeRange(NSNotFound, 0);
        if (comment.length) {
            notes[i] = NSMakeRange(text.length + line.length, comment.length + 3);
            [line appendString:@" ; "];
            [line appendString:comment];
        }
        ranges[i] = NSMakeRange(text.length, line.length);
        [text appendString:line];
        [text appendString:@"\n"];
    }
    if (n == 0) [text appendString:@"(no disassembly: the debugger is not attached)\n"];

    NSMutableAttributedString *styled = [[NSMutableAttributedString alloc] initWithString:text attributes:monoAttrs()];
    for (int i = 0; i < n; i++) {
        /* labels and comments grey */
        if (labels[i].length)
            [styled addAttribute:NSForegroundColorAttributeName value:NSColor.systemGrayColor range:labels[i]];
        if (notes[i].location != NSNotFound)
            [styled addAttribute:NSForegroundColorAttributeName value:NSColor.systemGrayColor range:notes[i]];
        /* the gutter: a breakpoint red, a disabled one grey */
        if (lines[i].has_breakpoint || lines[i].bp_disabled)
            [styled addAttribute:NSForegroundColorAttributeName
                           value:lines[i].has_breakpoint ? breakpointRed() : NSColor.systemGrayColor
                           range:NSMakeRange(ranges[i].location, 1)];
    }
    /* the line picked for Run to Cursor */
    for (int i = 0; i < n; i++)
        if (_selAddr >= 0 && lines[i].address == _selAddr && !lines[i].is_pc)
            [styled addAttribute:NSBackgroundColorAttributeName value:NSColor.selectedTextBackgroundColor
                           range:ranges[i]];
    /* the PC's line in the accent colour with dark ink, last so its
     * colours win */
    for (int i = 0; i < n; i++)
        if (lines[i].is_pc) [styled addAttributes:accentAttrs() range:ranges[i]];
    [_disasm.textStorage setAttributedString:styled];
    NSScrollView *scroll = _disasm.enclosingScrollView;
    [scroll.contentView scrollToPoint:NSMakePoint(scroll.contentView.bounds.origin.x, 0)];
    [scroll reflectScrolledClipView:scroll.contentView];
}

/* The Video tab: the controller says what changed. Forced when the tab
 * has just come on show. */
- (void)refreshVideo
{
    [_video refreshForce:!_videoShown];
    _videoShown = YES;
}

- (void)refreshBps
{
    static osidebug_breakpoint bps[MAX_BPS];
    int n = osidebug_breakpoint_list(_dbg, bps, MAX_BPS);
    if (n < 0) n = 0;
    if (n > MAX_BPS) n = MAX_BPS;

    /* the first line: why it stopped, or that it runs */
    {
        char reason[160];
        int where = -1;
        reason[0] = '\0';
        osidebug_stop_reason(_dbg, reason, (int)sizeof reason, &where);
        NSString *why = cstr(reason);
        _bpStop.stringValue = osidebug_is_stopped(_dbg)
            ? [NSString stringWithFormat:@"Stopped: %@", why.length ? why : @"stopped"]
            : @"Running.";
    }

    /* the rows are rebuilt only when something in them changed (a refresh
     * must not eat a click) */
    NSMutableString *signature = [NSMutableString string];
    NSMutableArray<NSString *> *descriptions = [NSMutableArray array];
    for (int i = 0; i < n; i++) {
        char desc[256];
        desc[0] = '\0';
        osibp_describe(_dbg, &bps[i], desc, (int)sizeof desc);
        [descriptions addObject:cstr(desc)];
        [signature appendFormat:@"%d %d %u %@\n", bps[i].id, bps[i].enabled, bps[i].hits, descriptions[(NSUInteger)i]];
    }
    if ([signature isEqualToString:_bpSig]) return;
    _bpSig = signature;

    for (NSView *v in [_bpList.arrangedSubviews copy]) [_bpList removeView:v];
    if (n == 0) [_bpList addArrangedSubview:[self label:@"No breakpoints"]];
    for (int i = 0; i < n; i++) {
        NSButton *box = [NSButton checkboxWithTitle:[NSString stringWithFormat:@"#%d", bps[i].id]
                                             target:self action:@selector(bpEnabled:)];
        box.state = bps[i].enabled ? NSControlStateValueOn : NSControlStateValueOff;
        box.tag = bps[i].id;
        box.font = monoFont();
        [box.widthAnchor constraintEqualToConstant:70].active = YES;
        NSButton *remove = [self button:@"Remove" action:@selector(bpRemove:)];
        remove.tag = bps[i].id;
        [remove.widthAnchor constraintEqualToConstant:70].active = YES;
        NSStackView *row = hstack(@[box, tableCell(descriptions[(NSUInteger)i], 0, NO),
                                    tableCell([NSString stringWithFormat:@"%u", bps[i].hits], 60, NO), remove]);
        row.distribution = NSStackViewDistributionFill;
        [_bpList addArrangedSubview:row];
        [row.widthAnchor constraintEqualToAnchor:_bpList.widthAnchor].active = YES;
    }
}

- (void)refreshWatches
{
    const int n = osiwatch_count();
    NSMutableArray<NSString *> *lines = [NSMutableArray array];
    NSMutableString *signature = [NSMutableString string];
    for (int i = 0; i < n; i++) {
        char buf[256];
        buf[0] = '\0';
        osiwatch_format(_dbg, i, buf, (int)sizeof buf);
        [lines addObject:cstr(buf)];
        [signature appendFormat:@"%@\n", lines[(NSUInteger)i]];
    }
    [signature appendFormat:@"%u", osiwatch_generation()];
    if ([signature isEqualToString:_wtSig]) return;      /* a refresh must not eat a click */
    _wtSig = signature;

    for (NSView *v in [_wtList.arrangedSubviews copy]) [_wtList removeView:v];
    if (n == 0) [_wtList addArrangedSubview:[self label:@"No watches"]];
    for (int i = 0; i < n; i++) {
        NSButton *mem = [self button:@"Show in Memory" action:@selector(wtMemory:)];
        mem.tag = i;
        NSButton *brk = [self button:@"Break on Change" action:@selector(wtBreak:)];
        brk.tag = i;
        NSButton *remove = [self button:@"Remove" action:@selector(wtRemove:)];
        remove.tag = i;
        NSStackView *row = hstack(@[tableCell(lines[(NSUInteger)i], 0, NO), mem, brk, remove]);
        row.distribution = NSStackViewDistributionFill;
        [_wtList addArrangedSubview:row];
        [row.widthAnchor constraintEqualToAnchor:_wtList.widthAnchor].active = YES;
    }
}

static NSString *yesNo(int value) { return value ? @"yes" : @"no"; }

/* The 5-bit and 8-bit register as the bits set, "NV-BDIZC" style: a letter a
 * set bit, a dot a clear one. */
static NSString *bitLetters(unsigned value, const char *letters)
{
    NSMutableString *s = [NSMutableString string];
    const size_t n = strlen(letters);
    for (size_t i = 0; i < n; i++) [s appendFormat:@"%c", (value >> (n - 1 - i)) & 1u ? letters[i] : '.'];
    return s;
}

/* Card & I/O: the keyboard matrix, then the FujiNet card (RAM blocks, DIP
 * switches, floppy, pipe), the I/O registers and the memory map; the I/O
 * register accesses beside them. */
- (void)refreshCart
{
    static osidebug_region regions[MAX_REGIONS];
    static osidebug_io_event ioEvents[IOEV_MAX];
    osidebug_card c;
    osidebug_io io;
    osidebug_video v;
    char info[256];
    memset(&c, 0, sizeof c);
    memset(&io, 0, sizeof io);
    memset(&v, 0, sizeof v);
    info[0] = '\0';
    osidebug_card_get(_dbg, &c);
    osidebug_card_info(_dbg, info, (int)sizeof info);
    osidebug_io_get(_dbg, &io);
    osidebug_video_get(_dbg, &v);
    [_keyMatrix setIo:&io];

    NSMutableString *s = [NSMutableString stringWithFormat:@"%@\n\n", cstr(info)];
    if (!c.present) {
        [s appendString:@"(no FujiNet card on J1)\n"];
    } else {
        [s appendFormat:@"Link         %s\n", c.link_up ? "up" : "down"];
        [s appendFormat:@"Enabled      $%02X  RAM blocks %@  floppy %@   (bits 0-2 the RAM, bit 3 the floppy)\n",
            c.enabled, bitLetters(c.enabled & 7, "321"), yesNo((c.enabled >> 3) & 1)];
        [s appendFormat:@"NVRAM saved  $%02X   DIP forced off $%02X   CONFIG prefs $%02X (%@ 48x12, %@ colour, %@ 32x28)\n",
            c.saved, c.forced_off, c.prefs, yesNo(c.prefs & 1), yesNo((c.prefs >> 1) & 1), yesNo((c.prefs >> 2) & 1)];
        [s appendString:@"\nFloppy (PIA $C000, ACIA $C010)\n"];
        [s appendFormat:@"  PIA  ORA $%02X DDRA $%02X CRA $%02X   ORB $%02X DDRB $%02X CRB $%02X   port A reads $%02X\n",
            c.pia_ora, c.pia_ddra, c.pia_cra, c.pia_orb, c.pia_ddrb, c.pia_crb, c.pia_in_a];
        [s appendFormat:@"  ACIA CR $%02X SR $%02X RDR $%02X\n", c.acia_cr, c.acia_sr, c.acia_rdr];
        [s appendFormat:@"  drive %c   head on track A %d, B %d   head %s   write gate %s\n", c.drive ? 'B' : 'A',
            c.track[0], c.track[1], c.head_loaded ? "loaded" : "up", c.writing ? "open" : "closed"];
        [s appendFormat:@"  disks present %@%@   write protected %@%@   track in buffer: %@\n",
            (c.present_mask & 1) ? @"A" : @"-", (c.present_mask & 2) ? @"B" : @"-",
            (c.wprot_mask & 1) ? @"A" : @"-", (c.wprot_mask & 2) ? @"B" : @"-", yesNo(c.track_loaded)];
        [s appendFormat:@"  index hole %@   %u us into the revolution   frame slot %d%@\n", yesNo(c.index),
            c.rev_pos_us, c.slot, c.slot < 0 ? @" (in the hole)" : @""];
        [s appendString:@"\nPipe ($C200)\n"];
        [s appendFormat:@"  status $%02X   %d bytes waiting   %d bytes queued   tick $%02X   %s\n", c.pipe_status,
            c.pipe_avail, c.pipe_tx, c.tick,
            c.link_state == 0 ? "link idle" : (c.link_state == 1 ? "waiting for a reply" : "reply orphaned")];
    }

    /* the I/O registers */
    [s appendString:@"\nI/O registers\n"];
    [s appendFormat:@"  $DF00 keyboard  row select $%02X   reads $%02X   SHIFT LOCK %@   BREAK %@\n", io.row_select,
        io.reads_as, io.shift_lock ? @"on" : @"off", io.break_held ? @"held" : @"up"];
    [s appendFormat:@"  $D800 control   $%02X   %s, colour %@, DAC %@\n", v.d800, v.wide ? "64 x 16" : "32 x 32",
        yesNo(v.color_on), yesNo(v.dac_on)];
    [s appendFormat:@"  $F000 cassette  CR $%02X SR $%02X RDR $%02X TDR $%02X   %d baud   %s\n", io.acia_cr, io.acia_sr,
        io.acia_rdr, io.acia_tdr, io.baud,
        io.tape_playing ? "playing" : (io.tape_recording ? "recording" : "idle")];
    if (io.tape_playing) [s appendFormat:@"                  sent %u of %u bytes\n", io.tape_pos, io.tape_len];
    if (io.tape_recording) [s appendFormat:@"                  %u bytes recorded\n", io.tape_recorded];
    [s appendFormat:@"  $F7C0/$F7E0     tone divisor $%02X, control $%02X\n", io.tone_div, io.ctl630];

    /* the memory map, once */
    [s appendString:@"\nMemory map\n"];
    int regionCount = osidebug_memory_map(_dbg, regions, MAX_REGIONS);
    if (regionCount < 0) regionCount = 0;
    if (regionCount > MAX_REGIONS) regionCount = MAX_REGIONS;
    if (regionCount == 0) [s appendString:@"  (not available)\n"];
    for (int i = 0; i < regionCount; i++)
        [s appendFormat:@"  %04X-%04X  %c%c  %@\n", regions[i].low, regions[i].high, regions[i].readable ? 'r' : '-',
                        regions[i].writable ? 'w' : '-', cstr(regions[i].name)];
    setText(_cardText, s, NO);

    int n = osidebug_io_events(_dbg, ioEvents, IOEV_MAX);
    if (n < 0) n = 0;
    if (n > IOEV_MAX) n = IOEV_MAX;
    NSMutableString *ioLog = [NSMutableString stringWithString:@"frame       cycle  PC     access\n"];
    for (int i = 0; i < n; i++)
        [ioLog appendFormat:@"%5u %11llu  $%04X  %s $%04X = $%02X\n", ioEvents[i].frame,
            (unsigned long long)ioEvents[i].cycle, ioEvents[i].pc, ioEvents[i].is_write ? "write" : "read ",
            ioEvents[i].addr, ioEvents[i].value];
    if (n == 0) [ioLog appendString:@"(none yet)\n"];
    setText(_ioLog, ioLog, atEnd(_ioLog));
}

/* Sound: the DAC and the 630's tone, and the timeline of writes to the
 * registers that make sound. */
- (void)refreshSound
{
    static osidebug_io_event events[SNDEV_FETCH];
    osidebug_io io;
    memset(&io, 0, sizeof io);
    osidebug_io_get(_dbg, &io);
    _soundMode.stringValue = [NSString stringWithFormat:@"DAC %s   value $%02X   |   630 tone %s   divisor $%02X   %d Hz",
                              io.dac_on ? "on" : "off", io.dac_value, io.tone_on ? "on" : "off", io.tone_div,
                              io.tone_hz];
    _soundLevel.doubleValue = io.dac_on ? io.dac_value : 0;
    _soundInfo.stringValue = [NSString stringWithFormat:@"%u / %d   $F7E0 = $%02X   %llu samples made", io.dac_value,
                              SOUND_LEVEL_MAX, io.ctl630, (unsigned long long)io.audio_samples];
    int n = osidebug_io_events(_dbg, events, SNDEV_FETCH);
    if (n < 0) n = 0;
    if (n > SNDEV_FETCH) n = SNDEV_FETCH;
    int keep[SNDEV_MAX], kept = 0;
    for (int i = n - 1; i >= 0 && kept < SNDEV_MAX; i--) {
        const uint16_t a = events[i].addr;
        if (events[i].is_write && (a == 0xDF00 || a == 0xD800 || a == 0xF7C0 || a == 0xF7E0)) keep[kept++] = i;
    }
    NSMutableString *log = [NSMutableString stringWithString:@"frame     PC  register\n"];
    for (int k = kept - 1; k >= 0; k--) {
        const osidebug_io_event *e = &events[keep[k]];
        const char *what = e->addr == 0xDF00 ? "DAC / keyboard" : (e->addr == 0xD800 ? "control"
                           : (e->addr == 0xF7C0 ? "tone divisor" : "630 control"));
        [log appendFormat:@"%5u  $%04X  $%04X = $%02X  %s\n", e->frame, e->pc, e->addr, e->value, what];
    }
    if (kept == 0) [log appendString:@"(none yet)\n"];
    setText(_soundLog, log, atEnd(_soundLog));
}

/* The symbol table, filtered: "AAAA  name  [bank N]", ordered by address.
 * The table's own order is unstable, so it is asked again each time. */
- (void)refreshSymbols
{
    const int total = osidebug_symbols_count(_dbg);
    NSString *filter = [_symFilter.stringValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    int *indices = total > 0 ? malloc((size_t)total * sizeof *indices) : NULL;
    int shown = 0;
    if (indices) shown = osidebug_symbols_filter(_dbg, filter.UTF8String, indices, total);
    if (shown < 0) shown = 0;
    NSMutableString *text = [NSMutableString string];
    [_symAddrs removeAllObjects];
    [_symBanks removeAllObjects];
    for (int i = 0; i < shown; i++) {
        uint16_t address = 0;
        char name[96];
        int bank = -1;
        name[0] = '\0';
        if (!osidebug_symbols_get(_dbg, indices[i], &address, name, (int)sizeof name, &bank)) continue;
        [text appendFormat:@"%04X  %@", address, padTo(cstr(name), 32)];
        if (bank >= 0) [text appendFormat:@"  bank %d", bank];
        [text appendString:@"\n"];
        [_symAddrs addObject:@(address)];
        [_symBanks addObject:@(bank)];
    }
    free(indices);
    if (_symAddrs.count == 0) [text appendString:@"(no symbols)\n"];
    NSScrollView *scroll = _symList.enclosingScrollView;
    const NSPoint at = scroll ? scroll.contentView.bounds.origin : NSZeroPoint;
    if (![_symList.string isEqualToString:text]) {
        _symList.string = text;
        if (scroll) {
            [scroll.contentView scrollToPoint:at];
            [scroll reflectScrolledClipView:scroll.contentView];
        }
    }
    _symCount.stringValue = [NSString stringWithFormat:@"%lu of %d symbols%@", (unsigned long)_symAddrs.count, total,
                                                       filter.length ? @" (filtered)" : @""];
}

/* Trace (idx 0) and History (idx 1): the newest HIST_SHOWN lines of the
 * engine's ring that pass the filter, oldest first. */
- (void)refreshHist:(int)idx
{
    static osidebug_trace ring[HIST_RING];
    static int hit[HIST_SHOWN];
    const BOOL on = osidebug_trace_enabled(_dbg) != 0;
    [self syncRecord:on];

    uint16_t lo = 0, hi = 0xFFFF;
    uint32_t rangeLo = 0, rangeHi = 0;
    int filter = OSIDEBUG_TRACE_ALL;
    BOOL badRange = NO;
    switch (_hFilter[idx].indexOfSelectedItem) {
    case 1: filter = OSIDEBUG_TRACE_BRANCHES; break;
    case 2:
        if (osisym_parse_range(_dbg, OSI_SPACE_CPU, _hRange[idx].stringValue.UTF8String, &rangeLo, &rangeHi)) {
            lo = (uint16_t)rangeLo;
            hi = (uint16_t)rangeHi;
            filter = OSIDEBUG_TRACE_RANGE;
        } else {
            badRange = YES;
        }
        break;
    default: break;
    }
    const int total = osidebug_trace_count(_dbg);
    /* newest first: unfiltered, only the lines shown are needed */
    int n = osidebug_trace_read(_dbg, ring, filter == OSIDEBUG_TRACE_ALL ? HIST_SHOWN : HIST_RING);
    if (n < 0) n = 0;
    int shown = 0;
    for (int i = 0; i < n && shown < HIST_SHOWN; i++)
        if (osidebug_trace_match(&ring[i], filter, lo, hi)) hit[shown++] = i;

    NSMutableString *t = [NSMutableString string];
    for (int k = shown - 1; k >= 0; k--) {
        char line[256];
        line[0] = '\0';
        osidebug_trace_format(&ring[hit[k]], line, (int)sizeof line);
        [t appendString:cstr(line)];
        [t appendString:@"\n"];
    }
    NSString *note;
    if (!on && total == 0)
        note = @"recording off";
    else
        note = [NSString stringWithFormat:@"%@, %d instructions%@", on ? @"recording" : @"recording off", total,
                shown < total ? [NSString stringWithFormat:@" (showing %d)", shown] : @""];
    if (badRange) note = [note stringByAppendingString:@" (range not understood: showing all)"];
    _hNote[idx].stringValue = note;
    setText(_hText[idx], t, YES);
}

/* The packet log is rebuilt only when it changed: a new packet, or a
 * repeat (which moves the newest serial on). */
- (void)refreshFujinet:(BOOL)force
{
    static osidebug_fuji_packet p[FUJI_PACKETS_MAX];
    static char state[2048];
    char status[128];
    int n = osidebug_fujinet_trace(_dbg, p, FUJI_PACKETS_MAX);
    if (n < 0) n = 0;

    status[0] = '\0';
    if (osisession_fujinet_external(_session)) {
        osisession_card_status(_session, status, (int)sizeof status);
        _fujiNote.stringValue = [NSString stringWithFormat:@"External FujiNet at %s. Card: %@.",
                                 osisession_boip_endpoint(_session), cstr(status)];
    } else if (!osisession_fujinet_running(_session)) {
        _fujiNote.stringValue = @"FujiNet is off (Preferences ▸ FujiNet).";
    } else {
        osisession_card_status(_session, status, (int)sizeof status);
        _fujiNote.stringValue = [NSString stringWithFormat:@"FujiNet is on. Card: %@.", cstr(status)];
    }
    state[0] = '\0';
    osidebug_fujinet_state(_dbg, state, (int)sizeof state);
    setText(_fujiState, cstr(state), NO);

    if (!force && n == _fujiCount && (n == 0 || p[n - 1].serial == _fujiLast)) return;
    const BOOL follow = force || _fujiCount < 0 || atEnd(_fujiText);
    _fujiCount = n;
    _fujiLast = n > 0 ? p[n - 1].serial : 0;
    NSMutableString *s = [NSMutableString string];
    for (int i = 0; i < n; i++) {
        if (i) [s appendString:@"\n"];
        [s appendString:cstr(p[i].text)];
        if (p[i].repeat > 1) [s appendFormat:@" ×%u", p[i].repeat];
        [s appendString:@"\n     "];
        for (int k = 0; k < p[i].nbytes && k < (int)sizeof p[i].data; k++)
            [s appendFormat:@"%02X ", p[i].data[k]];
        if (p[i].nbytes > (int)sizeof p[i].data) [s appendString:@"…"];
    }
    if (n == 0) [s appendString:@"(no FujiBus packets since the trace was cleared)"];
    setText(_fujiText, s, follow);
}

@end
