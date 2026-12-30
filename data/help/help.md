This is the text of FujiNet Go OSI's built-in Help (Help ▸ FujiNet Go OSI
Help, or Ctrl+Shift+H; ⌘? on a Mac). The app shows each part only to the
frontend it is about; here you see them all. Every topic below is one page in
the app.

# Getting started

FujiNet Go OSI is an Ohio Scientific Challenger 1P with a FujiNet card on its
expansion connector. The computer is the C1P's Model 600 board: its 6502, its
screen, its keyboard, the cassette port, and the Model 630 colour board. The
FujiNet card stands in for the Model 610: 24K of extra memory, the floppy
controller with drives A to D, and FujiNet itself. The FujiNet runs inside the
app, so CONFIG comes up at once and can mount disks from the network.

1. **Start the app.** The C1P powers on and its monitor asks **D/C/W/M ?**.
   The app answers **D** for you, so the C1P boots FujiNet's CONFIG from drive
   A. See [The FujiNet card](#the-fujinet-card).
2. **Pick a disk in CONFIG.** Choose a host (the SD folder or a server on the
   network), a disk on it and a drive, and boot it.
3. **Or start BASIC.** Press **BREAK** (<kbd>Pause</kbd>), then **C**, then
   **RETURN** twice, and the C1P's Microsoft BASIC says **OK**. See
   [Break and power](#break-and-power).
4. **Type.** What you type on your keyboard is what the C1P gets. See
   [The keyboard](#the-keyboard).
5. **Change the computer.** [Preferences](#preferences) picks the machine, the
   memory, the 630 board, the picture, the keys and FujiNet.

## This Help

The list on the left has a topic for each part of the app; the search box
above it finds every section that has all the words you type. A **Help**
button in Preferences, the Debugger, the Controllers window and the FujiNet
console log opens the topic for what it shows, and <kbd>Ctrl+Shift+H</kbd>
does the same for the window you are in.

<!-- only: gnome kde windows -->

<kbd>F1</kbd> does too.

<!-- end -->

The same text is on GitHub, as
[data/help/help.md](https://github.com/FujiNetWIFI/fujinet-go-osi-desktop/blob/main/data/help/help.md).

<!-- only: macos -->

On a Mac, the Help menu's search field also finds Help topics.

<!-- end -->

<!-- context: main -->
# The window

The C1P's screen fills the window. The menus have:

- **File**: **Import Disk to SD…** (<kbd>Ctrl+Shift+I</kbd>), **Open SD
  Folder**, and **Cassette** (see [The cassette](#the-cassette)).
- **Edit**: **Copy Screen Text** (<kbd>Ctrl+Shift+C</kbd>), **Paste**
  (<kbd>Ctrl+Shift+V</kbd>) and **Cancel Paste**. See
  [Paste and copy](#paste-and-copy).
- **Machine**: **Break** (<kbd>Pause</kbd>), **Power Cycle**
  (<kbd>Ctrl+Shift+R</kbd>), **Pause**, **SHIFT LOCK**, **Typing keys** or
  **Positional keys**, and **Preferences…** (<kbd>Ctrl+,</kbd>).
- **View**: **Controllers** (<kbd>F9</kbd>), **Debugger** (<kbd>F12</kbd>)
  and **Full Screen** (<kbd>F11</kbd>).
- **FujiNet**: the web UI, the console log, and Restart FujiNet. See
  [The FujiNet menu](#the-fujinet-menu).
- **Help**: this Help and About.

The status line shows the FujiNet card's link (a dot: lit while the card is
linked), what the card is doing, SHIFT LOCK, the key mode, the cassette and a
paste in progress.

Drop a file on the window to use it: a disk image (`.65d`, `.os5`, or a zip of
one) goes to the SD folder, a `.bas`, `.lod` or `.txt` file plays on the
cassette, and anything else is copied to the SD folder.

The app's own shortcuts use Ctrl and Shift together, or the function keys,
because <kbd>Ctrl</kbd> with a letter is the C1P's **CTRL**: <kbd>Ctrl</kbd>+<kbd>C</kbd>
stops a BASIC program.

## Break and power

- **Break** presses the C1P's **BREAK** key, which is wired to the 6502's
  reset. The monitor then asks **D/C/W/M ?**: **D** boots the disk in drive A,
  **C** starts BASIC from cold (it asks **MEMORY SIZE?** and **TERMINAL
  WIDTH?**; **RETURN** takes the defaults), **W** goes back into BASIC with the
  program you had, and **M** is the machine-language monitor.
- **Power Cycle** switches the C1P off and on: the memory is cleared and the
  FujiNet card puts CONFIG back in drive A, as on the real machine.
- **Pause** stops the C1P where it is; the picture stays.

## The picture

The C1P scans its whole screen memory, but a television shows only the
middle of it. Preferences ▸ Display ▸ **Display area** picks what you see:

| Area | Shows |
|---|---|
| TV (24 x 24, 48 x 12) | what a C1P's TV shows: 24 x 24 characters, or 48 x 12 in the wide mode |
| Superboard III (32 x 28) | the 32 x 28 that programs written for the Superboard III use |
| Whole screen memory | all 32 x 32 (or 64 x 16), the parts a TV hides included |

The Series II C1P has two screen modes, which programs switch: 32 x 32
characters and 64 x 16 (shown as 48 x 12 on a TV). With the Model 630 board
the screen can be in colour; without it, the characters are white, green or
amber (Preferences ▸ Display ▸ **Monochrome**).

# The keyboard

The C1P has a keyboard of its own, with keys a PC does not have: **RUB OUT**,
**LINE FEED**, **REPEAT**, **SHIFT LOCK** and **BREAK**. Its **SHIFT LOCK** is
a key that stays down: with it down, letters come out in capitals, which BASIC
and the monitor need. The app starts with it down.

## Typing and positional keys

The app turns your keys into the C1P's in one of two ways (Machine menu, or
Preferences ▸ Input ▸ **Keys**):

- **Typing** (the default): the character you type is the character the C1P
  gets. <kbd>Shift</kbd>+<kbd>2</kbd> types **"** even though the C1P's **"** is
  on another key; letters follow the C1P's SHIFT LOCK, so they come out in
  capitals while it is down. Each character is a short press, as the C1P's
  keyboard scan needs. Use this for BASIC, the monitor, CONFIG and OS-65D.
- **Positional**: each of your keys is the C1P key in the same place, held for
  as long as you hold yours. Use this for games that watch keys being held.

In both, <kbd>Pause</kbd> is **BREAK** and the arrow keys and
<kbd>Right Alt</kbd> are joystick 1.

In Typing mode:

| Your key | The C1P's |
|---|---|
| Enter | RETURN |
| Backspace or Delete | RUB OUT |
| Esc | ESC |
| Insert | LINE FEED |
| Ctrl + a letter | CTRL and that letter |

## Default keys

In Positional mode, by place on a US keyboard:

| C1P key | Your key |
|---|---|
| 1 to 0 | 1 to 0 |
| : and - | - and = |
| RUB OUT | Backspace |
| ESC | Esc |
| LINE FEED | \[ |
| RETURN | Enter |
| REPEAT | \\ |
| CTRL | Ctrl |
| SHIFT LOCK | Caps Lock |
| SHIFT | Shift (left and right) |
| ; , . / | ; , . / |
| BREAK | Pause |

Every key can be changed: see [Changing the controls](#changing-the-controls).

## SHIFT LOCK

Press **SHIFT LOCK** (Machine ▸ SHIFT LOCK, the key in the Controllers window,
or <kbd>Caps Lock</kbd> in Positional mode) to let it up or put it down again.
The status line shows it. The app remembers it between runs.

## Paste and copy

**Paste** types the text on the clipboard into the C1P, a key at a time, at
the speed its keyboard scan takes it, and waits a little after each line for
BASIC to take the line in. **Cancel Paste** stops it. Characters the C1P's
keyboard cannot make are left out.

**Copy Screen Text** puts the characters on the screen (the part the display
area shows) on the clipboard.

# Joysticks and gamepads

The C1P's joysticks are wired into its keyboard: joystick 1 shares its wires
with the keys 1 to 7, joystick 2 with keys on the Q to R row, so a program
reads them the way it reads the keyboard. Each has four directions and a fire
button.

## Gamepads

Gamepads are joysticks: the first one you connect is joystick 1, the second
joystick 2. The D-pad and the left stick move it and **A** (the bottom face
button) fires. Preferences ▸ Input can fix a gamepad to a joystick; the app
remembers it, by the gamepad's name, the next time.

## Changing the controls

Preferences ▸ Input lists every C1P key, both joysticks and BREAK, each with
a key and a gamepad button. Select one and press **Map**, then the key or the
button. A key or button already in use moves to the new job (the old one is
named). **Clear** removes one; **Defaults** puts them all back.

The keys of the C1P's keyboard are used in Positional mode; in Typing mode
your characters go to the C1P whatever the table says, and only the joysticks
and BREAK keep their keys.

<!-- context: controllers -->
# Controllers window

The Controllers window (<kbd>F9</kbd>) is the C1P's keyboard as it looks on
the real machine, and the two joysticks. Click a key to press it; it is held
while the mouse button is. **SHIFT LOCK** goes down at one click and up at the
next, with its lamp lit while it is down. Drag from the middle of a joystick
to move it; click its arrows and its fire button.

Everything held, from any keyboard, gamepad or the mouse, lights up in the
window, so it is also a tester for your keys and gamepads.

**Map** turns the window into the bindings editor: click a part, then press a
key or a gamepad button. **Show bindings** labels each part with what drives
it.

# Machines

Preferences ▸ Machine ▸ **Machine**:

- **Challenger 1P (Series II)**: the Model 600 board, revision D. It has the
  32 x 32 and 64 x 16 screen modes, the Model 630's colour and the 8-bit sound
  output.
- **Challenger 1P (Series I) / Superboard II**: revision B: 32 x 32 only, no
  colour. Its 4-bit sound output on the keyboard port is off unless
  **Series I sound** is on.

Also on the Machine page:

- **Memory**: the 600 board's own 4K or 8K. The FujiNet card adds 24K above
  it, so BASIC sees 31K with 8K. CONFIG needs 8K.
- **1.97 MHz speed-up**: the 6502 at 1.966 MHz instead of 0.983 MHz, as many
  owners modified their C1Ps.
- **BASIC with the garbage-collection fix**: OSI's later BASIC ROM, which
  fixes strings going wrong in long programs.

## The Model 630

The Model 630 board adds colour: each character's place on the screen has
four bits of colour memory, three for red, green and blue and one to invert
the character, and the background is a dim shade of the character's colour.
It also adds a tone generator, which programs use for sound and music. It
works on the Series II only. CONFIG and 5 Card Stud use its colour when it is
there.

## The ROMs

The C1P's ROMs are built in: the SYN600 monitor, Microsoft BASIC (four ROMs,
with the fixed one as a choice) and the character generator. Preferences ▸
Machine lists them with their checksums.

# The FujiNet card

The FujiNet card plugs into the C1P's expansion connector where a Model 610
board would go, and does what the 610 did and more:

- **24K of memory** at $2000 to $7FFF.
- **The floppy controller**, with **drives A to D**. The disks are FujiNet's:
  CONFIG's drive slots 1 to 4 are the four drives, and its list marks them so.
  In OS-65D, `DISK!"SE C"` or `SE C` at the `A*` prompt turns to drive C.
- **FujiNet**: the network, through the card's own registers.

Preferences ▸ Machine has the card's two switches, **Card RAM** and **Card
floppy**, and **FujiNet card** to take it out altogether.

## CONFIG

CONFIG is FujiNet's program for choosing disks. It runs in 24 x 24 or 48 x 12,
in colour with a 630, and remembers which on the card.

- **Hosts** are where disks come from: the SD folder, and servers on the
  network.
- Pick a host, a disk on it and the drive to mount it in, and boot.
- **ESC** boots what is in drive A.

The disks are `.65d` images: OS-65D's layout, up to 80 tracks of 2,304 bytes.

<!-- context: import-sd -->
## Import Disk to SD

**Import Disk to SD…** (<kbd>Ctrl+Shift+I</kbd>) copies disk images into
FujiNet's SD folder, where CONFIG finds them first. It takes `.65d` images, an
osiemu `.os5` image (turned into a `.65d`), and a zip that holds one of them.
**Open SD Folder** shows the folder in your file manager.

## The FujiNet menu

- **Open Web UI** opens FujiNet's settings page in your browser, at
  `http://127.0.0.1:11529/`. Only this computer can reach it.
- **Console Log** shows what FujiNet prints. See
  [The console log](#the-console-log).
- **Restart FujiNet** starts it again.

<!-- context: fujilog -->
## The console log

The FujiNet Console Log window shows FujiNet's own messages as they come,
following the end while you are at the bottom. It is also kept in
`fujinet-console.log` in the app's `fujinet` folder.

## Turning it off

Preferences ▸ FujiNet ▸ **Enable FujiNet** turns the FujiNet off. The card
then reports *link down*, and its drives have no disks.

## An external FujiNet

Preferences ▸ FujiNet ▸ **Use external FujiNet** skips the built-in FujiNet
and dials another FujiNet instance at the address you give, for example
`192.168.1.20:11528`. Leave the field empty for `127.0.0.1:11528`. Set that
instance's `[BOIP]` section to listen there (`enabled=1`, `host`, `port`). The
card dials out, so the other FujiNet can start before or after it. The web UI
and the console log belong to the built-in FujiNet, so they say the FujiNet is
external. The Debugger's FujiNet tab still shows the traffic.

## Behind the scenes

- The card and FujiNet talk over TCP port 11528 on 127.0.0.1 (the BoIP
  port), and the web UI is on port 11529. Nothing from outside can reach
  either.
- FujiNet's settings are `fnconfig.ini` in the app's `fujinet` folder.
- The card's settings (its memory and floppy, and CONFIG's screen layout) are
  kept in the app's settings, as the real card keeps them in its flash.

<!-- context: cassette -->
# The cassette

The C1P's cassette port is a serial port at 300 baud. Here the tape is a file
of the bytes it carries, so BASIC listings are plain text:

- **Cassette ▸ Play Tape…** plays a file into the C1P: a BASIC listing
  (`.bas` or `.txt`) for **LOAD**, or a monitor load file (`.lod`) for the
  monitor's **L**. Line ends become **RETURN**.
- **Record** keeps what the C1P sends (**SAVE** in BASIC) until **Stop**;
  **Save Recording…** writes it to a text file.

To load a listing in BASIC: type `LOAD`, press **RETURN**, then **Play
Tape…**. When the listing has played, press **SPACE** and **RETURN** to give
the keyboard back to BASIC.

# Preferences

Preferences (<kbd>Ctrl+,</kbd>) set up the C1P. The machine settings apply
with a power cycle, which the app does when Preferences closes. The picture,
the volume and the controls apply at once. The settings are one file, shared
by the GNOME and KDE apps.

<!-- only: macos -->

On a Mac this window is called **Settings** (in the app menu), and has a
pane for each of Machine, Display & Audio, Input and
FujiNet.

<!-- end -->

<!-- context: prefs/Machine -->
## Machine settings

- **Machine**: Series II or Series I (see [Machines](#machines)).
- **Memory**: 4K or 8K on the 600 board.
- **1.97 MHz speed-up**, **BASIC with the garbage-collection fix**.
- **Model 630 colour/I/O expander** (Series II), **Series I sound on the
  keyboard port** (Series I).
- **FujiNet card on J1**, **Card RAM (24K)**, **Card floppy (drives A to
  D)**: see [The FujiNet card](#the-fujinet-card).
- **Boot FujiNet at power-on**: answer the monitor's **D/C/W/M ?** with **D**.
  Off, the C1P waits at the question.
- **Built-in ROMs**: the ROMs the C1P runs, with their checksums.

<!-- context: prefs/Display -->
## Display and audio settings

- **Display area**: what part of the screen memory shows (see
  [The picture](#the-picture)).
- **Monochrome**: white, green or amber characters without colour.
- **Shape**: a television's (the C1P's wide characters) or square dots.
- **Smooth**: blend the pixels when the picture is stretched.
- **Volume** and **Sound**.

<!-- context: prefs/Input -->
## Input settings

- **Keys**: Typing or Positional (see
  [Typing and positional keys](#typing-and-positional-keys)).
- The bindings table (see [Changing the controls](#changing-the-controls)).
- **Gamepads**: turn them on or off, and fix one to a joystick.

<!-- context: prefs/FujiNet -->
## FujiNet settings

- **Enable FujiNet**: run the built-in FujiNet.
- **Use external FujiNet**: dial another instance instead.
- **Address**: its `host:port`, or just a port (see
  [An external FujiNet](#an-external-fujinet)).
- **Web UI**: the address of the built-in FujiNet's settings page.

## The settings file

The settings file is `settings.ini` (see [Files and folders](#files-and-folders)).
The keys the app sets:

| Key | Is |
|---|---|
| `machine` | 0 Series II, 1 Series I |
| `ram_kb` | 4 or 8 |
| `cpu_fast` | 1 for 1.97 MHz |
| `basic_fixed` | 1 for the fixed BASIC |
| `has630` | 1 (the default) or 0 |
| `series1_dac` | 1 or 0 |
| `card` | 1 (the default) or 0 |
| `card_ram` | 1 or 0: the card's RAM switch |
| `card_floppy` | 1 or 0: its floppy switch |
| `card_saved` | the card's memory and floppy as CONFIG set them; written by the app |
| `card_prefs` | CONFIG's screen layout; written by the app |
| `boot_fujinet` | 1 or 0 |
| `shift_lock` | 1 down, 0 up |
| `key_mode` | 0 Typing, 1 Positional |
| `display_area` | 0 TV, 1 Superboard III, 2 whole screen memory |
| `phosphor` | 0 white, 1 green, 2 amber |
| `aspect` | 0 a television's shape, 1 square dots |
| `smooth` | 1 or 0 |
| `volume` | 0 to 100 |
| `enable_audio` | 1 or 0 |
| `enable_gamepad` | 1 or 0 |
| `pad_assign` | the gamepads fixed to a joystick; written by the app |
| `bindings` | the keys and buttons changed from the defaults |
| `enable_fujinet` | 1 or 0 |
| `fujinet_external` | 1 or 0 |
| `fujinet_external_addr` | `host:port` |

# Debugger

The Debugger (<kbd>F12</kbd>) stops the C1P and shows what it is doing. It has
twelve tabs; closing it lets the C1P go on as it was. The 6502's registers sit
in a strip under the tabs: A, X, Y, S, the flags in P, and PC. Edit a value
while stopped and press <kbd>Enter</kbd>.

| Button | Does |
|---|---|
| Stop or Run (<kbd>F5</kbd>) | Stops before the next instruction, or runs on |
| Step (<kbd>F7</kbd>) | One instruction |
| Step Over (<kbd>F8</kbd>) | Over a JSR, to the instruction after it |
| Step Out (<kbd>Shift+F8</kbd>) | On until the routine returns (RTS or RTI) |
| Frame | On to the next frame |
| Scanline | On to the next line of the picture |
| Run to Cursor | On to the line selected in the Disassembly |
| Clear Breakpoints | Removes every breakpoint |
| Break at | A symbol name or hex address, then <kbd>Enter</kbd> |
| Symbols | Loads an ld65 label file or map, or a plain list |
| Pop Out | Moves the tab into a window of its own; **Dock** puts it back |
| Help | Opens the topic of the tab that shows |

Beside them, the Debugger says why the C1P stopped: a step, a breakpoint and
its address, or a memory write with what it wrote and what it replaced. Every
stop brings the views back to where the machine is.

The 6502 here is cycle exact, its dummy reads included: an indexed read that
crosses a page reads the wrong page first, and a read-modify-write writes the
old value back before the new one. A read breakpoint sees those reads, as the
hardware would.

<!-- context: debugger/console -->
## Console

Type a command and press <kbd>Enter</kbd>; **help** lists them all. The main
ones:

| Command | Does |
|---|---|
| step, over, out | One instruction, over a JSR, out of a routine |
| frame, scanline | On a frame or a line |
| run, stop, runto | Run, stop, run to an address |
| break, bpr, bpw, bpa | Exec, read, write, access breakpoints |
| delete, enable, disable | Change a breakpoint |
| clear, breaks | Remove all, list them |
| print, regs, set | Expressions and registers |
| mem, poke | Memory in a space: cpu, vram, color, card |
| stack | The stack's top bytes |
| video, screen | The screen and its registers |
| keys, sound, tape | The keyboard, the sound, the cassette |
| card, floppy, pipe | The FujiNet card |
| label, labels | Name an address; load a symbol file |
| disasm | Disassemble |
| trace | Record every instruction |
| watch, unwatch | Watches |
| find | Search memory for bytes or text |
| save | Save memory, the screen or the state |

Expressions take hex (`$D000`), decimal, binary (`%1010`), registers (`a`,
`x`, `y`, `s`, `p`, `pc`, the flags `n v b d i z c`), memory (`[addr]`, a word
`w[addr]`), labels, `vpos`, `hpos`, `frame` and `cycles`, with C's operators.
A breakpoint's condition can also use `value`, `addr` and `old`.

<!-- context: debugger/disassembly -->
## Disassembly

The code around PC, with labels, the bytes, and a red dot for each
breakpoint (grey when it is disabled). Click a dot's place to set or clear
one. The PC's line is highlighted. Undocumented opcodes show with a `*`.

<!-- context: debugger/memory -->
## Memory

Memory as hex and text, in one of four spaces: **CPU** (what the 6502 sees;
reading here has no side effects), **Screen** (the 1K screen memory),
**Colour** (the 630's colour memory) and **Card RAM** (the card's 24K, even
switched off). Each row is labelled with what the address is. **Go To** takes
an address, a label or a range; **Poke** changes bytes; **Find** searches for
hex bytes or text.

<!-- context: debugger/breakpoints -->
## Breakpoints

Every breakpoint: **Exec** (before the instruction runs), **Read**, **Write**
or **Access** (read or write), over an address or a range, with an optional
condition, and how many times each has hit. Add, enable, disable and remove
them here; **Clear Hits** zeroes the counts.

<!-- context: debugger/watches -->
## Watches

Addresses, labels, ranges or expressions you want to keep an eye on, with
their values each time the C1P stops. **Break on Change** puts a write
breakpoint on a watch; **Show in Memory** opens it in the Memory tab.

<!-- context: debugger/card -->
## Card and I/O

The FujiNet card: which of its memory blocks and its floppy are on, its
switches and what CONFIG saved; the floppy's PIA and ACIA, the drive, the
head's track on each drive, the index hole and where the disk is under the
head; the FujiNet pipe's bytes waiting each way and its tick.

Below it, the C1P's own I/O: the keyboard (the row select written to $DF00 and
the 8 x 8 grid of keys held), SHIFT LOCK and BREAK, $D800, and the cassette's
ACIA. The log lists every access to the I/O registers while the Debugger is
open.

<!-- context: debugger/trace -->
## Trace

With **Record** on, every instruction goes into a ring of the last 65,536,
with the registers. **Filter** shows all, only branches and calls, or a range
of addresses.

<!-- context: debugger/history -->
## History

The same ring, read when the C1P stops: what led up to here.

<!-- context: debugger/video -->
## Video

The screen as the C1P makes it. **View** picks:

| View | Shows |
|---|---|
| Display | what the window shows |
| Raster | everything the board scans, the TV's part outlined |
| Beam | the raster as the beam draws it |
| Cells | the screen memory's character codes |
| Colours | the 630's colour memory |
| Charset | the 256 characters |

**Zoom** enlarges it, and the overlays mark the visible area, the cells, the
beam's line, the cells written this frame and the cells that changed. Point
at a cell for its address, character and colour and who wrote it last; click
to pin it. **Break on writes** stops the C1P at the next write to the pinned
cell. On the right: **Cell**, **Registers** ($D800 and the 630's), **Colours**
(the 16 colour values and how many cells use each), **Rows**, **Writes** (the
log of screen writes) and **Timing**.

<!-- context: debugger/sound -->
## Sound

The DAC (on or off, and the value it is set to) and the 630's tone generator
(on or off, its divisor and pitch), and the writes to $DF00, $D800, $F7C0 and
$F7E0 that changed them.

<!-- context: debugger/symbols -->
## Symbols

Every label the Debugger knows: the monitor's and BASIC's, the I/O registers,
the card's registers, and the ones you load or name. **Filter** narrows the
list; double-click one to see it in the Disassembly. **Load Symbols** takes
an ld65 label file (`-Ln`), an ld65 map, or a plain list of `ADDRESS name`
lines; **Clear Symbols** forgets the loaded ones.

<!-- context: debugger/fujinet -->
## FujiNet packets

Every FujiBus packet between the card and FujiNet since the app started, each
way, with its device, command and length; the same exchange repeated back to
back shows once with a count. The card's link and pipe are above.

# Files and folders

The app keeps its settings in one file, and everything else in its data
folder:

<!-- only: linux -->

On Linux, the settings are `~/.config/fujinet-go-osi/settings.ini` and the
data is in `~/.local/share/fujinet-go-osi` (or under `$XDG_CONFIG_HOME` and
`$XDG_DATA_HOME`). The GNOME and KDE apps share them. As a Flatpak, they are
under `~/.var/app/`, in the app's own folder.

<!-- end -->

<!-- only: windows -->

On Windows, the settings are `%APPDATA%\fujinet-go-osi\settings.ini` and the
data is in `%LOCALAPPDATA%\fujinet-go-osi`.

<!-- end -->

<!-- only: macos -->

On a Mac, the settings are `~/.config/fujinet-go-osi/settings.ini` and the
data is in `~/.local/share/fujinet-go-osi`.

<!-- end -->

In the data folder, `fujinet` holds `fnconfig.ini`, the SD folder (`SD`) and
the console log.

# Troubleshooting

- **The C1P sits at D/C/W/M ?**: Boot FujiNet at power-on is off, or the card
  is out. Press **D** to boot, **C** for BASIC.
- **D does nothing**: the card's floppy is switched off, or there is no disk
  in drive A and no FujiNet to ask (link down).
- **link down**: FujiNet is off, not started yet, or the external address is
  wrong. The card tries again every second; check Preferences ▸ FujiNet.
- **Lower-case letters in BASIC give SN ERROR**: SHIFT LOCK is up. Press it.
- **Typed keys go missing**: the C1P only sees keys while its program reads
  the keyboard. A busy program misses them, as the real one does; Paste waits
  at each line, but a slow program may still drop keys.
- **A game doesn't see keys held**: switch to Positional keys.
- **The screen is black and white**: there is no 630 (Preferences ▸ Machine),
  the machine is a Series I, or the program does not turn colour on.
- **A gamepad does nothing**: it may not be on the joystick you expect (see
  [Gamepads](#gamepads)), or its buttons may be given other jobs.
- **No sound**: the audio device could not be opened, Pause is on, or the
  program uses the DAC without turning it on.
- **A port is taken**: another program is using 11528 or 11529. Close the
  other FujiNet, or point the app at it with **Use external FujiNet**.

# About and licences

FujiNet Go OSI is free software under the GNU General Public License, version
3 or later. Copyright © 2026 Thomas Cherryhomes.

- **The 6502, the C1P and the Model 630** are this app's own code. MAME's
  OSI drivers (BSD-3-Clause; Curt Coder, Robbbert, Wilbert Pol) are what the
  machine is modelled on. The 630's colour levels, the DAC's levels, the
  typing table and the joysticks' wiring come from osiemu (BSD-2-Clause,
  Ivo van Poorten).
- **The FujiNet firmware** (GPL-3.0-or-later) runs inside the app, and the
  card's own sources are the firmware's.
- **The C1P's ROMs** (the SYN600 monitor, Microsoft BASIC and the character
  generator) are built in at the maintainer's direction.
- The 6502 was checked against Tom Harte's 6502 tests (MIT) and Klaus
  Dormann's functional test (GPL-3.0).

The parts ported from osiemu carry its licence:

```
BSD 2-Clause License

Copyright (c) 2024, Ivo van Poorten

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

[fujinet.online](https://fujinet.online/) ·
[Report an issue](https://github.com/FujiNetWIFI/fujinet-go-osi-desktop/issues)
