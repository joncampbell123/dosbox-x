# N88-BASIC(86) emulation for PC-98 mode

Notes for the DOSBox-X reimplementation of the PC-98 ROM BASIC
(NEC N-88 BASIC(86) version 2.0, "Copyright (C) 1983 by NEC Corporation /
Microsoft Corp.") and of what DISK BASIC adds to it. The ROM code is not
copied; the emulation is written from these notes and is checked against the
real ROM run inside DOSBox-X.

Reference ROM: `~/emu/pc98a/BIOS.ROM` (96 KB, linear E8000h-FFFFFh, a
PC-9821 BIOS). File offsets 0000h-FFFFh are segment E800h = ROM BASIC.
All addresses below are `E800:xxxx` code offsets or `0060:xxxx` work area
offsets unless a segment is given.

## Status

- Stage 1 (ROM map): done, see the appendices.
- Stage 2 (C++ core): working and compared screen by screen with the real
  ROM (see "Comparison tests" below). Files:
  - `src/ints/pc98_n88basic.h` - work area offsets, types, shared state.
  - `src/ints/pc98_n88basic_num.cpp` - MBF numbers, number <-> text.
  - `src/ints/pc98_n88basic_con.cpp` - console output, function-key line,
    keyboard pump, screen editor (line input).
  - `src/ints/pc98_n88basic.cpp` - cruncher, lister, program store,
    variables/arrays/strings in guest memory, expressions, statements,
    error handling, main loop, timing, entry points.
  - Entry points: `cb_pc98_entry__func` in `src/ints/bios.cpp` (booters
    jumping to E800:0000/0002) and `DBXBASIC.COM` (Z:\BIN, PC-98 only,
    `DBXBASIC [file]` loads an ASCII program and runs it; `SYSTEM` returns
    to DOS).
  - `src/ints/pc98_n88basic_disk.cpp` - the N88 disk file system (DISK
    BASIC) and the DOS backend used by DBXBASIC.
  - `src/ints/pc98_n88basic_snd.cpp` - the sound board ROM's BASIC
    extension (PLAY, VOICE, ON PLAY, STATUS PLAY) and the sound BIOS player
    it drives (see "Sound board extension" and Appendix D).
  - Done: line entry/edit/LIST, all number formats and PRINT rules, PRINT
    USING, variables/arrays/strings, DEF FN/SEG/USR, IF/ELSE, GOTO/GOSUB,
    FOR/NEXT, WHILE/WEND, ON GOTO/GOSUB, ON ERROR/RESUME/ERROR, READ/DATA,
    INPUT/LINE INPUT, INKEY$/INPUT$, LOCATE/COLOR/CONSOLE/WIDTH/CLS/KEY,
    POKE/PEEK/OUT/INP/WAIT/CALL, RENUM/DELETE/AUTO, TRON/TROFF,
    RANDOMIZE/RND, TIME$/DATE$ (read and set), STOP/END/CONT, Ctrl+C/STOP
    break, "How many files" prompt and FCB area, emulated execution time,
    CLEAR with all arguments.
  - Stage 3: graphics through the LIO (SCREEN, PSET/PRESET, LINE, CIRCLE,
    PAINT, VIEW, WINDOW, ROLL, GET@/PUT@, POINT, COLOR=), DISK BASIC
    (ID sector, files count, auto-run line, LOAD/SAVE/MERGE/CHAIN/COMMON,
    BLOAD/BSAVE, KILL/NAME/FILES, sequential and random files, EOF/LOF/LOC/
    DSKF, DSKI$/DSKO$), event traps (ON STOP/KEY/HELP/TIME$ GOSUB), the kanji functions
    of the DISK BASIC module.
  - Sound: BEEP (buzzer) and the PC-9801-26K BASIC extension (PLAY,
    VOICE, ON PLAY, STATUS PLAY), see "Sound board extension".
  - Devices: LPRINT/LLIST/LFILES/LPOS/WIDTH LPRINT through INT 1Ah
    AH=30h, COPY (checks only), MOTOR, MON, COM ON/OFF/STOP, TERM (checks
    only), KINPUT with hex JIS-code entry, MAP.
  - Not yet: the RS-232C device (OPEN "COM:", TERM's terminal mode), the
    hard copy of COPY, FPOS of an open file (see TODO.md).
  - The booter games in the p1-disk set run: molemole, Adventureland,
    gamepack1, anotgen, gaiflame and uruma were compared screen by screen
    with the real ROM (see "Booter games").
- `pc-98 n88 basic rom` (dosbox.conf, [pc98]): path of a 96 KB E8000h-FFFFFh
  ROM BIOS dump (BIOS.ROM). If set, booters that jump to E800:0000/0002 run
  the real N88-BASIC from it instead of the emulation (see the next section).

## Reference: the real ROM BASIC on DOSBox-X

`pc-98 n88 basic rom` in the [pc98] section names a dump of the PC-98 ROM
BIOS (96 KB, E8000h-FFFFFh, as BIOS.ROM of Neko Project II). When code
reaches the E800:0000/0002 entry stub, DOSBox-X checks that the file has
that size and contains "N-88 BASIC", copies its bytes 0-157FFh (ROM BASIC
and the ROM extension segments F320, F520, F758, F990 LIO, FD20 printer) to
E8000h-FD7FFh and jumps to E800:0002. If the file is missing or wrong it
logs why and runs the emulation. DOSBox-X's own BIOS at FD80h and its
callbacks stay; the only DOSBox-X data in E8000h-FD7FFh is the entry stub
and its LIO module header at F990h, which the real ROM replaces. DBXBASIC
always uses the emulation (the ROM BASIC would take over the machine).

With it the real ROM BASIC and the real DISK BASIC modules run the booter
games on DOSBox-X, so DOSBox-X's BIOS services are good enough for the ROM
BASIC, and the emulation can be compared screen by screen against it (the
same build, only the option differs).

### Comparison tests

Scripts in the session scratch directory (not part of the repository):
`bsess.sh` runs a step file (`wait s`, `type text` + Return, `key k`,
`shot name`) against DOSBox-X under Xvfb with xdotool; `cmp.sh` runs it on
the emulation and on the reference build, both entered through a tiny
`ROMBASIC.COM` (`cli; and byte [0:0500h],0BFh; jmp E800:0002`), or by
booting a game disk, and pixel-compares every screenshot (`compare -metric
AE -fuzz 10%`). The reference run only adds `pc-98 n88 basic rom`. The
differences that remain are the blinking cursor, timing (games that
calibrate against TIME$, see "Booter games") and a few ellipse dots.

DISK BASIC functions are tested on a copy of a game disk whose ID sector
has the auto-run line cleared and the files count set, so both builds stop
at the DISK BASIC prompt with that disk's module loaded.

### Behaviour found by the comparisons (beyond Appendix A/B)

- Plain ROM BASIC also asks `How many files(0-15)? ` before the banner. A
  number at the start of the answer counts ("10 print 1" gives 10); above
  15 asks again; anything else (or nothing) gives 2, stored in [0504h].
  (files+1) file control blocks of 128h bytes each are put at 1D00h and the
  program text starts after them ([06A4h] = 1D00h + (files+1)*128h, e.g.
  2078h for 2 files, 29B8h for 10).
- Sign-on: "NEC N-88 BASIC(86) version 2.0", then the copyright line, then
  "nnnnn Bytes free" (FRE(0)+FRE(1)+FRE(3)), then "Ok".
- Line entry keeps every space after the line number in the line (a run
  of 01h-09h); LIST adds one space after the number only when the line does
  not start with a space run.
- REM is stored as 00h, the text "REM" (upper case), then the rest as typed;
  `'` as 00h, `'`, rest. A 00h byte inside a line therefore ends execution
  of the line.
- A program line edit (and NEW) resets DEF SEG to [1404h].
- TRON prints `[n]` when a line is entered sequentially or by a jump (RUN,
  GOTO, GOSUB, IF THEN n), not when RETURN or NEXT continue in a line.
- CONT after a direct-mode STOP: "Can't Continue".
- Break while running prints `^C` at the cursor, CR LF, "Break in n".
- `FRE("")` is a Type mismatch (FRE takes a number).
- NEXT with STEP 0 tests like a positive step (value <= limit); at FOR time
  the body runs unless the value equals the limit.
- The FOR/WHILE scanner treats the token after THEN and after ELSE as a
  statement start, so `IF .. THEN .. ELSE NEXT` closes a FOR.
- PRINT USING: a leading `+` takes a position of the field; singles are
  rounded to 6 significant digits first (`#,###,###` with 1234567 prints
  `1,234,570`); a lone `&` is literal.
- `COLOR 7` with the monochrome mapping gives a reverse attribute, so a
  following CLS turns the whole screen white (same on the real ROM). The
  blanks around the function-key labels use ([47Fh]&E0h)|1, not the clear
  attribute.
- Printer (E800:657E): [153Ah] WIDTH LPRINT starts as 255 (no line
  wrap), [1542h] LPOS. CR sets LPOS to 0, codes below 0Dh leave it, others
  add 1; past the width a CR LF goes out first and LPOS becomes 1.
  `WIDTH LPRINT 0` stores 256. Before "Ok", COPY and MON a CR LF is sent if
  LPOS is not 0 (E800:3DB8), so `LPRINT "a";` in direct mode leaves LPOS 0.
- MON prints "Feature not available" through INT CFh and is not an error
  (ON ERROR does not see it; `MON 1` then gives Syntax error). MOTOR
  toggles [1546h] without an argument. COM ON/OFF/STOP sets all three COM
  trap entries (073Ah, 073Eh, 0742h). COPY takes 1-5 (79C1h with CX=1 is a
  lower bound), 0 or 6 is an illegal function call.
- TERM "spec" (E800:7074): "File already open" while a COM file is open,
  Type mismatch for a number, Missing operand without an argument. The spec
  may start with "COM:" or "COM1:" ("COM2:"/"COM3:" Feature not available,
  other devices Bad file name), then up to 9 option characters (72E2h,
  7310h): parity N/E/O, data bits 8/7, stop bits 1/2/3, X/S/B as N or the
  letter, two of C/L, I/P, a space for the default; anything else is an
  illegal function call. A valid spec starts the terminal mode (not
  emulated: Feature not available).
- MAP(v,n) (E800:47C3): n must be 0-3. n=0/1: CINT((v - window x1/y1) *
  scale), n=2/3: v / scale + window x1/y1, each step in single precision
  (the window [14EEh..] and the scales [1502h], [1506h] are singles);
  without WINDOW CINT(v) or v. The view origin is not added.
- FPOS(n) of a closed file is "File not open"; for a disk file the ROM
  (46DDh) returns the physical sector of the position, for device 3 LPOS.
- KINPUT var$ (E800:96FF): a space if the cursor column is odd, the prompt
  ESC K 2129h 2121h ESC H (full-width "？" and space), then the variable
  (a prompt string is a Syntax error, a numeric variable a Type mismatch,
  both before any input), then INT 97h. INT 97h starts the editor with hex
  JIS-code entry on (474h bit 2) and FAh beeps, so typed characters only
  form JIS codes: 4 hex digits insert a character, other printable keys
  give the error beep (B65Eh) and reset the count, editing keys work only
  with no digits pending, RETURN always ends the input.
- The editor's read-back (INT C1h, F45Ah) keeps the 1-cell ANK rows in
  kanji mode: a row 09h cell is 00h,code and a row 0Ah cell (20h-5Fh) is
  00h,code+80h inside ESC K ... ESC H (KINPUT "0041" gives 1B 4B 00 41 1B
  48). Plain ANK cells (00xxh) are single bytes.
- DELETE (E800:24D4, shared with CHAIN ... DELETE): a, a-b or -b, then only
  the end of the line (`:` and nothing after it is accepted, another
  statement is a Syntax error). The last line must exist ("Undefined line
  number"), the first need not; start > end, nothing or `a-` are illegal
  function calls. DELETE returns to the command level ("Ok") afterwards.

### Execution speed

The interpreter charges each operation with the CPU time the ROM needs for
it and pays it at statement boundaries by running a `STI / LOOP $ / RETF`
stub in the BIOS area (CX = count, at most 60000 per run), so timers and
interrupts (keyboard!) advance as on the real machine. The costs were
measured on the reference build at `cycles=fixed 10000` with loops of the
form `while t$=time$: <X> :n%=n%+1:wend` (iterations per second, minus the
empty loop: 8569/s = 1167 cycles per iteration). Measured costs in cycles:

| Element | cycles | Element | cycles |
|---|---|---|---|
| `a%=1` | 319 | `a=1` / `a#=1` | 457 / 482 |
| `a%=b%+c%` | 644 | `a=b+c` / `a#=b#+c#` | 683 / 767 |
| `a=b*c` / `a=b/c` | 677 / 692 | `a$=b$` / `a$=b$+c$` | 493 / 805 |
| GOSUB + RETURN | 328 | FOR i%=1 TO 1:NEXT | 1126 |
| `a=sin(b)` | 2089 | `a=b^c` | 3523 |
| `if a then a=1` | 760 | `x(1)=1` | 624 |
| `a%=asc(b$)` | 561 | `a=b<c` | 825 |
| `a$=chr$(65)` | 516 | `a=val(c$)` | 822 |
| LOCATE 0,0 | 417 | PRINT "x"; | 679 |
| each further character | 114 | PRINT 1; / 1.5; / 12345; | 780 / 1468 / 1126 |
| a scroll | about 4000 | | |

The cost table (`C_*` in pc98_n88basic.cpp) reproduces these within a few
percent.

## Goals

1. When a booter game jumps to ROM BASIC (E800:0000 / E800:0002), the
   emulation starts instead of the "N88 ROM BASIC NOT IMPLEMENTED" message
   (`src/ints/bios.cpp`, `cb_pc98_entry__func`).
2. A `DBXBASIC.COM` on drive Z: starts the BASIC text interface in PC-98
   mode.
3. Behaviour and in-memory formats follow the ROM closely enough that
   booter games that load programs or data and poke the work area work.

## Design decisions

- DISK BASIC is emulated as well (user decision, 2026-12-03): the emulation
  reads N88-BASIC disks itself and does not run NEC's DISK BASIC module
  that booters load to 1000:0000. A booter that jumps to E800:0002 with
  0:0500h bit 6 set gets the emulated DISK BASIC start-up instead.
- The interpreter is C++ (like the DOS shell): it calls BIOS services and
  machine-language routines (CALL, USR, booter code) through nested CPU
  execution (CALLBACK_RunRealInt / CALLBACK_RunRealFar) and keeps the
  guest-visible state (program text, variables, work area variables that
  programs PEEK/POKE) in guest memory in the ROM's formats.
- Under DOS (`DBXBASIC.COM`) the work area cannot be at 0060h, so the data
  segment is a variable: 0060h for booters, a DOS memory block otherwise.

## Segments and entry points

| Address | What |
|---|---|
| E800:0000 | `jmp 0024`: cold start, clears 0:0500h bit 6, then continues at 002D |
| E800:0002 | `jmp 002D`: entry used by booters (they set 0:0500h bit 6 first) |
| E800:000B | restart: DS=SS=ES=0060h, SP=[06AAh], clear 0:0451h bit 7, `call 107A`, `jmp 023C` |
| E800:002D | sets 0:0500h bit 5, DS=SS=ES=0060h, SP=F000h, initialises |

The ROM BASIC runs with CS=E800h and DS=SS=ES=0060h: its work area starts
at linear 600h.

Start-up (002D-023F), in order:

- If [1594h]=0, port 31h (system port, DIP switches) is copied to 0:05C0h.
- INT 1Eh vector (0:0078h) = E800:000A.
- Work area 06A0h-0767h and 1400h-15B1h cleared.
- [1400h] = 1000h if 0:0500h bit 6 is set (DISK BASIC loaded at
  1000:0000), else 0. [1410h] = 1600h with DISK BASIC, 1000h without
  (segment of the program area).
- Memory switch byte at A3FE:000Ah (`21D1h` reads memory switch bytes
  through segment A3F0h) combined with 0:0501h decide [1429h].
- Memory size: 0:0501h bits 0-2 = n, [1402h] = [1404h] = (n+1) * 2000h
  (paragraphs, so the end of RAM as a segment).
- [06A2h], [06ACh] = F9FEh, [06AAh] = stack top = [06ACh]-200h,
  [06A8h] = [06AAh]-400h, [1406h] = 0202h, [1408h] = [15AEh] = 1B00h,
  [06A4h] = 1D00h, [1580h]/[1582h]/[06B2h] from the free paragraphs.
- Code E800:0AB4-0E10 is copied to 0060:0AB4 (RAM copies of routines/tables).
- Text VRAM test at A000:0001; [157Eh]=1 if it does not hold the value.
- `0E12h`: interrupt set-up (below), then 052Ch, optional hook
  `call far [15B6h]` when [15B4h] is set.
- Prints the copyright (0DD7h), the version line, " Bytes free".
- With DISK BASIC: INT C6h DI=34h (if 1200:0002 is FFFFh), INT C6h DI=2Eh
  (unless 0:05C0h bit 1), "How many files" / start-up decisions (details
  in the disk section, under analysis).

## Interrupts set up by ROM BASIC

`0E12h`:

- INT 80h-FFh -> E800:11C0 (IRET).
- INT C4h -> E800:118C: `shl di,1; call cs:[1275h+di]` - services of ROM
  BASIC for extension modules, DI = function number.
- INT C5h -> E800:1169 (event check, calls the event dispatcher 14AEh).
- INT C6h -> E800:115F: error 21h ("Feature not available"?) when no
  DISK BASIC replaces it.
- 0:05FEh = 0060h (ROM BASIC data segment).
- Extension modules: `119Fh` reads a header at seg:0000: byte count, a
  second word, then count x {word interrupt number, word offset}; each
  vector is set to seg:offset. Called for F320h, F520h, F758h, F990h,
  FD20h (ROM extensions), and with DISK BASIC for 1000h, 1200h, 1400h.

## Tokens

Keyword table: 26 words at E800:68EA (one per first letter) pointing to
entries {length, keyword without its first letter, token, flags}; the
groups run up to the next letter's pointer. Operator table at 6DC1:
{1, char, token, 0}.

- Statements and keywords: 80h-EEh.
- Operators: F0h `>`, F1h `=`, F2h `<`, F3h `+`, F4h `-`, F5h `*`,
  F6h `/`, F7h `^`, F8h AND, F9h OR, FAh XOR, FBh EQV, FCh IMP, FDh MOD,
  FEh `\`. `?` is crunched to C0h (PRINT), `L?` to ADh (LPRINT),
  `GO TO` to A3h.
- Functions: FFh followed by 00h-4Fh. FFh 80h-86h are the statement forms
  of DATE$, MID$, POINT, PEN, TIME$, VIEW, WINDOW (handlers at 188Ch).
- Flags byte: 80h normal, 90h takes a line number (GOTO, GOSUB, RUN, LIST,
  ...), D0h ELSE, A0h DATA, 00h for functions returning strings/USR/FN.

Full table: see the generated list in the scratch analysis (to be copied
here when stage 1 is done).

## Statement execution

- Line in memory: word link, word line number, tokens, 00h.
- Loop at 1324h-1460h. [06ECh] = current line pointer, [06E4h] = current
  line number (FFFFh in direct mode), [06EAh] = text pointer, [06AAh] =
  stack top used to reset SP before each statement.
- Bytes 01h-0Ah between statements are skipped.
- `*` followed by A-Z starts a label (`*LABEL`), skipped when executed.
- Handler table: `cs:[178Eh + (token-80h)*2]`. 3C87h = Syntax error,
  1789h = GP-IB statements (CMD, ISET, IRESET, POLL, RBYTE, WBYTE, SRQ).
- A letter starts an implied LET (753Eh).
- Before each statement the event hooks `call far [15BAh]` ([15B4h]) and
  `call far [159Ch]` ([1593h]) run.
- Error dispatcher: 3AC5h with AL = error code.

## DISK BASIC

Booters with N88-BASIC disks (molemole) load NEC's DISK BASIC module from
the disk to 1000:0000 (24 KB from cylinder 1 on), set 0:0500h bit 6 and
0060:0505h = 1, and RETF to E800:0002. Module headers:

- 1000:0000: INT B0h -> 000Ch, INT B4h -> 0B3Bh.
- 1200:0000: INT C6h -> 0070h, INT C7h -> 0EF8h.
- 1400:0000: INT D0h -> 0008h.

ROM BASIC calls INT C6h with DI = function number (55 call sites).

What the emulated DISK BASIC start-up has to do (Appendix C, section 1):

- Read the "ID sector" of the boot drive (0:0584h): 2HD cylinder 35 head 0
  sector 23; 2D/2DD cylinder 18 sector 13 (head 1 if double-sided).
  Byte 1 = number of files (0-15), FFh = ask "How many files(0-15)?".
- If port 31h bit 1 is set (copied to 0:05C0h), bytes 2-255 of the ID
  sector (trailing spaces/NULs trimmed) are executed as a typed command,
  e.g. molemole `run"ﾓｰﾙ･ﾓｰ.ﾙ"`, Adventureland `run"M98"`, gamepack1
  `RUN "menu"`; otherwise BASIC starts in terminal mode.
- Keep 1000:0000-5FFFh (the module area) out of BASIC's memory, as the
  real start-up does ([1410h] = 1600h).

N88 file system (Appendix C, section 4): a cluster is one track (26
sectors), cluster n = cylinder n/2, head n%2. Directory at cylinder 35
head 0, 16-byte entries (name 6, extension 3, attribute, start cluster;
00h deleted, FFh end). FAT: three copies in sectors 24-26, one byte per
cluster (next cluster, C0h+n = last cluster with n sectors, FEh reserved,
FFh free). Attributes: 80h tokenised program, 01h BSAVE file, 20h
protected (SAVE ,P), 10h write protected, 40h verify. A tokenised program
file is the program text as in memory; BSAVE files start with word start
and word end offsets.

Games in the p1-disk set that boot into DISK BASIC: molemole,
Adventureland (same module), gamepack1, uruma, anotgen, gaiflame (four
module versions).

### DISK BASIC as implemented

- Entry: `PC98_N88BASIC_StartFromBooter` sees 0:0500h bit 6 and runs DISK
  BASIC; NEC's module at 1000:0000 is never executed (its memory stays
  reserved: VSEG = 1600h, [1400h] = 1000h).
- Start-up order: "Disk version", the ID sector is read, then the files
  prompt (only when byte 1 > 15), banner, copyright, bytes free, then the
  auto-run line (bytes 2-255 trimmed of trailing 20h/00h) is executed as a
  direct command when port 31h bit 1 is set (DOSBox-X reads 63h).
- The program text starts where the module would put it: 1D00h + the
  drive parameter templates + drives * (14h + FAT buffer: 100h FDD, 600h
  HDD) + 18h * (runs of drives of the same type) + (files + 1) * (28h +
  100h). The older module (header word 0000h at 1200:0002, molemole,
  Adventureland) copies all six templates (90h). The newer one (FFFFh:
  gamepack1, anotgen, uruma) copies only those for the drive types
  present (60h for a 1 MB and a 640 KB unit). DOSBox-X reports a 1 MB and
  a 640 KB unit (0:055Ch = 0011h) for one 2HD image, so there are two runs
  of drive types. The unit counts and the number of drives are stored at
  0060:0500-0503 as the module does; the table pointers 0506h-050Eh are
  not (the tables themselves are not built).
- Drives as the module numbers them (INT B4h, Appendix C 1.4): older
  module: from 0:055Ch the 1 MB FDD units (DA 90h+unit), then the 640 KB
  units (50h+unit), then HDDs (80h+unit); with bit 1 of 0060:0505 only the
  640 KB units. Newer module: dual-mode drives, the 640 KB units are DA
  70h+unit on this machine (see 1.4). Drive n is entry n-1, so with one
  2HD image drive 2 is the 640 KB unit. The ID sector is read from the
  boot drive (0:0584h).
- Mount, before each use of a drive (both modules): sense (INT 1Bh AH=04h,
  10 tries, then "Disk offline"), read the ID sector, read the first FAT
  copy that can be read (none: "Bad allocation table"), and the FAT entry
  of the directory track's cluster must be FEh, otherwise "Bad allocation
  table". DOSBox-X serves the 640 KB unit from the 2HD image, so a 2:
  access with one disk reads cylinder 40 of it as a 2DD directory track
  and fails with "Bad allocation table" (as anotgen without its second
  disk does on the real ROM). Geometries: 2HD (90h) 77 cylinders x 26,
  2D (50h) 40 x 16 with 8-sector clusters and the directory at C18 H1,
  2DD (70h) 80 x 16 with one track per cluster, directory C40 H0, ID R13,
  FAT R14-16. Sectors are read
  and written with INT 1Bh AH=56h/55h (256-byte sectors, 4 tries with a
  recalibrate). Errors: write protected 70h -> "Disk write protected",
  6xh -> "Disk offline", others "Disk I/O error".
- Geometry: 2HD 26 sectors per track, one track per cluster, directory
  C35 H0 R1-22, ID sector R23, FAT copies R24-26. 2DD 16 sectors per
  track, 8 sectors per cluster, directory C18 H1 R1-12, ID R13, FAT R14-16.
- File names: `[d:]name[.ext]`, 6+3 characters; without a dot characters
  7-9 are the extension. Names are compared as stored (case-sensitive).
- Protected programs (attribute 20h): every byte is rotated right by one
  bit on disk. Loading checks the line chain; a file may end with a stray
  word instead of 0000h (anotgen "tit1"), so the program ends at the first
  record that is not a whole line.
- BLOAD: the length is end - start of the header in 16 bits, 0 meaning
  64 KB, and never more than the file holds (gaiflame "AK.BIN" has start
  = end = 0). The data is written linearly from DEF SEG:offset and may run
  past the end of the segment (anotgen loads 20294-byte maps into an array
  near the top of a segment).
- DBXBASIC (from DOS) keeps programs as DOS files: tokenised programs with
  an FFh (FEh protected) prefix byte, BSAVE files with an FDh header.
- LOAD, RUN "f", CHAIN and BLOAD share a ROM routine (E800:8CEC-8D2F)
  that sets the current line [06E4] to FFFFh once the arguments are read.
  Their file errors, and any error later in the same line (even ERROR 5
  after a successful BLOAD), are reported without "in <line>" and ERL is
  65535; ON ERROR GOTO still catches them and RESUME NEXT continues. SAVE,
  MERGE, BSAVE, OPEN, KILL, NAME, FILES and DSKO$ keep the line number.
- FILES [drive] / LFILES (E800:6F10, 6F08): drive 1 if left out, 0 is an
  illegal function call. Each entry is exactly 16 characters: the 6 name
  characters, a mark in place of the dot (attribute bit 0 `*`, else bit 7
  `.`, else a space), the 3 extension characters, a space, the clusters
  used (sectors / sectors per cluster rounded up, at least 1, halved
  divisor for template type 9000h) and blanks. An entry that does not fit
  in the width (screen columns or WIDTH LPRINT) starts a new line; a CR LF
  ends the list if the column is not 0. There is no free space line.
- CHAIN [MERGE] "f"[,line][,ALL][,DELETE range] (E800:985E): parts are
  left out, not left empty (`"f",,ALL` and `"f",100,,DELETE` are syntax
  errors, `"f",` is Missing operand). DELETE is accepted without MERGE too,
  and the range is deleted before the file is read. CHAIN MERGE adds the
  lines of an ASCII file to the program; without ALL the variables are
  cleared; it starts at the line or at the first line.
- Random files: the record buffer starts zero filled. A FIELD variable's
  descriptor points into the buffer in the ROM, so LSET/RSET and the MID$
  statement change the buffer, GET and DSKI$ change the variable, and a
  plain assignment (LET, INPUT ...) detaches it; PUT writes the buffer as it
  is. The emulation keeps variables and buffer apart and treats a field
  variable as attached while it holds exactly the buffer's bytes.
- DSKI$(drive,surface,track,sector) and DSKO$ drive,surface,track,sector
  (module INT C6h DI=2Bh/2Ch, see Appendix C): the sector goes through the
  256-byte buffer of file number 0, which FIELD #0 can map (also in ROM
  BASIC, where DSKI$/DSKO$ themselves give "Feature not available").
  DSKI$ returns the first 255 bytes. Order of the checks: drive (0 or above
  the number of drives: "Bad drive number", then the drive is mounted),
  surface and sector must be 0-255 ("Illegal function call"), then track >
  76 (2D: 39), sector 0 or > 26 (2D: 16) or surface > 1 give "Bad
  track/sector". DSKO$ without all four arguments or with parentheses is a
  Syntax error. Track 0 surface 0 of a 2HD disk is read as FM 128-byte
  sectors (N=0, two sectors for the 256 bytes), as the module does;
  DOSBox-X's INT 1Bh fails that on the test images, also with the real
  ROM ("Disk I/O error"). The module accepts DSKI$(drive,track,sector)
  without the surface for a drive whose sense status says one-sided; the
  emulated drives are always two-sided.

### Graphics

Statements fill the LIO parameter block at DS:150Ah and call INT A0h-AFh
with DS = ES = BASIC's DS and BX = 150Ah; a non-zero AH is raised as a BASIC
error. The vectors come from the F990:0000 module header. The emulation runs
on DOSBox-X's own LIO (src/ints/pc98_lio.cpp), the reference on the ROM's,
which found these LIO differences (fixed):

- GSCREEN with display FFh must keep the current plane/display settings
  (DOSBox-X sent CH=F0h, so a bare `SCREEN 3` hid the graphics).
- GROLL (INT AEh) was missing: scrolls the whole page, dy > 0 moves the
  picture up, dx in bytes rounded toward zero (the cleared width for
  dx < 0 is rounded up), fill with the background colour when the clear
  flag is set.
- GCIRCLE arcs: start/end angles are tested per dot (the octant flags drew
  too much) and F with arcs fills the sector.
- GVIEW draws the border one dot outside the view, (x1-1,y1-1)-(x2+1,y2+1),
  clipped to the screen, not to the new view.
- GDC drawing (vga_pc98_gdc_draw.cpp): with the IM bit of the slave GDC set
  (5 MHz mode) the drawing pitch is halved.

Still different: GCIRCLE dots. The ROM (F990:08C8, drawing from 0D4Ah)
splits the ellipse into quadrant arcs and steps a midpoint algorithm on
8-byte values (helpers F990:3508 add, 351F multiply, 355F/3584 shift,
35AA subtract); DOSBox-X uses a scaled Bresenham circle, so a few
symmetric dots per circle are one pixel off (e.g. 8 points of
`CIRCLE (320,200),r`, also with WINDOW).

### Event traps

Trap table at 0702h, 4 bytes per entry {state, pending, line pointer}:
STOP 0702h, KEY(1-10) 0706h+4n, HELP 072Eh, TIME$ 0732h, PEN 0736h, COM
073Ah. States 80h OFF, 40h ON, 20h STOP, bit 0 = handler running. Event
bits in 044Ah: 8000h STOP, 4000h HELP, 1000h TIME$, 0200h >> k for F-keys.
Traps are polled at each statement boundary; a trap GOSUB frame remembers
the entry and RETURN clears bit 0. With ON STOP GOSUB active the STOP key
does not break.

### Kanji strings

Strings hold kanji as JIS pairs between ESC K and ESC H. Three ROM/module
routines see them differently:

- The string scanner of the interpreter (E800:2210): outside kanji mode a
  string constant ends at 00h or 22h; after ESC K the bytes are taken in
  pairs up to and including the pair ESC H, and no pair ends the string
  (kanji bytes may be 22h, anotgen "an4" line 2500; kanji-mode pairs 00h xx
  are one-byte characters, gamepack1 "menu" line 1430). It gives up after
  256 bytes.
- Console output (INT C2h, E800:F322): each output call (each PRINT item)
  starts outside kanji mode. ESC K switches to kanji mode; there every pair
  starting with ESC (ESC H or anything else) ends kanji mode, both bytes
  consumed. Any other ESC becomes the control code 1Bh, which INT 89h does
  not handle, so it is ignored (shown as a glyph when control processing is
  off). uruma prints `CHR$(27)+"K"+KMID$(L$,I,1)+CHR$(27)` per character.
- The kanji functions of the DISK BASIC module (1200:015A builds a map):
  outside kanji mode every byte is a character of class 0 and ESC K (not
  the last byte) a character of class 3; in kanji mode ESC H is a character
  of class 4, a pair with first byte 00h class 2, any other pair class 1;
  a single byte left in kanji mode is not a character.
  - KNJ$(h$): 4 hex digits (more are ignored) -> the two bytes, high
    first, no ESC K/ESC H. Allowed 20h-FFh, 1B4Bh, 1B48h, 2121h-73FFh.
  - JIS$(s$): the first two bytes in hex (Illegal function call if shorter).
  - KLEN(s$[,f]): f = 0 all characters, 1 class 0, 2 classes 1+2, 3 class
    1, 4 class 2, 5 classes 3+4.
  - KTYPE(s$,n): the class of character n (1-255, at most KLEN).
  - KMID$(s$,m[,n]): the bytes of characters m .. m+n-1 (m, n 1-255).
  - KEXT$(s$,f): f = 0 the class 0 bytes, f = 1 the class 1/2 pairs.
  - KINSTR([n,]s$,t$): t$ loses a leading ESC K and a trailing ESC H; a
    match starts at a character of the same class as t$'s first character
    and compares the bytes.
  - AKCNV$(s$): class 0 bytes go through a 256-entry table inside
    ESC K .. ESC H, except 0Ah, 0Dh and 1Bh, which close kanji mode and
    are kept; pairs are kept; ESC K/ESC H are dropped; the result has at
    most 255 bytes (error 15).
  - KACNV$(s$): pairs are looked up in the same table (first match, not
    found -> Illegal function call), class 0 bytes kept, no ESC K/ESC H.
  - AKCNV$/KACNV$ with a single byte left in kanji mode: Illegal function
    call.
  These were compared with the modules of Adventureland (v2.0) and anotgen
  (v3.0) and agree.

### CLEAR

`CLEAR [dummy][,[top][,[stack][,arrays]]]` (238Fh): the first argument is
ignored. top = memory top segment (<= physical top, >= VSEG + C0h); VSEG
then keeps 80h + min((top - VSEG - 80h) / 2, F7Fh) paragraphs. stack =
control stack size (the CPU stack and the text limit move down with it; the
text must still fit). arrays = array area in paragraphs (>= 20h; VSEG keeps
at least A0h and at most FFFh paragraphs). The VSEG end is size * 16 - 1
after CLEAR (one less than at start-up). Games keep code and data above the
top: anotgen `CLEAR ,&H7FFF` (map tiles at 8000:0000), gaiflame `CLEAR
,&H1E00` (machine code at 1E00:0000), uruma `CLEAR ,&H7F00,512,32`
(flags at 7FFF:0000).

### EDIT

ROM E800:2ACE, with the DISK BASIC module's INT C7h for the ROLL keys. Compared with the real
ROM (ROM BASIC and DISK BASIC): the argument forms, the screen, ROLL paging past both ends,
CLR, RUN.

- Protected program: Illegal function call. Argument: a line number, `.`, a label (Undefined
  label first), or none (= line 0). Other numbers (`1.5`, 65530, which is not crunched as a
  line number) and `-` give Illegal function call, `&H..` and anything else Syntax error.
  After the argument only the end of the statement (`:` or end of line) is allowed, else
  Illegal function call.
- Then the screen is cleared (CLS through INT 89h) **before** the line is looked up, so
  `EDIT 15` with no line 15 leaves a clear screen with "Undefined line number".
- [157A] = [157C] = the line number. The line is listed at column 0 of the row below the window
  top (the top row itself if the window has one row) and the cursor goes to its start. The
  rest of the statement line is not executed and there is no "Ok" (jump to the direct-mode
  input at 2C1); in a program, EDIT ends the program the same way.
- With the DISK BASIC module present, EDIT mode starts: [448] bit 0800h. It ends with CLR
  (which clears the screen as always), RUN (2931) or a restart. In ROM BASIC the ROLL keys
  keep scrolling normally.
- EDIT mode keys: CLR, ROLL UP and ROLL DOWN end the line input with an event ([44C] 2000h /
  8000h / 4000h; the ROLL keys do not scroll themselves). The event handler at 151A (when
  [449] bit 3) clears the bits; CLR leaves EDIT mode, a ROLL key calls INT C7h. Then back
  to the input without "Ok".
- INT C7h first collects the line numbers on the screen: every row from the window top to
  the bottom that starts a logical line (rows that continue the previous one are skipped)
  and has an ANK digit 1-9 in column 0; the number is read from the digits, skipping
  spaces, up to the first other character or a 16-bit overflow.
  - ROLL UP: from the last number backwards, the first one that is an existing line gives
    the line after it; if none matches, the first line with a larger number than [157A]. No such line: [157A] = FFFFh and the window scrolls up one row (INT 8Bh).
    Else [157A] = that line. The last row that is not all blanks (word 0020h) is found from
    the bottom up; the new line goes to the next row (one more if that row continues). If
    its rows (characters without LFs / columns + 1 + LFs) do not fit, INT 8Bh scrolls the
    difference and the line goes where INT 8Bh leaves the cursor.
  - ROLL DOWN: from the first number forward, the first existing line gives the line before
    it (fallback: the last line with a smaller number than [157A]). None: [157A] = 0 and the window scrolls down one row. Else
    [157A] = that line, INT 8Bh scrolls down by its row count and it is listed at the top.
  - The listing ends with CR, the cursor goes back to the start of the new line.
- INT 8Bh (C4E8), AL rows, AH bit 0 = down: down homes the cursor. Up: with AL above the
  window height the cursor goes to the window top, else to column 0 below the logical line
  of the last row with text at or above row (bottom - AL); a blank or [482] counts as empty
  unless the attribute has bit 10h. If that is the bottom row the window scrolls once more
  and the cursor stays on it. The plain ROLL UP key (C23D) does the same with one row.
- Found on the way: a label after the line number and its space (`40 *b`) was not crunched
  as a label by the emulation; it now is (the ROM's label search skips spaces).

### HELP key (error line display)

ROM 1628 -> 3BDD. Compared with the real ROM (syntax errors in program and direct lines,
subscript errors, a long wrapped line, STOP, Break, ON HELP GOSUB with HELP ON/STOP/OFF, the
DISK BASIC EDIT mode afterwards).

- The direct-mode input (0438) sets [1428] = 2 and forces the HELP state in [44E] to ON for
  the time of the input, so the HELP key is always an event there (elsewhere HELP OFF stores
  the key code 01h instead, and HELP ON/STOP gives ON HELP GOSUB). The event ends the input
  like RETURN (cursor to the row after the logical line; the line is not used) and the
  handler sees [1428] = 2.
- Every typed line, a program line too, is crunched into the input buffer [1408] (line
  number FFFFh; a program line's number becomes a constant in the text) and sets
  [0762] = [0764] = [1408] (0338). An error sets [0762] = the current line ([06EC]) and
  [0764] = [06E8], the start of the last token read; Break and STOP do the same (176C). For
  a Break that is the statement about to run, for STOP the end of the line; for a
  subscript error the (last) subscript.
- 3BDD: protected program -> Illegal function call. New line if the cursor is not at
  column 0. If the line's link word is 0 nothing is shown. Else the line is listed (no line
  number for FFFFh) with CR LF; the cursor goes to the first row of the listed line, at the
  column of [0764] (column 0 when [0764] = [0762]), moving down a row per screen width. With
  the DISK BASIC module EDIT mode starts with [157A] = [157C] = its line number. Then
  [0762] = [0764] = [1408] again, and back to the input without "Ok". So a second HELP
  shows the last typed line, cursor at column 0.
- The emulation records the last token from its peek/getb helpers and the start of the
  last subscript for subscript errors; other errors may point a token off from the ROM.
- Testing needs the HELP key: with a US host layout DOSBox-X maps End to HELP only with
  "pc-98 force ibm keyboard layout=false" (which also moves the symbol keys); the tests
  used a mapper file binding key_help to End instead.

### Booter games

All compared with the real ROM through `pc-98 n88 basic rom`:

- molemole, Adventureland: identical.
- gamepack1: the menu identical; the selected games load.
- anotgen (and gaiflame, same loader and module): the boot sector loads a
  second stage that probes a hard disk through INT B1h/1Bh for every bit
  in DISK_EQUIP (0:055Ch) bits 8-11 before jumping to E800:0002. DOSBox-X's
  BOOT set those bits for floppies, so the probe never ended ("loading
  loop"); it now sets only the 1 MB and 640 KB floppy bits. The disk is a
  VFD image whose track 0 has 128-byte sectors and the rest 256-byte
  sectors; the VFD geometry probe now uses track 1 and falls back to the
  sector table when the geometry is not in the list. anotgen also needed
  VARPTR(x,1) (segment), GET/PUT with the @ left out, TIME$= / DATE$=,
  CALL with a simple variable followed by arguments (`CALL SYS(WK(MP))`)
  and the kanji rules above. Its title, map and story text are identical.
- anotgen measures the speed with `TIME$="00:00:00"` and a loop until the
  clock reads 00:00:01. DOSBox-X's calendar keeps the host's sub-second
  phase, so the count covers a random part of a second on either build and
  the text speed varies from run to run.
- gaiflame: the BASIC part only BLOADs a C program and CALLs it; identical.
- uruma: identical (needed CLEAR with arguments and the kanji rules).
- The real DISK BASIC banner comes from the module: the anotgen/gaiflame
  module prints "version 3.0" and 599716 bytes free where the emulation
  prints "version 2.0" and 616100 (the v2.0 module's layout).

### Sound board extension (PLAY, VOICE, ON PLAY)

ROM BASIC itself only has BEEP. PLAY and VOICE come from the BASIC
extension in the PC-9801-26K sound board ROM (CC00:0000, with the sound BIOS
INT D2h at CEE0:0008); Appendix D describes it. The emulation reimplements
both natively in `pc98_n88basic_snd.cpp`:

- Installed when memory switch 4 bit 3 is set (`pc-98 sound bios=true`).
  ROM BASIC's option-ROM scan runs only without an auto-run line. With an
  auto-run line the newer DISK BASIC modules (FFFFh at 1200:0002, e.g.
  gamepack1 1000:1F00, anotgen, uruma) do their own scan first; the older
  module (molemole, Adventureland) does not, so PLAY is a Syntax error
  there, as on the real machine. The 6B0h-byte work area moves the program
  text up as the real init does (FRE(0) matches).
- The player is the sound BIOS: per-channel byte-code queues, 192 ticks per
  whole note from OPN timer A (tempo divider as the BIOS computes it), the
  software LFO on timer B (8.35 ms), and the same register writes at ports
  188h/18Ah. The timers are PIC events derived from the timer registers;
  the chip's own timer IRQ enable bits are kept off.
- Voices and the F-number/SSG period tables are read from SOUND.ROM when it
  is mapped at CC000h (`pc-98 load sound bios rom file`), else computed
  tables and a single built-in substitute voice are used.
- Statements: PLAY ALLOC, PLAY [#k,] strings (MML with all commands and the
  ROM's quirks), PLAY ON/OFF/STOP, ON PLAY(n,m) GOSUB, VOICE n,A% / COPY /
  LFO / REG / INIT, and the function STATUS PLAY(n). Errors 132-134, the
  error hook (stop + re-init on any error), CLEAR/END/RUN/STOP/CONT
  interaction, the STOP-key pause.
- Compared with the real ROM through OPN register logs: the register
  writes are identical, including their timing (ms), apart from the order
  of timer A and timer B work in the same few milliseconds (the real BIOS
  spends CPU time between its timer restarts) and the resulting one-step
  LFO phase offsets. Screens identical in the PLAY/VOICE/ON PLAY/error/
  break tests; uruma and anotgen play their music the same way.
- Behaviour found by these comparisons (details in Appendix D, section 8):
  every stop on an error path or PLAY ALLOC re-initialises the chip; the
  IRQ exit sends key-offs but no TL writes; VOICE n,A% reloads the FM
  channels in the order 0,1,1; STATUS PLAY(n) is the reachable form of
  PLAY(n); a break during PLAY's wait ends silently with no CONT; the
  extension's own errors go to ON ERROR in direct mode as well.

## Detailed analysis

The appendices are the full write-ups of the ROM analysis (read from the
disassembly; "(inferred)" / [I] marks what was not traced to the end, and
nothing in them was checked on hardware yet). Helper files they mention
under `n88/` (listings, decoders, scans) live in the session scratch
directory and are not kept.

## Appendix A: Interpreter core

Source: BIOS.ROM file offsets 0000-FFFF = E800:0000-FFFF. All code addresses below are
E800:xxxx offsets; all work-area addresses are DS=SS=0060h offsets (linear = 600h + off).
"(inferred)" = read from code structure but not traced to the end / not run.
Everything else was read directly from the disassembly.

Important general observation: this is NOT translated 8080 GW-BASIC code. It is a native
8086 interpreter with its own design: relative line links, pre-parsed variable names in
the text, keywords that must be delimited, REM stored as 00h, a FOR that jumps to its NEXT,
variables/strings in a separate segment, arrays in paragraph-allocated segments.

---------------------------------------------------------------------------------------
#### 1. Memory model

##### 1.1 Segments

| Area | Segment | Range | Notes |
|---|---|---|---|
| Work area | 0060 | 0000-1CFF | DS=SS=ES=0060 normally |
| Line-input buffer | 0060 | [1406]=0202h | raw typed line (screen editor writes here), also used as scratch print buffer |
| KBUF (crunch output) | 0060 | [1408]=1B00h | crunched direct-mode line, 1B00-1BFF; 1C00-1CFF = upper-cased copy used by the cruncher |
| Program text | 0060 | [06A4]=1D00h .. [06A6] | word 0000 at [06A6] terminates; limit [06A8] |
| CPU stack | 0060 | [06A8]..[06AA] | SP reset to [06AA] at every statement; 400h bytes |
| Control stack (FOR/GOSUB/WHILE + expression operands) | 0060 | [06AA]..[06AC] | grows down from [06AC]-2 (sentinel word 0000 there); pointer [06E6]; default 200h bytes |
| Top of BASIC DS | 0060 | [06AC]=F9FEh | |
| Disk BASIC module | [1400]=1000h | 1000:0000-5FFF | only when 0000:0500 bit 6 (disk BASIC) is set; [1400]=0 otherwise |
| Variable + string segment "VSEG" | [1410] | 1000h (no disk) / 1600h (disk BASIC) | header, labels, simple variables, FN defs, array descriptors, string heap, temp strings |
| Array data area | [06A2] .. [1404] | paragraph allocated | each array's data gets its own segment, next free = [06D0] |
| Memory top | [1404] | default = [1402] | settable by CLEAR arg 1 |
| Physical memory top | [1402] | (([0000:0501]&7)+1)*2000h | paragraphs |
| Text VRAM | [1412]=A000h | | ES for screen services |

Startup (002D-023F) split: [06A2] = [1410] + min(([1402]-[1410])/2, 0FFFh), i.e. half of the
memory above VSEG (max 64 KB) is the variable/string segment, the rest is array space.

##### 1.2 VSEG ([1410]) layout

```
0000 w  base of region A (labels)            = [06AE] = 0100h after CLEAR
0002 w  base of region B (simple vars, FN)
0004 w  base of region C (array descriptors)
0006..003A  27 words: region A per-letter offset table (relative to [0000]):
            letter L (A=1..Z=26) occupies [ [0004+2L], [0006+2L] )
003C..006E  26 words: region B list heads for letters A..Z (relative to [0002], 0 = empty)
0070 w  size of region B (end offset relative to [0002])
0072..00A6  27 words: region C per-letter offset table (relative to [0004]):
            letter L occupies [ [0070+2L], [0072+2L] );  [00A6] = total size of region C
00A8..00FF  unused (inferred)
0100 .. [06B0]   regions A, B, C contiguous, grow upward; [06B0] = first free byte
[06B0] .. [06B4] free
[06B4] .. [06B2] string heap (allocated downward from [06B2])
[1580] .. [1582] 2 KB per-statement temporary string area ([1580]=[06B2]); alloc ptr [1584]
```
Initialisation (A1A0): words 0,2,4 = [06AE] (=100h), words 0006-00A7 = 0, [06B0]=[06AE],
[06D0]=[06A2].

Inserting an entry moves everything above it up (A201 opens a gap, may call the string
garbage collector 790C first; Out of memory if [06B0] would reach [06B4]) and then adjusts
the base words/letter tables.

##### 1.3 Work-area variables (segment 0060)

| Off | Size | Meaning |
|---|---|---|
| 0202 | ~ | line input buffer (= [1406]) |
| 0378 | 10x18 | per-KEY trap aux records (byte 80h init); 224F maps trap entry 0706+4n -> 0378+18n (inferred: function-key related) |
| 042C-0452 | | console/screen state (other agent). [0438]=cursor column (used to decide CR/LF before messages); [042E]=screen width; [044A] = pending event bit mask (bit15 STOP, bit14 HELP, bit13 pause?, bit12 TIME$, bit11 ?, bit10 ?, bits9-0 KEY 1-10); [0449],[044B],[044E],[0452] flags |
| 06A2 | w | segment boundary VSEG/array area |
| 06A4 | w | TXTTAB, program text start (1D00h) |
| 06A6 | w | end of program text (points at final 0000 word) |
| 06A8 | w | limit for program text (= bottom of CPU stack) |
| 06AA | w | CPU stack top (initial SP) = bottom limit of control stack |
| 06AC | w | top of control stack (F9FEh) |
| 06AE | w | VSEG offset of variable area start (0100h) |
| 06B0 | w | VSEG end of variable regions |
| 06B2 | w | VSEG top of string heap (= [1580]) |
| 06B4 | w | VSEG bottom of string heap (lowest used byte) |
| 06B6 | 26 | default type per letter A..Z (2,3,4,8); set to 4 (single) by RUN/CLEAR/NEW; DEFINT/SNG/DBL/STR modify |
| 06D0 | w | next free array segment |
| 06D2 | b | TRON flag (bit0) |
| 06D3 | b | AUTO active (bit0) |
| 06D4 | b | in error handler flag (set when ON ERROR trap taken, cleared by RESUME) |
| 06D5 | b | label table built flag (cleared on edit/NEW; built by A00D on first use/RUN) |
| 06D6 | b | program contains 0Dh line pointers (must be converted back by 83C3 before edit/list/save) |
| 06D7 | b | protected program (LOAD of a protected file sets it; LIST/edit/etc. -> Illegal function call) |
| 06D8 | w | OPTION BASE (0/1) |
| 06DA | w | AUTO next line number |
| 06DC | w | AUTO increment (default 10) |
| 06DE | w | "current line" for '.' (last listed/edited/error/break line) |
| 06E0 | w | ERL (line of last error, FFFF = direct) |
| 06E2 | w | ERR (error code) |
| 06E4 | w | current line number (FFFF = direct mode) |
| 06E6 | w | control stack pointer |
| 06E8 | w | pointer to start of the element just fetched (error position; statements return their end here) |
| 06EA | w | text pointer (next element) |
| 06EC | w | pointer to current line (its link word) |
| 06EE | w | start of current statement |
| 06F0 | w | control stack pointer at start of current statement |
| 06F2 | w | CONT: line pointer (0 = can't continue) |
| 06F4 | w | CONT: text pointer |
| 06F6 | w | CONT: control stack pointer |
| 06F8 | w | error: line pointer (for RESUME) |
| 06FA | w | error: statement start (for RESUME) |
| 06FC | w | error: control stack ptr at statement start (saved, not used by RESUME) |
| 06FE | w | error: token pointer |
| 0700 | w | ON ERROR GOTO line pointer (0 = off) |
| 0702 | 17x4 | event trap table, entries {byte flags, byte, word line pointer}: 0702 STOP, 0706-072A KEY(1..10), 072E HELP, 0732 TIME$, 0736 PEN, 073A-0742 COM(1..3). flags 80h = OFF (init), 40h = ON, bit0 = handler running (inferred) |
| 0746 | w | last RANDOMIZE seed |
| 074C | 4 | RND state = last RND value (MBF single) |
| 0750 | w | DEF SEG segment (NEW sets [1404]) |
| 0756 | w | DATA line pointer (RESTORE) |
| 0758 | w | DATA text pointer (0 = at start of line [0756]) |
| 075A | w | DATA: start of current item (inferred, error reporting) |
| 0762 | w | line pointer of the last error/break for the HELP-key display; [1408] (the input line) after each typed line and after the display |
| 0764 | w | text pointer of that error ([06E8], the last token start) |
| 0764 | w | text pointer of last error |
| 0766 | b | OPTION BASE already executed |
| 0A40 | b | hook enable bits: 1 -> far [0A42], 2 -> far [0A46], 4 -> far [0A4A] (string->number parser), 8 -> far [0A4E] (number->digits) |
| 0AB4-0E10 | | initialised data copied from E800:0AB4 at cold start (constants 0.5, 1.0, powers of ten, RND constants, messages pointers...) |
| 1400 | w | disk BASIC segment (0 = none) |
| 1402 | w | physical memory top (paragraphs) |
| 1404 | w | BASIC memory top (paragraphs) |
| 1406 | w | 0202h line buffer pointer |
| 1408 | w | 1B00h KBUF pointer |
| 140A | dw | far pointer to keyword table E800:68EA |
| 140E | w | 0060 (segment used for string descriptors whose flag byte is non-zero) |
| 1410 | w | VSEG |
| 1412 | w | A000h |
| 1414 | b | VALTYP of FAC: 2 int, 3 string, 4 single, 8 double (byte 1413 is scratch) |
| 1416-141D | 8 | FAC (double = 1416-141D, single = 141A-141D, int = 141A, string = far pointer to descriptor 141A off / 141C seg) |
| 1419 | b | rounding/extension byte below single mantissa |
| 141E | b | sign work byte during normalisation |
| 141F | b | arithmetic status (bit1 = overflow happened) |
| 1420-1427 | 8 | ARG (double 1420-1427, single 1424-1427, int 1424) |
| 1428 | b | interpreter state for break handling: 0 executing, 1 INPUT, 2 line editor, 3 between statements (event poll) / LIST |
| 142A-14A9 | 32x4 | temporary string descriptor stack, pointer [14AA] (reset to 142A every statement) |
| 14AC | w | value given to 4CBC at RUN = initial RANDOMIZE value (startup sets 2471h) |
| 14AE-14D5 | 10x4 | DEF USR0-9 {offset, segment} |
| 14D6-14E4 | | number parser work |
| 14E2 | b | overflow message control (0 warn, 1 parsing-warn once, 2 silent) |
| 1547 | b | ASCII LOAD/MERGE feeding lines (no Ok, no CLEAR per line) |
| 154E | dw | far pointer to the variable last found by PTRGET |
| 1580 | w | start of temp string area in VSEG |
| 1582 | w | end of VSEG usable (bytes) |
| 1584 | w | temp string allocation pointer (reset to [1580] every statement) |
| 1593,15B4 | b | extension present flags; far hooks [159C]/[15BA] statement, [15A0]/[15BE] function, [15C2]/[15C6] error, [15B6] init |
| 1820-18E5 | | LIST / number-formatting work buffers (18C0 digits, 18D0 digit struct) |
| 1A00-1A07 | | scratch (CLEAR, AUTO arguments) |

##### 1.4 Control stack frames ([06E6], grows down; frame byte0 = type, byte1 = length)

Every frame starts with a word: low byte = type token, high byte = frame length in bytes.
The bottom sentinel is a word 0000 at [06AC]-2 (type 0). Expression evaluation also pushes
operands/operators here (9C04 push word, 9C18 pop word; Out of memory (7) if it would go
below [06AA]).

GOSUB (A4h), 8 bytes (2778):
```
+0 A4  +1 08
+2 w  event trap entry pointer (0 = ordinary GOSUB; else 0702.. entry, RETURN re-arms it)
+4 w  return text pointer (end of the GOSUB statement)
+6 w  return line pointer
```
FOR (9Eh), 12h bytes for integer, 16h for single (76DC; double control variable = Type mismatch):
```
+00 9E  +01 len (= 0Eh + 2*type)
+02 w  text pointer just after the matching NEXT token (frame key used by NEXT)
+04 w  line pointer of the NEXT line
+06 w  loop body text pointer (after FOR statement; or start of next line)
+08 w  loop body line pointer
+0A dw far pointer to control variable (VSEG:offset)
+0E    STEP (int 2 bytes / single 4 bytes)
+10/+12 limit (int 2 bytes at +10 / single 4 bytes at +12)
```
WHILE (E0h), 0Ah bytes (7881):
```
+0 E0 +1 0A  +2 w text ptr after matching WEND  +4 w WEND line ptr
+6 w text ptr of WHILE condition  +8 w WHILE line ptr
```
Semantics:
- FOR scans forward at FOR time (1F87, counting nested FOR/NEXT) for its NEXT; none ->
  error 26 "FOR without NEXT". It removes an older frame for the same variable (79F6),
  builds the frame, then jumps straight into the NEXT test: if the start value is already
  past the limit the body is not executed at all. STEP 0: loop while value <> limit at
  entry; in NEXT, int step 0 is treated as positive.
- NEXT (77F3) / WEND (78B2) find their frame by comparing the frame's +2 field with the
  current text pointer (static binding to that NEXT statement), discarding inner
  FOR/WHILE frames; reaching a GOSUB/sentinel frame -> error 1 / 30. Integer FOR overflow
  in NEXT -> error 6. NEXT I,J handled by looping.
- WHILE scans for its WEND at WHILE time (error 29 if none), WEND jumps back and
  re-evaluates the condition; false -> pop and continue after WEND.
- RETURN (2809) pops frames until an A4 frame (type 00 -> error 3). RETURN linenumber
  supported.
- Direct-mode statements clear FOR/WHILE frames that point into KBUF (22C7).

---------------------------------------------------------------------------------------
#### 2. Program text and tokenizer

##### 2.1 Line format
```
+0 w  link = length of this line in bytes (relative! next line = this + [this])
+2 w  line number (1..65529; FFFF = direct-mode line in KBUF)
+4    tokens...
      00h end of line
end:  w 0000 after the last line (at [06A6])
```
Line numbers are parsed by 066F: decimal, spaces between digits are skipped, values
above 65529 (FFF9h) stop the parse (rest of the digits stay in the text).

##### 2.2 Byte encoding inside a line

| Byte(s) | Meaning |
|---|---|
| 00 | end of line. Also used as REM: 00 followed by the raw comment text (see below) |
| 01-09 | run of 1..9 spaces (spaces are compressed; longer runs = several bytes) |
| 0A | line feed kept inside a logical line (skipped like spaces when executing) |
| 0B ww | &O octal constant (int) |
| 0C ww | &H hex constant (int) |
| 0D ww | line POINTER (absolute DS offset of the target line), created at run time |
| 0E ww | line NUMBER reference |
| 0F bb | integer constant 10..255 |
| 10-19 | integer constants 0..9 (note: 10h-19h, not 11h-1Ah as in GW-BASIC) |
| 1A,1B,1E | unused (syntax error if met as a constant) |
| 1C ww | integer constant (>=256 or negative) |
| 1D 4 bytes | single constant (MBF) |
| 1F 8 bytes | double constant (MBF) |
| 1B ... | ESC sequences are dropped outside strings/REM/DATA (JIS ESC K .. ESC H kanji in/out handled in 9C71/2210) |
| 20-7F | literal characters (punctuation, ':' statement separator, '"' strings, identifiers) |
| letter len chars | identifier: first letter (A-Z), a byte = number of remaining characters, then the remaining characters (upper case; A-Z 0-9 '.'), then an optional literal suffix $ % ! # |
| 2A letter len chars | *label (at line start, or after GOTO/GOSUB/RESTORE/THEN/ELSE...) |
| 80-EE | statement / keyword tokens (keyword table kw.txt) |
| F0-FE | operators: F0 > F1 = F2 < F3 + F4 - F5 * F6 / F7 ^ F8 AND F9 OR FA XOR FB EQV FC IMP FD MOD FE \ |
| FF 80-CF | functions: FF (80h+n), n = 00..4F in the keyword table (e.g. MID$ = FF 81, ABS = FF 90). FF 80-86 are also statements |
| 3A 99 | ELSE is always stored with a ':' before it (keyword flag 40h) |
| 91 raw... | DATA: token 91h then the raw text up to ':'/end (not crunched) |

Strings: '"' then raw bytes up to the closing '"' or end of line (shift-JIS and lower case
preserved).

REM and apostrophe: both become a 00h byte followed by the ORIGINAL text including the
keyword itself: `REM xyz` is stored as 00 'R' 'E' 'M' ' ' 'x' 'y' 'z' 00 (case as typed,
copied from the un-uppercased source), `'xyz` as 00 27 'x' 'y' 'z' 00. The statement loop
treats 00 as end of line and follows the link, so the comment is never executed; the
lister prints everything from the 00 to the end of line raw. (Keyword-table entry REM has
token FFh, which the cruncher handles specially at 942D/940A.)

##### 2.3 Cruncher (9322, "crunch") - entry: SI = raw line, BX = output (KBUF), CX = length

1. 9327/94C0: the whole raw line (with its NUL) is copied to BX+100h with lower-case
   a-z converted to upper case (table 92A2). [154E] = raw - copy distance, so literal
   parts can be copied from the raw (case-preserving) text later.
2. Output written at BX+4 (in place, behind the upper-case copy). Leading spaces are
   encoded as space bytes, leading 0Ah bytes copied, a '*' at line start copied (label).
3. Main loop: class = table 92A2[char] (chars >= 80h are class 0); handler =
   word [924E + 6*class + state], state = [1550] in {0 normal, 2 line-number expected, 4 DATA}.

Character classes (92A2 low nibble) and handlers (state 0 / 2 / 4):

| Class | Chars | State 0 | State 2 | State 4 (DATA) |
|---|---|---|---|---|
| 0 | control chars, all bytes >= 80h | drop | drop | copy |
| 1 | space | compress to 01-09 bytes | same | copy |
| 2 | " | copy string raw | same | same |
| 3 | & | &H/&O/& constant -> 0B/0C ww | same | copy |
| 4 | ' | 00 + rest of line raw | same | same |
| 5 | * | keyword/operator match | '*' + identifier (label ref) | copy |
| 6 | . | number | copy '.' (current line) | copy |
| 7 | 0-9 | number constant | line number -> 0E ww | copy |
| 8 | : | copy, state:=0 | same | same |
| 9 | ? | keyword match (PRINT), state:=0 | same | copy |
| A | A-Z | keyword or identifier, state:=0 | same | copy raw |
| B | + - / < = > [ \ ] ^ _ ` { \| } ~ | operator match else copy | same | copy |
| C | ! # $ % ( ) , ; @ 0A and others | copy | copy | copy |
| D | ESC | skip ESC sequence | same | copy raw |

Note: bytes >= 80h (kanji, kana) outside strings/REM/DATA are silently DROPPED.

Keyword matching (94D5): bucket by first letter ([140A] -> 68EA, 27 words, bucket 26 =
lines starting with a non-letter). Entries {len, rest of keyword text, token, flags},
first match in table order wins. Flags byte: 80h = "must be delimited": if the character
after the keyword is a letter/digit/'.' (class flag 40h), the keyword is NOT recognised
and the whole word becomes an identifier (so `FORI=1TO10` does not crunch FOR/TO;
`PRINTA` is a variable). Keywords with flag 00h (FN, USR, DSKO$, L?, the $-functions
MID$, CHR$, ...) are recognised even when followed by letters (FNA, USR0, MID$...).
Flags bits 4-5 -> new state ((flags & 30h) >> 3): 90h keywords (GOTO, GOSUB, THEN,
ELSE, RUN, LIST, LLIST, AUTO, DELETE, EDIT, RESTORE, RESUME, RENUM, RETURN) -> state 2
(following numbers are line numbers, '*' starts a label); A0h (DATA) -> state 4. Flag 40h
(ELSE, D0h) -> emit ':' before the token. Token < 80h (function codes) -> emit FF,
code|80h. Token FFh (REM) -> REM storage described above.

Identifier (93F2): first letter, then the count of following A-Z/0-9/'.' characters as a
length byte, then those characters (from the upper-case copy). Type suffixes are copied
as ordinary characters. The length byte is not limited here; at run time a length >= 28h
gives Syntax error, so names are at most 40 characters, all significant.

Numbers (9475 -> number parser 189A -> B035 (hook [0A4A]) -> 18A1): ints 0-9 -> 10h+n,
10-255 -> 0F nn, other ints -> 1C ww, single -> 1D + 4 bytes, double -> 1F + 8 bytes.
'&H'/'&O'/'&' -> 9456 (0C for &H, else 0B). Parser: spaces inside numbers are skipped,
lower-case e/d/h/o accepted, suffixes % ! #, 'D' exponent forces double, more than 7
digits -> double (inferred from [14D6] digit count tests). Integer overflow of a %-suffixed
literal etc. prints the overflow warning once ([14E2]=1).

Line-number arguments (state 2) are crunched as 0E ww. At run time 1ED3 replaces the
0E ww by 0D pp (pp = DS offset of the target line) in the program text and sets [06D6];
83C3 converts every 0D back to 0E before any edit / LIST / SAVE / RENUM (using the
target line's number).

Crunch errors: output catching up with input -> error 23 "Line buffer overflow".

##### 2.4 Lister (detokenize) 7E24: SI = line, BX = output buffer, returns CX = length, BP = cursor offset

- Line number printed by 7DF8 (unsigned decimal). Then a single space unless the first
  text byte is a space byte 01-09 (typed spacing is preserved by the space bytes) or the
  line is empty.
- Element classifier 7CA4 (shared with IF/ELSE skipping, RENUM, pointer conversion)
  returns: 0 end/REM, 1 plain char or string (whole "..." returned at once), 2 space byte,
  3 &O (0B), 4 &H (0C), 5 0D pointer, 6 0E line no., 7 0F byte, 8 digit 10-19, 9 1C int,
  A 1D single, B 1F double, C identifier, D token 80-FE, E FF xx; dispatch table 7EBD.
- 0B/0C printed as &O / &H + digits (7D64 / 7DB2); 0D printed as the target line's number.
- Single/double constants printed with 870C (PRINT format without the leading sign
  space) plus a type suffix: single that prints as an integer gets '!'; double always gets
  '#' unless printed in D notation.
- Keywords via reverse table lookup 9522. A space is inserted after a keyword whose flags
  have bit 7 when the next element is a number, line number, identifier or keyword
  (not an operator), because the cruncher would otherwise merge them. For ELSE the ':'
  printed just before is removed. DATA: raw text copied up to the end of the DATA item.
- REM / ': 00 found before the line end -> rest copied raw.
- Output is clipped at buffer+255.

---------------------------------------------------------------------------------------
#### 3. Variables

##### 3.1 Name and type
Text form: letter, length byte, rest chars, optional suffix. Type = suffix (% 2, $ 3, ! 4,
### 8; table 1C18) else default type table [06B6 + letter-'A']. Search key = word
(type | length<<8); then the remaining characters are compared, so A, A%, AB, AB% are all
different variables; all characters (up to 40) are significant. Factor lexer 1C1E returns
the class (BL): 0 simple var, 2 array (followed by '(' or '['), 4 FN, 6 numeric constant
(FAC loaded), 8 string literal, 0A USR[n], 0C function (DL = FF second byte), 0E end,
10 '.', 12 *label, 14 0D pointer (DX), 16 0E number (DX), negative = keyword/operator token.

##### 3.2 Region B (simple variables + DEF FN), VSEG [0002]
Per first letter (letter & 1Fh) a singly linked list:
```
-2 w  link: relative offset from this entry's key to the next entry of the same letter (0 = end)
+0 b  type (2,3,4,8; FN definitions: type|40h)
+1 b  name length (remaining characters)
+2    name characters, padded to even length
      value: int 2, single 4, double 8, string 4 (descriptor), FN 4 bytes
```
The list head word [003C+2(L-1)] is relative to [0002]. New variables are appended at the
end of region B ([0002]+[0070]) - lookup A303, create A34A (value zeroed).
DEF FN (7670, program mode only, else error 12): entry key type|40h, value = {line
pointer, text pointer after FNname} of the DEF statement. Undefined FN -> error 18.

##### 3.3 Region A (labels), VSEG [0000]
Entries grouped by first letter (cumulative offset table 0006-003A), {byte letter-key?,
len, chars, pad, word line pointer} - key word = (len<<8)|letter (inferred), value = line
pointer. Built by A00D (scans lines whose first non-space byte is '*'); Duplicate label
31, Undefined label 32. Labels are only recognised at line start.

##### 3.4 Region C (array descriptors), VSEG [0004]
```
+0 b type  +1 b len  +2 name chars padded to even
   w  number of dimensions n
   w  dim[n-1..0] = (upper bound - OPTION BASE + 1), LAST subscript first
   w  data segment (data at seg:0000, zero filled, size rounded up to paragraphs)
   w  data size in bytes
```
(Segment before size: E800:A602-A607; the sound ROM reads them in this order at
CC00:10DF-10E8. Dimension order verified with DIM/ERASE/VARPTR comparisons.)
Element size 2/4/4/8 (string elements are 4-byte descriptors). Offset = element index
with the FIRST subscript varying fastest (column-major, as GW-BASIC):
off = size*(s1 + d1*(s2 + d2*(s3 ...))) where s = subscript - OPTION BASE.
Wrong number of subscripts or out of range -> error 9. Auto-DIM: each dimension
11-[06D8] elements (A(10)). DIM of an existing array -> error 10. OPTION BASE (A1BD)
only when no arrays exist and not set before (else error 10). Array data segments are
allocated from [06D0] upwards (A1DD; past [1404] -> Out of memory); ERASE (A439) removes
the descriptor and compacts the array segments (inferred).

##### 3.5 Strings
Descriptor (4 bytes): `+0 b length, +1 b location flag (0 = data in VSEG [1410],
non-zero = data in segment 0060 e.g. literal in program text / KBUF), +2 w offset`.
9A07 loads ES:DI/CX from a descriptor. FAC for a string = far pointer to its
descriptor (temp descriptors live in 142A-14A9; 32 max -> error 16).

String heap in VSEG grows down from [06B2] to [06B4]; each block = data followed by one
length byte (1E94). Assignment (9B15/9B2C) copies the data into the heap, reusing the
old block of the variable in place when it is at least as long (writes a new trailing
length byte). Max length 255 (error 15). Out of space -> garbage collection 790C, then
error 14.

Garbage collector 790C: walks the heap from the top down via the trailing length bytes;
a block is live if some descriptor points to it (simple variables A37A, array elements
A4D3, temp/other descriptors AA75); live blocks are moved up (compacted towards [06B2])
and their descriptor offset is updated; unowned bytes are skipped one at a time.
AEC0 runs it pre-emptively when less than 400h bytes are free (INPUT).

Temp strings created during a statement go to [1584] in the 2 KB area [1580]-[1582]
(1E5C, error 14 when full); that area and the temp descriptor stack are reset at every
statement start. In direct mode a string literal is copied there because KBUF is reused.

---------------------------------------------------------------------------------------
#### 4. Numbers

##### 4.1 Formats (Microsoft binary format, not IEEE)
- Integer: 16-bit two's complement.
- Single: 4 bytes `m0 m1 m2 e`; e = exponent with bias 128 (value = 0.1mmm..b x 2^(e-128)),
  e = 0 means zero; bit 7 of m2 = sign (hidden leading 1 replaced by the sign).
  Constants: 1.0 = 00 00 00 81, 0.5 = 00 00 00 80, 10.0 = 00 00 20 84.
- Double: 8 bytes, 7 mantissa bytes then exponent (same rules), sign = bit 7 of byte 6.
  Powers of ten 10^0..10^16 table at DS:0B6C (copied from ROM), max value 0BF4 =
  FF FF FF FF FF FF 7F FF (1.70141E+38).
- In FAC: single at 141A-141D, double at 1416-141D (the single part overlaps the high
  half), extension byte 1419, sign work byte 141E. ARG: 1420-1427.

##### 4.2 Arithmetic entry points

| Op | int | single | double |
|---|---|---|---|
| + | 552C (overflow -> single) | 5685 | 58F9 |
| - | 553F | 5757 | 5A66 |
| * | 5552 | 577D | 5A85 |
| / | 5565 (always to single) | 582F | 5C13 |
| compare | 6174 | 61A2 | 61A2 |
| string compare | 613C | | |

Normalise single 556B; CINT 5F7C, CSNG 5FDB, CDBL 5FF4, unsigned 0-65535 conversion
6018 (addresses, CLEAR); 9BA3 = convert FAC to type DL; 9AA9 swap FAC/ARG; 9A86 push FAC
on control stack. Number parser 189A (VAL, INPUT, crunch); number to digit structure
80E2/80E6 ({sign, decimal exponent, digit count, ASCII digits}); number to text 870C.
Functions: ABS 4AF8, ATN 4B01, COS 4B65, SIN 4B76, TAN 4B39, EXP 4D91, LOG 4C39, SQR 4EC0,
SGN 4EE1, INT 4C14, FIX 4BFC, ^ 4E00, unary minus 4F9A, sign test 4FB1 (AL=-1/0/1).

Integer results: + - * overflow converts to single and redoes the operation (no error).
\ and MOD: integer only, divisor 0 -> error 11 (fatal), -32768\-1 -> single 32768,
-32768 MOD +-1 -> 0, MOD result has the dividend's sign (IDIV). AND/OR/XOR/EQV/IMP/NOT
convert operands with CINT (out of -32768..32767 -> Overflow error).

Float overflow / float division by zero (559D / 55A1): result = +-max (all mantissa
bits 1, exponent FF), then a NON-FATAL warning: if [14E2]=0 the error routine is called
with DX=FFFF (3AC0): ERR/ERL are set, an active ON ERROR GOTO traps it (error 6 / 11),
otherwise the short message "OV" or "/0" from the table at F8F0:0000 is printed (no
"in line"), then CR LF and a beep (BEL), and execution continues with the max value.
Overflow when converting to integer (CINT, array index, etc.) is a fatal error 6.

##### 4.3 Rounding / conversion
- CINT (5F7C): adds 0.5 (single 0ABA or double 0AB6, double first rounded to single by
  610A), then truncates the magnitude and uses one's complement for negatives, which
  gives round-half-away-from-zero: CINT(2.5)=3, CINT(-2.5)=-3, CINT(-0.5)=-1,
  CINT(-1.2)=-1. Result must be in -32768..32767 else error 6.
- INT = floor (4C14), FIX = truncate (4BFC: negate, INT, negate for negatives).
- Number to text (80E6): value scaled into [0.1,1) by powers of ten, then digits are
  generated by repeated *10 of the binary fraction: single 7 digits, rounded to 6
  significant digits ([18CE]=6), double 17 digits rounded to 16 ([18CE]=16); round half
  up on the extra digit; trailing zeros removed. So singles PRINT with at most 6
  significant digits.
- 870C output format: first char ' ' or '-'. Integers: digits. Float with decimal
  exponent X (digits before the point) and N significant digits:
  - X >= 0, N > X: ddd.ddd   ; N = X: digits ; N < X: zero-pad if X <= 6 (single) /
    X <= 16 (double), else exponent form.
  - X < 0: if N - X <= 7 (single) / <= 17 (double): '.' + zeros + digits (no leading 0:
    " .05"), else exponent form.
  - Exponent form: d[.ddd]E+nn / E-nn (double: D+nn / D-nn), at least two exponent digits.
  PRINT adds a trailing space after numbers; comma zones are 14 columns.

##### 4.4 RND (78FA -> 4C9A/4CA8) and RANDOMIZE (7651 -> 4CBC)
State: [074C] = previous result (MBF single), [0746] = last seed.
- RANDOMIZE n (n integer; without argument it prints "Random number seed (-32768 to
  32767)?" and reads it): [0746]=n; P = n*n (16x16 -> 32 bit unsigned);
  t = ((P >> 8) & FFFFh) + ((P_hi & FF00h) | (P_lo & 00FFh)) mod 2^16;
  x = (t << 8) | (n & FFh) (24-bit fraction); [074C] = x / 2^24 (normalised single).
  055B (RUN, CLEAR, NEW, every program line edit) calls 4CBC with [14AC], which is only
  ever set to 2471h (start-up, 016C), so every RUN restarts the same sequence:
  seed 2471h -> x = 35DA71h, then RND = 0.0282464, 0.610769, 0.964769, 0.972081,
  0.389542, ... (computed from the algorithm below, not run on hardware).
- RND(x>0) or RND: x24 = 24-bit fraction of [074C] (denormalised to exponent 80h);
  x24 = (x24 * 5BBC81h + 4E2C37h) mod 2^24; result = x24 / 2^24, stored back in [074C].
  (constants at DS:0B47 = 81 BC 5B 00 / 0B4B = 37 2C 4E 00).
- RND(0): returns [074C] again.
- RND(x<0): re-seeds from [0746] (the last RANDOMIZE value, NOT from x) and then
  generates the next number.
- With a double argument and disk BASIC present, the result is returned as double by
  copying the single's 4 bytes to 1416 (low half = copy of the single bytes) (odd, verified
  only by reading 4D71-4D8B).
- [0746] after RUN = 2471h, so RND(-x) restarts the RUN sequence unless RANDOMIZE was used.

---------------------------------------------------------------------------------------
#### 5. Errors

Dispatcher 3AC5 (AL = code, fatal; pushes 0299 = main loop as return), 3AC0 (DX=FFFF,
warning form, returns to caller), 3C87 = Syntax error (2), 3C8C = Illegal function call
(5), 3C91 = Type mismatch (13).

Message tables: F8F0:0008 (linear F8F08, BIOS.ROM file offset 10F08) entries
{byte code, byte length, text}, terminated by 00 00; codes not found there are searched
in FC26:0106 (linear FC366, file offset 14366, disk errors); then "Unprintable error"
(E800:3C74). Warning form starts 8 bytes earlier at F8F0:0000 where two short entries
6 "OV" and 11 "/0" come first. Extension hooks [15C6]/[15C2] may take over.

| Code | Message | | Code | Message |
|---|---|---|---|---|
| 1 | NEXT without FOR | | 23 | Line buffer overflow |
| 2 | Syntax error | | 26 | FOR without NEXT |
| 3 | RETURN without GOSUB | | 27 | Tape read error |
| 4 | Out of DATA | | 29 | WHILE without WEND |
| 5 | Illegal function call | | 30 | WEND without WHILE |
| 6 | Overflow | | 31 | Duplicate label |
| 7 | Out of memory | | 32 | Undefined label |
| 8 | Undefined line number | | 33 | Feature not available |
| 9 | Subscript out of range | | 50 | FIELD overflow |
| 10 | Duplicate Definition | | 51 | Internal error |
| 11 | Division by Zero | | 52 | Bad file number |
| 12 | Illegal direct | | 53 | File not found |
| 13 | Type mismatch | | 54 | File already open |
| 14 | Out of string space | | 55 | Input past end |
| 15 | String too long | | 56 | Bad file name |
| 16 | String formula too complex | | 57 | Direct statement in file |
| 17 | Can't Continue | | 58 | Sequential after PUT |
| 18 | Undefined user function | | 59 | Sequential I/O only |
| 19 | No RESUME | | 60 | File not open |
| 20 | RESUME without error | | 61 | File write protected |
| 21 | Unprintable error | | 62 | Disk offline |
| 22 | Missing operand | | 64 | Disk I/O error |
| | | | 65 | File already exists |
| | | | 68 | Disk full |
| | | | 69 | Bad allocation table |
| | | | 70 | Bad drive number |
| | | | 71 | Bad track/sector |
| | | | 72 | Deleted record |
| | | | 73 | Rename across disks |
| | | | 74 | Illegal operation |

(Messages are printed exactly as in the table, e.g. "Duplicate Definition", "Division by
Zero", "Can't Continue".) Other codes (24,25,28,34-49,63,66,67,75-255) -> "Unprintable error".
Code 4Ah is raised by the line editor (0471) when the screen editor returns status bit 2.

Error sequence (3AEA): [06E2]=code, [06E0]=[06E4] (ERL), [06DE]=line if not direct,
[06F8]=[06EC], [0762]=[06EC], [06FA]=[06EE], [06FC]=[06F0], [06FE]=[06E8], [0764]=[06E8];
fatal: [06E6]=[06F0] (drop frames of the failing statement).
ON ERROR: if [0700]<>0 and not already in a handler ([06D4] toggled 0->1): [06E6]=[06F0]
and execution continues at line [0700] (statement loop 132A). An error while [06D4]=1
is reported normally (handler error is fatal).
Otherwise: 4362/3F32 (close/cleanup, fatal only), newline if cursor not in column 0,
message + " in nnnnn" (fatal and line <> FFFF) + CR LF, then BEL, then "Ok".
Syntax errors / HELP key: 3BDD can redisplay the error line ([0762]/[0764]) with the
cursor on the error position (EDIT-like) - the HELP key during line input (event bit14
with [1428]=2) does this.

ERROR n (2380): n 1..255 else Illegal function call. ERR = [06E2] (int), ERL = [06E0]
(unsigned, returned as single). ON ERROR GOTO 0 (27BE): [0700]=0; if inside a handler
the pending error is re-raised at its original position. RESUME (29CA): needs [06D4]
(else error 20); clears ERR and [06D4]; RESUME / RESUME 0 restarts the failing statement
([06F8]/[06FA]); RESUME NEXT skips it (DATA statements are skipped as a whole); RESUME n
/ *label jumps. End of program reached while [06D4]=1 -> error 19 "No RESUME".

---------------------------------------------------------------------------------------
#### 6. Direct mode and execution control

##### 6.1 Main loop 0299
```
0299 sti; [0452]=40h; [0702]=80h; [154B]=0; if [154C] -> 72C3 (pending auto-load/terminal, inferred)
     459A (newline if needed), 3DB8, print "Ok " CR LF  (message 0CD8, Pascal strings)
02C1 [06E4]=FFFF; SP=[06AA]
     AUTO active ([06D3] bit0): print [06DA] and '*' if that line exists else ' '
0300 0438: read a logical line through INT 86h (screen editor, ES=A000) into [1406],
     [1428]=2 during input; returns CX, line NUL terminated
0303 skip spaces; empty -> 02C7 (new input, no Ok)
     not a digit: direct statement -> crunch into KBUF ([1408]=1B00, line number FFFF),
       22C7 (drop direct-mode FOR/WHILE frames), 132A (execute)
     digit: 066F line number -> [06DE]; 83C3 (0D->0E); 2264 (protected -> error 5);
       AUTO bookkeeping (next = n + [06DC], stops when > FFF9h); in AUTO, an existing
       line shown with '*' and accepted unchanged is kept;
       only a number -> delete the line (error 8 if it does not exist);
       else crunch, find (0656) and replace/insert (05E9 open gap, 0626 close gap, Out
       of memory if text end would pass [06A8]);
       then 055B (clear variables: like RUN-CLEAR) + 43A7 and back to 02C7 (no Ok).
       [1547]=1 (ASCII LOAD/MERGE) returns instead.
```
So editing any line clears all variables and makes CONT impossible.

##### 6.2 Statement loop 1324-1460
```
1324 bx=[06EC]; bx+=[bx]            ; next line
132A if [bx]==0: end of program: direct -> 0299; [06D4] -> error 19; else 21DD (save CONT) -> 0299
134B [06EC]=bx; [06E4]=[bx+2]; si=bx+4
     TRON ([06D2] bit0 and line<>FFFF): print "[nnnnn]"
137E skip bytes 01-0A; 00 -> next line
     '*' A-Z: skip the label (letter, len, chars) then spaces; ':' -> next statement
13AE [06EE]=[06E8]=statement start; [06F0]=[06E6]; [1428]=3
     unless token is RETURN: 14AE (event poll: INT 83h, then [044A] bits -> handlers 153E
     table) and 169C (COM/PEN traps)
13D2 SP=[06AA]; temp descriptors and temp string area reset; [1428]=0, [15AC]=0,
     [14E2]=0, [1578]=0, [1586]=0
     extension hooks [15BA] / [159C] (carry = handled)
     token 80h-FEh -> word [178E + (tok-80h)*2]; FF 80-86 -> word [188C + (b-80h)*2]
       (FF statements: 80 DATE$ 5349, 81 MID$ 759D, 82 POINT 362E, 83 PEN 2699,
        84 TIME$ 2A65, 85 VIEW 347D, 86 WINDOW 353E; FF 87+ -> Syntax error)
       before the call space bytes are skipped and [06EA] = first argument byte
     letter -> implicit LET (753E)
     anything else: ':' -> next statement, 00 -> next line, else Syntax error
1439 after the handler: si=[06E8]; must be 00 or ':' (else Syntax error)
```
Statement handlers return with [06E8] = end of statement (AAD7 "end of statement"
helper sets it). EF, FD, FE as statements -> error 51. 147D resumes at [06EE] in line
[06EC]; 1495 resumes at SI in line BX.

##### 6.3 Break (STOP key), STOP, END, CONT, NEW, RUN, CLEAR
- STOP key sets event bit 15; handled at the next poll (155E): ON STOP trap active ->
  GOSUB to it. Else by [1428]: 2 (line input) -> cancel AUTO, newline, new input line
  without "Ok"; 3 (running) -> print "^C", save CONT state ([06F2]=[06EC],
  [06F4]=[06EE], [06F6]=[06F0], [06DE]=line) and print "Break in nnnnn" (just "Break" in
  direct mode), then "Ok"; 1 (INPUT) -> same without "^C"; 0 -> cleanup + "Ok".
- STOP statement (1758): records error position ([0762]/[0764]), 21DD saves CONT state
  (text pointer after the STOP statement), prints "Break in nnnnn", "Ok".
- END (2A7F): 43AD (close files), 21DD (CONT state), "Ok" without message.
- CONT (2358): [06F2]=0 -> error 17; else restore [06EC]/[06EE]/[06E6] and continue.
- NEW (2A90, also NEW ON n -> 2D1E): 43A7, 052C: TRON/AUTO off, [06DC]=10, text empty
  ([06A6]=[06A4], word 0), [06D7]=0, [0750]=[1404], then 055B.
- 055B (RUN/CLEAR/edit reset): OPTION BASE 0 and not set, control stack reset (sentinel at
  [06AC]-2), string heap empty, variable area reset (A1A0), RANDOMIZE [14AC] (4CBC),
  default types all single, DATA pointer = start, [06D4]=[06D5]=0, [06F8]=[06F2]=[0700]=0,
  trap table 0702-0745 all OFF (80h), KEY aux records reset.
- CLEAR [a][,[b][,c]] (238F): a = memory top segment ([1404], must be <= [1402] and
  >= [1410]+C0h; array split moved to [1410]+80h+min((a-[1410]-80h)/2, F7Fh));
  b = control stack size (new [06AA] = [06AC]-b, CPU stack moved below it, text must
  still fit); c = array area size in paragraphs (>= 20h, VSEG keeps >= A0h paragraphs,
  max FFFh). Recomputes [1582]/[1580]/[1584]/[06B2] and calls 055B; while running it
  also rebuilds the label table.
- AUTO [start][,inc] (22EC): defaults 10,10; '.' = current line.
- TRON/TROFF (7A48/7A4F): [06D2]=1/0.

##### 6.4 Start-up
Cold start (002D): clears 06A0-0767 and 1400-15B1, sets segments (section 1), copies
E800:0AB4-0E10 to DS:0AB4, keyword table pointer, [14AC]=2471h, 0E12 (installs the
INT 8xh-Cxh service vectors, inferred), 052C (NEW), prints the sign-on (0DD7 copyright,
"NEC N-88 BASIC(86) version 2.0", "Disk version" when disk BASIC), then
FRE(0)+FRE(1)+FRE(3) as "nnnnn Bytes free", then auto-start/disk boot paths, main loop.
FRE(x) (49F6): 0 = VSEG free after garbage collection ([06B4]-[06B0]); 1 = text area
free ([06A8]-[06A6]-2); 2 = 0+1; 3 = array area free ([1404]-[06D0])*16; other ->
error 5.

##### 6.5 IF / ON / GOTO / GOSUB
- IF (2B38): condition, then THEN or GOTO (else Syntax error); string condition -> error
  13. True: THEN followed by 0D/0E/*label -> jump, else execute the statement after
  THEN. False: skip elements (7CA4) counting nested IF tokens; an ELSE at depth 0 is
  taken (ELSE followed by nothing -> Syntax error); end of line -> next line.
- ON expr GOTO/GOSUB (26F7): value 0..255 (else error 5), 0 or > count -> next statement.
  ON ERROR / ON KEY / ON STOP / ON HELP / ON COM / ON PEN / ON TIME$="hh:mm:ss" set the
  trap table entries (28F3).
- GOTO/GOSUB targets: 0E -> line search (0648 searches from the current line when the
  target is larger) + patch to 0D; error 8 if missing.

---------------------------------------------------------------------------------------
#### 7. Expression evaluator

Entry AB9E (clears [14E2]) / ABA3. Operand stack = control stack.
Variants: AB44 numeric, AB54 string, AB67 any (CF = string), AB70/AB86/AB98 0..255
integer, 1F08 integer, 24C0 unsigned 1..65535.

Algorithm (ABA6): operator-precedence parser. Factor via 1C1E class code (table ABD2:
0 var, 2 array, 4 FN, 6 constant, 8 string, 0A USR, 0C function, 0E '('/end, 10 '.'
=current line as single). Unary: '+' ignored, '-' pushes op 0Fh, NOT pushes op 10h.
Binary operators F0-FE; relational pairs combine: >= (op -1), <> or >< (op -2), <= (op -3).
Precedence table at AC8D (index op from -3):

| Prec | Operators |
|---|---|
| 0D | ^ |
| 0C | unary - |
| 0B | * / |
| 0A | \ |
| 09 | MOD |
| 08 | + - |
| 07 | = <> < > <= >= |
| 06 | NOT |
| 05 | AND |
| 04 | OR |
| 03 | XOR |
| 02 | IMP |
| 01 | EQV (lowest - note: EQV below IMP, unlike GW-BASIC) |

Handlers (table ACA1, op -3..10h): <= ACC9, <> ACD5, >= ACE6, > ACF2, = ACFE, < AD0F,
+ AD1B, - AD6B, * AD80, / AD95, ^ ADAA, AND ADB6, OR ADBF, XOR ADC8, EQV ADD1, IMP ADDC,
MOD ADE7, \ AE0E, neg AE44, NOT AE47.
Type coercion (AE72): the operand with the higher type code wins (2 < 4 < 8), string vs
number -> Type mismatch; / converts ints to single; ^ converts both to at least single
(AE9F) - integer ^ integer is computed in single; relational results are int -1 / 0.
'+' on strings concatenates (AD34, > 255 -> error 15).
String comparison (613C): unsigned byte compare of the common length, then shorter <
longer (no kanji awareness).

##### 7.1 Function dispatch
Factor class 0C -> A8B3: index = (second byte & 7Fh); if < 4Eh: table E800:A77B of
4-byte entries {argument prologue, handler}; the handler offset is pushed, then the
prologue is jumped to and its final RET enters the handler. Index >= 4Eh -> extension
hooks [15BE]/[15A0] else error 33 "Feature not available".
Prologues: A8E3 none (handler parses), A8F2 "(" numeric ")", A8FB "(" string ")",
A8E9 "(" int 0-255 ")", A904 INSTR, A935 LEFT$/RIGHT$, A953 MID$, A983 STRING$.

| n | Name | Prologue | Handler | | n | Name | Prologue | Handler |
|---|---|---|---|---|---|---|---|---|
| 00 | DATE$ | none | 6757 | | 2A | LOG | num | 4C39 |
| 01 | MID$ | A953 | 6260 | | 2B | LOC | none | 4759 |
| 02 | POINT | none | 48E0 | | 2C | LEN | str | 622B |
| 03 | PEN | none | 4A85 | | 2D | LEFT$ | A935 | 625D |
| 04 | TIME$ | none | 6791 | | 2E | LOF | none | 478F |
| 05 | VIEW | none | 4997 | | 2F | MKI$ | num | 637D |
| 06 | WINDOW | none | 49AC | | 30 | MKS$ | num | 6382 |
| 07-0F | (unused, 0) | | | | 31 | MKD$ | num | 6390 |
| 10 | ABS | num | 4AF8 | | 32 | MAP | none | 47C3 |
| 11 | ATN | num | 4B01 | | 33 | OCT$ | num | 624E |
| 12 | ASC | str | 621A | | 34 | POS | none | 6670 |
| 13 | ATTR$ | none | 4616 | | 35 | PEEK | none | 489B |
| 14 | CSRLIN | none | 666A | | 36 | RIGHT$ | A935 | 628B |
| 15 | CINT | num | 5F7C | | 37 | RND | none | 78FA |
| 16 | CSNG | num | 5FDB | | 38 | SEARCH | none | 67CE |
| 17 | CDBL | num | 5FF4 | | 39 | SGN | num | 4EE1 |
| 18 | CVI | str | 633F | | 3A | SQR | num | 4EC0 |
| 19 | CVS | str | 634B | | 3B | SIN | num | 4B76 |
| 1A | CVD | str | 635D | | 3C | STR$ | num | 6332 |
| 1B | COS | num | 4B65 | | 3D | STRING$ | A983 | 62AD |
| 1C | CHR$ | int8 | 6233 | | 3E | SPACE$ | int8 | 62A4 |
| 1D | DSKF | none | 4628 | | 3F | TAN | num | 4B39 |
| 1E | ERL | none | 78F4 | | 40 | VAL | str | 6317 |
| 1F | ERR | none | 78E8 | | 41 | DSKI$ | none | 466A |
| 20 | EXP | num | 4D91 | | 42 | FRE | none | 49F6 |
| 21 | EOF | none | 467C | | 43 | VARPTR | none | 997B |
| 22 | FIX | num | 4BFC | | 44 | INPUT$ | none | 96BA |
| 23 | FPOS | none | 46DD | | 45 | JIS$ | none | 3D4A |
| 24 | HEX$ | num | 623F | | 46 | KNJ$ | none | 3D50 |
| 25 | INSTR | A904 | 62D0 | | 47 | KTYPE | none | 3D56 |
| 26 | INT | num | 4C14 | | 48 | KLEN | none | 3D5C |
| 27 | INP | none | 74C2 | | 49 | KMID$ | none | 3D62 |
| 28 | INKEY$ | none | 6398 | | 4A | KEXT$ | none | 3D68 |
| 29 | LPOS | none | 474A | | 4B | KINSTR | none | 3D6E |
| | | | | | 4C | AKCNV$ | none | 3D74 |
| | | | | | 4D | KACNV$ | none | 3D7A |

(The FF07+ part of stmt.txt is not this table; the correct one is above. The disk
functions (DSKF, EOF, LOC, LOF, DSKI$...) at 46xx and the kanji functions at 3D4x are
probably small stubs into disk BASIC / INT C6h services - inferred, not traced.)

USR[n] (class 0A): far call to DEF USR table 14AE+4n (DEF USRn = addr stores {addr,
[0750]}; 2288 checks the address range). DEF SEG without argument = [1404] (as coded at
76D3; inferred meaning: BASIC memory top).

---------------------------------------------------------------------------------------
#### 8. Software interrupts used by the core (other agents' areas)
INT 83h event poll (14AE), INT 84h INPUT line read (0493), INT 86h line editor (0438),
INT 87h (pause handling 14EA), INT 9Ah light pen, INT 9Fh, INT C1h, INT C6h (disk BASIC
services, DI = function number), INT C7h, INT CFh (MON). Vectors are installed by the
ROM BASIC itself (0E12, inferred).

#### 9. Open points
- Exact shift-JIS handling inside strings in 2210/9C71 (only ESC K/ESC H checked).
- Region A (label) entry key layout is inferred from A530/A294.
- 80E6 scaling routine (8394/836D/834E) for very large/small numbers not traced
  digit-by-digit; transcendental algorithms (SIN/LOG/EXP...) not analysed.
- Nothing was run: RND sequence, "OV"/"/0" warnings, 6-digit single output should be
  checked against real hardware or an emulator before relying on them.

## Appendix B: Screen, keyboard, graphics, sound, devices

Source: `rom/BIOS.ROM` (file offset = linear - E8000h). Addresses below are `E800:xxxx` offsets unless
written as `seg:off`. Work area variables are offsets in DS = SS = 0060h (linear 600h + offset).
"(verified)" = read in the code; "(inferred)" = my interpretation, not checked against hardware/docs.

Helper files made during the analysis: `n88/io/functab.txt` (function-token dispatch table),
`n88/io/f320.lst` (listing of the console module), `n88/io/r.sh` (compact range listing).

---------------------------------------------------------------------------------------------------

#### 0. Overall structure

##### 0.1 Extension modules and the INT vectors they install (verified)

ROM BASIC init (0E12) fills INT 80h-FFh with `E800:11C0` (IRET), then sets
INT C4h = E800:118C (internal service dispatch, DI = function, table at 1275h),
INT C5h = E800:1169 (event poll entry: INT 83h + dispatch if [44A] bit 15),
INT C6h = E800:115F (default = error 21h; disk BASIC replaces it),
INT CDh offset = 6E9Ch, and saves SS (0060h) at 0:05FE (the console module reloads DS from there
inside hardware-key handlers). Then it loads module headers with the loader at 119F:

    header: word count, word (unused), count x { word int_number, word offset }

The loader sets the vector segment to the module segment (BP). F520 is loaded through the alternate
entry 11A1 which does not reload BP, so its vectors get segment **F320** (F320:2014 = F520:0014, the
same linear address).

| module | file off | INT -> handler (seg:off = E800 offset) | role |
|---|---|---|---|
| F320 | B200 | 05 C475, 06 CF1E, 80 BE0A, 81 CCA3*, 82 CBD8, 83 BDE5, 84 B47E, 85 B4AE, 86 B49E, 87 B8AF, 88 B910, 89 B281, 8A C629, 8B C4E8, 8C BECF, 94 C554, 95 C58C, 96 C5C1, 97 B48E, 98 CB1A, 99 B32D, 9A CB71, 9B C5E8, 9C C616, 9D C642, 9E C653, 9F D19B | console driver: text VRAM, cursor, scrolling, screen editor, keyboard, function keys, events, beep |
| F320 (from F520 table) | D200 | CB D214, CC D222, C1 F3DC, C2 F322 | CB/CC: far calls to FFFF:2014 / FFFF:409F after a check at D243 (optional kanji/extension ROM; inferred); C1/C2: line-buffer <-> VRAM-word conversion (kanji) |
| F758 | F580 | CF F588 | prints "Feature not available" (used by MON) |
| F990 | 11900 | A0-AF, CE (F990:0048 ...) | graphics LIO (GINIT..GPOINT2) |
| FD20 | 15200 | C0 FD20:0008 | screen hard copy to printer (COPY statement, COPY key) |

\* The table entry for INT 81h is F320:1AA2 = E800:CCA2, which is an IRET byte; the real routine
(cursor update) starts at CCA3 and is also called directly. So in this ROM INT 81h itself is a no-op
(verified); callers that want the hardware cursor updated rely on the editor calling CCA3.

Other INTs used: INT 18h (CRT/keyboard BIOS, few calls), INT 1Ah (printer and cassette BIOS),
INT 19h (RS-232C, COM device and TERM), INT 1Ch (calendar / interval timer), INT C0h (hard copy),
INT C6h (disk BASIC hook: many "disk" statements and also DRAW, ATTR$, KPLOAD, kanji functions),
INT C7h (ROLL key in EDIT mode, default IRET), INT CFh (MON).

##### 0.2 Console work area (DS=0060h) (verified unless noted)

| var | meaning |
|---|---|
| 0000.. | scratch word buffer: text to display as 16-bit VRAM codes (INT C2 output, INT 89h input) |
| 0202 ([1406]) | byte line buffer (statement text, input line); 0300 limit |
| 0314 + 4*row | per text row (25 rows, until 0378): word = VRAM offset (row*0A0h, fixed), byte +2 = attribute OR mask for the row (INT 94h), byte +3 = line flags: bit7 = this row continues on the next row (logical line link), bit6 = set by LF (0Ah) output, others initialised to 3Fh |
| 0378 + 18*k | function key k+1 (k=0..9): byte 0 = mode (80h = expand string, 40h = trap ON -> event, 20h = trap stopped), byte 1 = length (max 15), bytes 2..17 = text (16 chars, space padded) |
| 042C | screen lines (25 or 20) |
| 042E | screen columns (80 or 40) |
| 0430 / 0432 | top / bottom row of the scroll window (CONSOLE) |
| 0434 | blank character used for clears (20h) |
| 0436 / 0438 | cursor row / column (CSRLIN / POS) |
| 043A | current text attribute (COLOR function code converted, see 1.6) |
| 043E..0444 | rectangle (y1,x1,y2,x2) for INT 95h (COLOR@) |
| 0448 | console flags word: 8000h cursor visible (LOCATE ,,1), 4000h function-key line shown, 2000h colour switch (CONSOLE 4th arg), 1000h COPY key enabled, 0800h EDIT/listing mode (ROLL/CLS end the editor), 0400h set by INT 9Fh in that mode, 0080h control codes are interpreted (set at init; low byte also passed as DL "ESC pause disabled" flag to the key pump) |
| 044A | pending event bits (see 2.4) |
| 044C | editor exit reasons: 8000h ROLL UP, 4000h ROLL DOWN, 2000h CLS key (only in 0800h mode); [44D] 20h/C0h tested by the dispatcher |
| 044E | HELP trap state mirror (80h OFF, 40h ON, 20h STOP); [44F] bit7 = Ctrl+C disabled |
| 0450 | SHIFT/CTRL state captured when STOP was pressed (0:053A & 11h) |
| 0452 | STOP trap mode: 40h normal, 20h STOP-stopped |
| 0454 / 0456 | light pen x / y (PEN(1), PEN(2)) |
| 045C / 045E | input destination pointer / remaining byte count (editor read-back, INT 87h) |
| 0460 | last column (79 or 39) |
| 0462 / 0464 | editor cursor row / column while editing |
| 0466 / 0468 | input field start / end column on the input start row (INPUT prompt exclusion) |
| 046E / 0470 / 0472 | BASIC key buffer read ptr / write ptr / count; ring 04E0-04FF (32 bytes, max 31 used) |
| 0474 | editor mode: 0001 insert, 0002 80-column mode (clear = 40 col), 0004 hex JIS-code entry active, 0008 INT 86h, 0010 INT 84h, 0020 INT 85h (timeout), 0040 INT 97h (KINPUT), 0080 input-field mode, 1000 timer wrap flag |
| 0476 / 047C | event bits collected by the key pump / hardware handlers; OR-ed into [44A] by INT 83h |
| 047A | ON TIME$ countdown (number of interval timer expiries left) |
| 047E | editor result: bit0 (line was truncated/empty, see 1.9), bit1 timeout, bit2 abort/overflow |
| 047F | attribute used for clearing (set by CLS / INT 98h from [43A]) |
| 0482 | blank word for clearing (copy of [434]) |
| 0484 | row of the function-key line (= lines - 1) |
| 048C bit0 | SHIFT state shown in the 40-column function-key line |
| 0490 / 0492 | hex code entry: digit count / accumulated value |
| 0494 / 0496 / 0498 | INPUT WAIT: reload count / next timer target / remaining count |
| 1412 | text VRAM segment = A000h; 1410 = string segment |
| 15A8 / 15AA | CONSOLE scroll start / end as given by the user |
| 1620.. | CONSOLE parameter scratch; 1664 LOCATE x scratch |
| 0620.. | LIO work area (screen mode 620, active page 621, plane 622, fg 623, bg 624, palette table 626-62D, view x1 62E, y1 630, x2 632, y2 634) - same layout as DOSBox-X `LIOWORK` |
| 0A08 | LIO palette mode (0 digital 8, 1 analog 8, 2 analog 16) |
| 14ED | WINDOW active; 14EE..14FD window floats (x1,y1,x2,y2, MBF single); 1502/1506 scale factors |
| 14FE / 1500 | last graphics point (physical, view-relative origin added) |
| 1588 / 158C | last point as window coordinates (floats) - POINT(0/1) |
| 150A.. | LIO parameter block built by every graphics statement |
| 15E8 | palette mode copy; 15E9 = 0:054C & 5 (bit0 analog colour available, bit2 16-colour board) |
| 15EE / 15EF | SCREEN: max active-page code and display-page mask (3F0F / 0F05 / 1F0B chosen at init from 0:054C and 0:0500) |
| 1840 | PRINT device: 4 screen, 3 printer (LPRINT), FFh file |
| 1842 / 1844 / 1846 | PRINT output buffer / line width / start column of the last 14-column zone |
| 153A | WIDTH LPRINT (FFh = no wrap); 1542 = LPOS column |
| 154B bit0 | screen output suppressed (toggled by the 0400h event = Ctrl+O, inferred) |
| 154C / 154D | output echo/redirect state (154D: 0 none, 1 screen, >1 screen via INT C2 + INT CCh) |
| 0702.. | trap table, 4 bytes per event: byte state (80h OFF, 40h ON, 20h STOP; bit0 = handler active), byte 1 = pending, word = GOSUB target. 0702 STOP, 0706-072D KEY(1..10), 072E HELP, 0732 TIME$, 0736 PEN, 073A-0745 COM(1..3) |

##### 0.3 Text VRAM conventions used by the console module (verified)

* ES = A000h. Character word at A000:off, attribute byte at A000:off+2000h.
* Address of (row, col): `[0314+4*row] + col*2` in 80-column mode, `+ col*4` in 40-column mode
  (40-column mode uses every other cell). Writing a cell stores the code word and
  `attr | rowmask(byte +2 of the row entry)`.
* Clearing a row: 80 words of `[482]` (blank) and 80 attribute bytes of `[47F]` (the whole 160-byte
  row is cleared even in 40-column mode). The row's +2 mask is reset to 0 and its flags to 3Fh.
* Hardware cursor: written directly to the text GDC: wait for status bit 2 (FIFO empty) at port 60h,
  command 49h (CSRW) to port 62h, then the word address (offset/2) as two parameter bytes to 60h
  (with dummy `out 5Fh` delays). Cursor shown with INT 18h AH=11h, hidden with AH=12h (CCBB).
  Cursor position is pushed to the GDC only when the editor runs or INT 81h/CCA3 is used.
* Scrolling is a memory copy of whole rows (text + attribute planes) inside the scroll window,
  not a GDC start-address change: up = C87D (copy row r+1 -> r, clear bottom row), down = CF4C/CAA6.
  The row flag bytes are shifted with the text.
* Kanji: a full-width character occupies two cells: left cell word = (JIS1-20h) | (JIS2<<8), right
  cell the same with bit 7 of the second byte set (0x8000 in the word); see 1.10.
* Line feed / wrap is tracked by the row flags: when output passes the last column the row gets
  flag 80h ("continued"), and a logical line is the run of rows linked by bit 7 (C34E finds the
  first row, C36B the last row, stopping at the function-key row).

---------------------------------------------------------------------------------------------------

#### 1. Console / text

##### 1.1 Output pipeline (verified)

PRINT / statement output builds bytes in the line buffer [1406]=0202h and calls `4B4` (CX bytes):

1. If [154C] = 0 and [154B] bit0 clear (not suppressed): INT C2h then INT 89h.
2. INT C2h (F322): converts CX bytes at 0060:0202 into 16-bit VRAM codes at 0060:0000, returns CX =
   byte length of the word string. Plain bytes -> `00xx`. The sequence `ESC K` (1Bh 4Bh) switches to
   kanji mode until `ESC H` (1Bh 48h) / end: each pair of bytes is a JIS code. Pairs whose first byte
   is 29h-2Bh (JIS rows 09-0Bh) give one cell `(b1-20h, b2)`; other pairs give two cells (left, and
   right with b2|80h, after an internal swap/convert at F4F2). A pair with first byte 00h means a
   1-byte character inside kanji mode: 20h-7Fh -> `(09h, ch)`, A0h-DFh -> `(0Ah, ch-80h)`,
   other -> 210Bh (replacement). So BASIC strings hold kanji as **ESC K + JIS pairs + ESC H**.
3. INT 89h (B281): DS:0..CX = word string, ES = text VRAM. For each word: if < 20h and in the
   control table at F320:00FD (B2FD) the handler runs, otherwise the character is written (BD84
   fixes a kanji half that would be split, C7F8 writes and advances).
   If a control code is not in the table and [448] bit 0080h is set it is ignored, otherwise its
   glyph is displayed. INT 99h (B32D) is the same loop without control processing (raw glyphs:
   used by KEY LIST).

Control codes handled by INT 89h (table B2FD -> handlers):

| code | handler | action (verified) |
|---|---|---|
| 07 BEL | C681 | buzzer on (port 37h <- 06h), wait 2 x 0.1 s using the timestamp counter (port 5Eh word, 78h units; inferred 0.1 s each), buzzer off (37h <- 07h) |
| 08 BS | C97A | if [448]&80h: cursor left (wrapping to the end of the previous row, not above the window top) else glyph |
| 09 HT | C6C8 | write blanks with the current attribute up to the next multiple of 8 (capped at the last column); cursor ends there |
| 0A LF | C703 | row flags |= C0h (continued), column 0, next row; scroll the window if at its bottom |
| 0B VT/HOME | C75F | cursor to (window top, 0) |
| 0C FF/CLS | C766 | clear rows [430]..[432] (window) if [448]&80h, else rows 0..24; [482]=[434], [47F]=attribute; redraw the function-key line; cursor to (window top, 0) |
| 0D CR | C726 | clear the row's continuation flags (end of logical line), column 0; if the next word is 0Ah it is consumed and the cursor moves down (scrolling at the bottom) - so CR LF is one newline |
| 19h | C98A | if [448]&80h: the next word is written literally (escape), else glyph |
| 1C | C7C2 | cursor right; past the last column -> column 0 of the next row (scrolls at the bottom) |
| 1D | C7E0 | cursor left (wraps up to the previous row end, stops at the window top) |
| 1E | C7A6 | cursor up (stops at the window top) |
| 1F | C7B3 | cursor down (stops at the window bottom, no scroll) |

Normal characters (C94F): advance; after the last column mark the row as continued (flag 80h),
go to the next row, scrolling the window up if the cursor was on the bottom window row.

##### 1.2 PRINT (06B1; LPRINT 06AA) (verified)

* `#n` -> file. `USING` (token DCh) -> format engine (far call through E800:0AB0 to F8F0:023E,
  file offset 1113E; AL=0 init, 1/2 per item). Items separated by `;` (nothing) or `,` (zone).
* Output width [1844]: screen = [42E] (80/40), LPRINT = [153A], file = per-file width (default 256).
  Zones are 14 columns: [1846] = largest multiple of 14 below the width.
* `,` (095E): if current column >= [1846] -> newline, else pad spaces to the next multiple of 14.
* Numbers: converted by 870C (leading space for positive numbers) and a **trailing space is
  appended**. Before an item is output (0A2E): if (column + length > width) and the item is a
  **number** (strings are exempt), not USING, not a file, and (for the printer) width != 255,
  a CR LF is issued first. Strings are not pre-wrapped; they wrap at the screen edge in INT 89h.
* `TAB(n)` (0880): n<0 -> 0; n is reduced modulo the width (n - k*width, exact multiple gives 0);
  if n < current column -> newline, then n spaces; else spaces up to column n.
* `SPC(n)` (0902): n<0 -> 0, reduced modulo width, then n spaces (no newline).
* End of statement without `;`/`,` -> CR LF (0A63, 0Dh 0Ah through the device routine). On the
  screen that is INT 89h CR+LF = end logical line + next row (scrolling).
* Current column for the screen is [438]; for the printer [1542] (LPOS).
* PRINT USING format characters (parser at F760:1CE0, f760.lst): `_` literal next char, `!` first
  character, `&  &` (ampersands enclosing spaces) fixed-length string field, `@` whole string,
  `#` digit, `.` decimal point, `,` thousands separator (before the point), leading `+`, trailing
  `+`/`-`, `**` asterisk fill, `\\` (0x5C, the yen sign on PC-98) floating currency, `**\` both,
  `^^^^` exponent (exactly four). Same meaning as Microsoft BASIC with `&..&` instead of `\..\`
  and `\` as currency (inferred from the parser structure; output code not traced).

##### 1.3 CLS (3115) (verified)

`CLS [n]`, n = 1..3 (default 1), else Illegal function call.
* bit 1 (n=1 or 3): text: outputs word 000Ch through INT 89h (see 0C above: clears the window or the
  whole screen, uses [43A] as clear attribute, redraws the function-key line, homes the cursor).
* n=2 or 3: graphics: INT A5h (LIO GCLS) with ES:BX=0060:150A.

##### 1.4 LOCATE (52B0) (verified)

`LOCATE [x][,[y][,cursor]]`: at least one argument required (else Missing operand, error 16h).
x omitted -> **0**; y omitted -> current row. Values are **clamped** (x to columns-1, y to
lines-1), no error. cursor: 0 -> [448] bit 8000h clear (cursor hidden while the editor waits),
1 -> set, >1 ignored. Only [436]/[438] are changed; the hardware cursor follows at the next input.

##### 1.5 CONSOLE (5188) (verified)

`CONSOLE [start],[lines],[fkey],[colour]` (each optional; defaults from current state: start =
[15A8], lines = [15AA]+1-start, fkey = [448]&4000h, colour = [448]&2000h).
* lines must be 1..25 (else Illegal function call); end = start + lines, clipped to [42C];
  start+1 > [42C] -> Illegal function call; if end < start+1 the start becomes 0.
* [15A8] = start, [15AA] = end-1.
* fkey != 0 -> function-key line on (4000h); then the window must leave the last row free:
  if end >= lines then end-1 (and start-1 if needed).
* colour switch (2000h) = 4th argument != 0. When it changes: switch -> 1: [43A] = ([43A] & E0h) | 1
  (keep colour, visible, no effects); switch -> 0: [43A] = default attribute 226F (E1h white, or 81h
  green if bit 6 of the memory switch byte at A000:3FEA is set). Then INT 98h (clear text screen,
  home, redraw keys).
* fkey changed: INT 9Dh (redraw); if turned off, INT 9Ch clears row lines-1.
* [430] = start, [432] = end-1.
The colour switch also selects how COLOR's function code is mapped (1.6) and therefore means
"colour display" (1) vs "monochrome attribute" (0) mode (inferred meaning, mapping verified).

##### 1.6 COLOR - text part (2FDE, attribute mapping 6734) (verified)

`COLOR [function],[bg],[border],[fg],[palette-mode]` (graphics parts in 3.3). The function code
(0-7, 0-15 not allowed) becomes the text attribute [43A] via 6734:
* colour mode ([448]&2000h): `attr = (code << 5) | 1` - code = GRB colour (0 black, 1 blue, 2 red,
  3 magenta, 4 green, 5 cyan, 6 yellow, 7 white), visible, no effects.
* monochrome mode: `a = code | 80h`; if current [43A] has bit 5 (white) `a |= 60h`; if bit0 set
  then clear bit1; finally `a ^= 1`. So bit0 of the code = secret (invisible), bit1 = blink
  (ignored when secret), bit2 = reverse; the colour stays green or white.
PC-98 attribute bits: 0 visible(ST), 1 blink, 2 reverse, 3 underline, 4 vertical line/semigraphic,
5-7 colour G R B (bit5 B, bit6 R, bit7 G).
`COLOR@ (x1,y1)-(x2,y2)[,code]` (6695): rectangle in character cells (checked < columns/lines,
corners sorted), code 0-7 default 7, mapped like above, applied with INT 95h to every cell in the
rectangle (characters kept). `COLOR =(pal,colour)` sets a palette (3.3).

##### 1.7 WIDTH (541D) (verified)

* `WIDTH cols[,lines]`: cols must be 80 or 40, lines 25 or 20 (else Illegal function call).
  Stores [42E]/[42C], INT 82h, cursor (0,0), window = whole screen (bottom = lines-2 if the key
  line is on), [15A8]=0, [15AA]=lines-1, INT 81h.
* INT 82h (CBD8): [484]=[432]=lines-1, [430]=0; 474 bit 2 set for 80 columns (>=48h); INT 18h
  AH=0Dh (text off); INT 18h AH=0Ah with AL = (20-line?1:0) | (40-col?2:0) | 4 (bit 2 = simple
  graphics instead of vertical line attribute); clear screen (C766 with [43A]); INT 18h AH=0Ch
  (text on). (A GDC reprogramming block for 72/36-column widths at CC2F is jumped over: dead
  code; the function-key layout code still has cases for widths 72 and 36.)
* `WIDTH LPRINT n` -> [153A] (0 -> 256); `WIDTH #f,n` / `WIDTH "dev",n` -> file/device widths
  (153A..1540).
* Initial size from 0:05C0: bit3 -> 20 lines, bit2 -> 40 columns (10E0).

##### 1.8 CSRLIN, POS, function key line, KEY (verified)

* `CSRLIN` (666A) = [436]. `POS(x)` (6670) = [438] (argument parsed and ignored).
* Function-key line (B374, drawn by INT 9Dh / B449 when [448]&4000h): row [484]. Each key shows the
  first 6 characters of its text in reverse video (attribute ([47F]&E0h)|1|4) preceded by a
  non-reverse blank:
  * 80 columns: keys 1-5 starting at column 3 (blank 3, key1 4-9, blank 10, key2 11-16 ... key5
    32-37, blank 38), keys 6-10 starting at column 41 (key6 42-47 ... key10 70-75, blank 76).
  * 40 columns: one group at column 2 showing keys 1-5, or keys 6-10 while SHIFT is held
    (0:053A bit0; the key pump redraws when it changes).
  * Control characters (e.g. the CR in "run"+CR) are displayed as their glyphs.
* Default key texts (copied from E800:11C1, 10 x 18 bytes, to 0378): F1 `load "`, F2 `auto `,
  F3 `go to `, F4 `list `, F5 `run`+CR, F6 `save "`, F7 `key `, F8 `print `, F9 `edit .`+CR,
  F10 `cont`+CR. All mode 80h (expand).
* `KEY n,str$` (25F2/6637): n 1..10; string truncated to 15 bytes, stored with length, padded with
  spaces; INT 9Dh redraws the line.
* `KEY LIST` (65F0): 5 lines, each = key k text padded to 16 columns + key k+5 text, output raw
  through INT C2h + INT 99h (control codes shown as glyphs), INT 8Ch newline.
* `KEY ON|OFF|STOP` (no parenthesis) sets the trap state of all 10 keys; `KEY(n) ON|OFF|STOP` one
  key. (Display of the key line is only controlled by CONSOLE in this ROM.) After setting, the key
  mode bytes are resynchronised: trap ON with a GOSUB line -> 40h, ON without line -> 20h,
  OFF -> 80h (the string is expanded again), STOP -> 20h. Before every keyboard read in a program
  (45CA) the same sync runs; in direct mode a key in mode 40h is switched to 20h.

##### 1.9 Screen editor (INPUT, LINE INPUT, direct mode, KINPUT)

Entry points (all ES = A000h): INT 86h = direct-mode command line ([1428]=2, called at 0438),
INT 84h = INPUT/LINE INPUT ([1428]=1, at 0493), INT 85h = INPUT WAIT (timeout in DX, at 68AE),
INT 97h = KINPUT (at 04A6). They set a bit in [474] and run the common loop B4BE:

* All modes except INT 86h set 474 bit 0080h ("input field"): the read-back starts at the column
  where the cursor was when input began ([466]) and ends at [468] on that row, so a prompt printed
  before the input is not returned; the previous row's continuation flags are cleared so the input
  starts a new logical line. INT 86h reads the whole logical line under the cursor.
* Loop: show cursor (CCA3: GDC CSRW + INT 18h AH=11h), pump the keyboard (BC0C), stop if events are
  pending ([476] -> OR into [44A]; the editor returns so the interpreter can dispatch), else fetch
  a key from the BASIC key buffer. INT 85h: each 0.1 s tick (inferred) decrements the count; reaching
  zero returns with [47E] bit1 (timeout); any key reloads the count.
* Key codes after translation (2.2) are looked up first in the editing table (F320:066A, B86A ->
  handlers at B87B), then in the terminating table (B89D -> B8A3):

| code (key) | action (verified) |
|---|---|
| 02 Ctrl+B | cursor to the start of the previous word (word chars: 0-9 A-Z a-z, kana A1-DF, kanji; C436) |
| 04 Ctrl+D | delete characters at the cursor up to the next word boundary |
| 05 Ctrl+E | erase from the cursor to the end of the logical line (blank + attr [47F], clear links) |
| 06 Ctrl+F, 0E Ctrl+N | cursor to the start of the next word |
| 07 Ctrl+G | beep (same as output 07) |
| 08 BS, 7F DEL | **same handler** (BEF2): delete the character left of the cursor, shifting the rest of the logical line left; kanji-aware (removes both cells). (The DEL key is translated to 7Fh, so in this ROM DEL behaves like BS - verified from the table, surprising) |
| 09 TAB | blanks to the next 8-column stop, honouring insert mode (B948) |
| 0B HOME (scan >= 9Ch except A5h/B5h) | cursor to window top-left |
| 12 Ctrl+R / INS | toggle insert mode (474 bit0); no cursor shape change |
| 15 Ctrl+U | erase the whole logical line, cursor to its start |
| 18 Ctrl+X | cursor to the end of the logical line (after the last non-blank) |
| 1C/1D/1E/1F arrows | cursor right/left/up/down (right wraps to next row and scrolls at the bottom; up/down stop at the window); **every cursor key cancels insert mode** |
| 0A Ctrl+J / LF | insert mode off: mark the row continued, go to next row (scroll); insert mode on: split the line (open a new row, BACC) |
| 0C CLR (HOME/CLR scan 3Eh) | clear screen (C01F); in EDIT mode ([448]&0800h) it then also ends input with [44C]|=2000h |
| 0D RETURN | end input: copy the logical line (CCDB) |
| F8 ROLL UP | scroll the window up one row (C291), cursor to column 0 below the logical line of the last row with text at or above the second-last window row (the window scrolls once more if that is the bottom row; no text: window top); in EDIT mode instead (no scroll) end input with [44C]|=8000h |
| F9 ROLL DOWN | scroll down one row (CF93), cursor to top-left; in EDIT mode instead (no scroll) end input with [44C]|=4000h |
| FA (scan B5h when [448]&80h) | toggle hex JIS-code entry: the next 4 hex digits (0-9 A-F a-f) form a JIS code; 2121h-7E7Eh inserts that kanji (two cells unless rows 09-0Bh), 00xx inserts an ANK char (20h-7Eh, A0h-DFh as 0Ah-row), anything else = error beep. Not available under KINPUT (474 bit 0040h) |
| other < 20h | ignored; >= 20h inserted/overwritten at the cursor (B990 -> BB8A: insert shifts the logical line right, extending onto a new continued row and scrolling if needed; in overwrite mode writes and advances) |

  Error beep (B65E): two short buzzer pulses (busy-wait loops, no timer).
* Read-back (CCDB/CD50/CDB7): from the start position to the last non-blank cell of the logical
  line (trailing blanks dropped; a cell whose attribute has bit4 set counts as non-blank but is
  returned as a space). Words go to the buffer at [45C] (capacity 1FEh bytes); a cell containing
  87h after a kanji left half is merged. CR (0Dh) and LF (0Ah) words are appended; [47E] bit0 is set
  when the line was truncated (inferred). The caller converts the words back to bytes with INT C1h
  AH=0 (F3DC): JIS words become `ESC K` .. `ESC H` sequences in 0060:0202 (max 256 chars / 0300h),
  CR LF handling for direct mode.
* On return the cursor is put after the logical line (BBD2: next row, scrolling once or twice).
* Return AL = [47E]; bit2 makes the caller raise error 4Ah.

##### 1.10 Kanji display rules (partly verified)

* BD84 (before writing an ANK char): if the cell to the left holds a full-width left half (code
  word with AH != 0 and not one of the 1-cell rows 09h,0Ah,0Bh,0Ch-0Fh,56h,57h,59h-5Ch) it is
  replaced by 0087h, so a half-overwritten kanji leaves a placeholder.
* C7F8 (write): a word with bit 15 set (right half) is only written as is for rows 0Ch-0Fh, 56h,
  57h, 59h-5Ch; otherwise 0087h is written (meaning of these rows not checked).
* No special handling was found for a full-width character starting in the last column (the two
  halves end up on consecutive rows) - not verified on hardware.

---------------------------------------------------------------------------------------------------

#### 2. Keyboard and events

##### 2.1 Key pump (BC0C) (verified)

BASIC does **not** use INT 18h AH=00h. The pump reads the BIOS key ring buffer directly with
interrupts off: 0:0524 = read pointer (0502h-0520h words, wraps to 0502h), 0:0528 = count; each word
= scan code (AH) and character (AL). Per key:
* AL = 0 and scan 62h-8Bh (F1-F10, SHIFT+F1-F10): function key k = (scan & 0Fh) - 2 (BCA8).
  Key mode byte bit7 set -> its text bytes are pushed into the BASIC key buffer (via CE76);
  otherwise the event bit from table F320:0B05 (F1=0200h, F2=0100h, ... F10=0001h) is OR-ed into
  [476] (mode bit6 = trap ON) or [47C] (stopped).
* everything else -> BD19 translation (2.2) -> CE76.
After the loop, if [448]&4000h and the SHIFT bit (0:053A bit0) differs from [48C] bit0, the function
key line is redrawn (40-column layout depends on it).

INT 9Eh (C653) flushes both the BIOS buffer (0:0524=0:0526=0502h, 0:0528=0) and the BASIC buffer.

##### 2.2 Key translation (BD19) (verified)

* AL >= 20h: as is (including kana, graphic characters).
* AL = 1Bh: kept only when the scan code is not 1Bh (ESC key kept; Ctrl+[ dropped).
* AL = 1Ch-1Fh: dropped. AL = 12h: becomes FBh when [451] bit7 is set (else 12h).
* other AL 01h-1Ah: as is (Ctrl+letters).
* AL = 0: scan 35h (XFER) and 51h (NFER) dropped; scan < 35h -> 00h pushed; scan 36h-3Fh via
  table F320:0B7A: 36h ROLL UP -> F8h, 37h ROLL DOWN -> F9h, 38h INS -> 12h, 39h DEL -> 7Fh,
  3Ah up -> 1Eh, 3Bh left -> 1Dh, 3Ch right -> 1Ch, 3Dh down -> 1Fh, 3Eh HOME/CLR -> 0Ch,
  3Fh HELP -> 01h; scan 92h-9Bh and A5h dropped; B5h -> FAh if [448]&80h else dropped;
  other scans >= 9Ch -> 0Bh (HOME). (Scans 40h-91h not covered by the 10-byte table would read
  code bytes; the BIOS presumably never delivers them with AL=0.)

##### 2.3 CE76: key -> BASIC buffer or event (verified)

DL/DH come from the caller (INT 83h passes DL=[448] low byte, DH=0; the editor and INT 87h/88h
pass 80h/80h which disables the Ctrl+S/ESC/Ctrl+O actions).
* 03h (Ctrl+C): unless [44F] bit7: flush buffer, event 8000h ([47C] if [452]=20h else [476]).
* 01h (HELP): unless HELP OFF ([44E]&80h, then 01h is stored as a key): flush, event 4000h
  ([476] if HELP ON else [47C]).
* 13h (Ctrl+S) if DH bit7 clear, 1Bh (ESC) if DL bit7 clear: flush, event 2000h (pause).
* 0Fh (Ctrl+O) if DH bit7 clear: flush, event 0400h (toggles screen output suppression, prints
  message at E800:0C13; inferred).
* otherwise stored in the 32-byte ring (dropped when 31 bytes are waiting).

INT 06h (STOP key, called by the BIOS keyboard IRQ, CF1E): [450] |= SHIFT/CTRL state, event 8000h
([47C] if [452]=20h else [476]), flush the BASIC key buffer.
INT 05h (COPY key, C475): if [448]&1000h: INT C0h with AH = 1 (CTRL+COPY), 2 (GRPH+COPY), 3 (COPY,
25 lines) or 4 (COPY, 20 lines).

##### 2.4 Events and ON ... GOSUB (verified)

INT 83h (BDE5) = pump the keyboard (DL=[448] low) and move [476]|[47C] into [44A].
The interpreter polls via INT C5h / 117B / 14AE. Event bits in [44A] and handlers (table 153E):

| bit | source | handler | trap entry |
|---|---|---|---|
| 8000h | STOP key / Ctrl+C | 155E: ON STOP GOSUB if armed, else "Break" (direct-mode input: new prompt) | 0702 |
| 4000h | HELP key | 1628 | 072E |
| 2000h | Ctrl+S (ESC) pause | 14DA: INT 87h for one key (CX=2) with the cursor flag cleared, then re-poll | - |
| 1000h | ON TIME$ countdown expired | 14F7 | 0732 |
| 0800h | - | (151A, EDIT-mode ROLL/CLS follow-up: [44D]&20h leaves EDIT mode, &C0h calls INT C7h) | - |
| 0400h | Ctrl+O | 165D: toggle [154B] bit0 + message | - |
| 0200h..0001h | F1..F10 (trap mode) | 1671: KEY(n) GOSUB | 0706+4*(n-1) |

Trap entry handling (1739): taken only when state = 40h and a line is set; bit0 is set while the
handler runs. In STOP state (20h) the event stays pending (bit re-set) until KEY(n) ON.
`KEY/HELP/STOP/TIME$/PEN/COM ON|OFF|STOP` -> 2582: ON -> 40h, OFF -> 80h and pending cleared,
STOP -> 20h only if currently ON. `ON KEY GOSUB l1,..,l10`, `ON HELP/STOP/PEN/COM GOSUB`,
`ON TIME$="hh:mm:ss" GOSUB` (28B6): ON TIME$ computes the time until the target (7343) and starts
INT 96h: AL = number of 655.36 s periods, BX = first interval in 10 ms units (INT 1Ch AH=02h with
callback F320:12BA = C4BA, which re-arms with CX=0 and sets event 1000h when [47A] reaches 0;
inferred units). Target = now -> event bit set immediately.

##### 2.5 INKEY$, INPUT$ (verified)

* `INKEY$` (6398): 45CA sync, INT 88h (B910): pump keyboard (DL=DH=80h), return AL = next byte of
  the BASIC buffer or AH=FFh if empty. Result: 1-byte string or "". Function keys in string mode
  arrive as their text, one byte per call; cursor keys as 1Ch-1Fh, ROLL as F8h/F9h, HELP 01h, etc.
* `INPUT$(n)` from the keyboard (96BA -> 6893): INT 87h (B8AF) with CX = 2n: shows the cursor and
  stores n key words (no echo) at [45C]; returns early when an event is pending; then INT C1h AH=1
  converts n words to bytes. `INPUT$(n,#f)` reads a file.
* `KINPUT var` (96FF): INT 97h editor (kanji input mode).

---------------------------------------------------------------------------------------------------

#### 3. Graphics

##### 3.1 Calling convention (verified)

Every graphics statement fills a parameter block at 0060:150A, sets ES = SS (0060h), BX = 150Ah
(3A9D) and executes the LIO interrupt (DS = 0060h as always). On return AH = 0 or a BASIC error
number (5 = Illegal function call, 7 = Out of memory) which 3972 raises. The LIO keeps its state in
0060:0620 (DOSBox-X `LIOWORK`) and the palette mode in 0060:0A08, i.e. inside the BASIC work area.
Byte FFh in a parameter = "use default/unchanged". Init (1103): clears graphics VRAM planes
A800-B7FF (B, R, G), INT A0h (GINIT), WINDOW off, last point (0,0).

LIO interrupts (F990 module, offsets in F990): A0 GINIT 0048, A1 GSCREEN 0080, A2 GVIEW 0367,
A3 GCOLOR1 0501, A4 GCOLOR2 058F, A5 GCLS 05EF, A6 GPSET 06C2, A7 GLINE 06EA, A8 GCIRCLE 08C8,
A9 GPAINT1 0FD9, AA GPAINT2 10DD, AB GGET 11B3, AC GPUT1 14C0, AD GPUT2 19E9, AE GROLL 1B35,
AF GPOINT2 1EEC, CE 202D (not used by ROM BASIC). The LIO uses INT 18h AH>=40h (graphics BIOS,
F990:2C00 dispatcher) and draws into VRAM itself (see DOSBox-X pc98_lio.cpp for the algorithms).

##### 3.2 Coordinates (verified)

* Point parser 381E (PSET, LINE, CIRCLE, PAINT, POINT stmt): `[STEP](x,y)`; with STEP the value is
  added to the last point as floats (window units); if WINDOW is active the window -> view
  transform is applied (scale factors 1502/1506 = view size / window size, computed by 397C);
  then the view origin [62E]/[630] is added. Overflow -> error 6 (Overflow). No range check:
  clipping is the LIO's job. Last point stored in 14FE/1500 (physical) and 1588/158C (window).
* Point parser 3736 (GET@, PUT@): integers, STEP relative to the last point, view origin added,
  then **must lie inside the view** [62E..632] x [630..634] else Illegal function call.
* PAINT start point must also be inside the view (3AA3).
* WINDOW (353E): `WINDOW (wx1,wy1)-(wx2,wy2)` floats, requires wx1<wx2 and wy1<wy2; copies to
  14EE, computes scale, sets [14ED]=1. The transform uses (v - w1) * scale (the y axis is not
  flipped by the code I read; check 482C/4843 if exact rounding matters). SCREEN resets WINDOW.
* Default aspect for CIRCLE: 0.5 (MBF 00000080h) when screen mode < 2 (200 lines), 1.0 (81h)
  otherwise. Floats are Microsoft Binary Format singles; 2*pi constant at E800:0ADF.

##### 3.3 Statements (verified, block layouts relative to 150A)

* `SCREEN [mode][,[switch][,[active][,display]]]` (33B3) -> INT A1h: +0 mode 0-3, +1 switch 0-3,
  +2 active page (<= [15EE], special rules when [15EE]=5), +3 display mask (bits within [15EF]).
  Resets WINDOW and the last point; afterwards view vars are reloaded.
* `COLOR [f],[bg],[border],[fg],[pmode]` (2FDE) -> INT A3h (GCOLOR1): +0 function code (also sets
  the text attribute, 1.6), +1 background, +2 border, +3 foreground, +4 palette mode (0/1, 2 only
  with 16-colour hardware [15E9]&4; needs [15E9]&1). Colour values limited to 0-7 (0-15 in
  palette mode 2). `COLOR` alone with analog hardware re-sends the palette mode.
  `COLOR=(pal,colour)` (30F2) -> INT A4h (GCOLOR2): +0 palette, +1 colour (word, 0-0FFFh in analog
  mode: GRB nibbles).
* `CLS 2|3` -> INT A5h.
* `PSET/PRESET [STEP](x,y)[,pal]` (323F/3243) -> INT A6h with AH = 1 (PSET) / 2 (PRESET):
  +0 x, +2 y, +4 palette (FFh = foreground / background).
* `LINE [[STEP](x1,y1)]-[STEP](x2,y2)[,[pal][,[B|BF][,style|tile$]]]` (3152) -> INT A7h:
  +0 x1, +2 y1, +4 x2, +6 y2, +8 palette (FFh = fg), +9 type (0 line, 1 B, 2 BF), +0A switch
  (0 none, 1 numeric word at +0B = line style for lines/boxes or fill colour for BF, 2 tile string
  for BF: +0D length, +0E offset, +10 segment). First point omitted -> last point.
  `LINE INPUT` is detected here (token A7h after LINE).
* `CIRCLE [STEP](x,y),r[,[pal][,[start][,[end][,[ratio][,F[,pal|tile$]]]]]]` (2D98) -> INT A8h:
  +0 cx, +2 cy, +4 rx, +6 ry (r scaled by ratio and the window scale: ratio<1 -> rx=r, ry=r*ratio;
  else ry=r, rx=r/ratio), +8 palette, +9 flags (1 start given, 2 start negative = draw radius,
  4 end given, 8 end negative, 10h start==end mod 2*pi, 20h F fill, 40h tile string), +0A/+0C
  start point and +0E/+10 end point (cx + rx*cos a, cy - ry*sin a: angles are converted to points
  before the LIO call), +12 fill palette or tile length, +13/+15 tile pointer.
* `PAINT [STEP](x,y)[,pal|tile$][,border][,bgtile$]` (3274): numeric -> INT A9h: +0 x, +2 y,
  +4 paint palette, +5 border palette, +6 work end ([6AA]-100), +8 work start ([6A6]+2): **the free
  memory between variables and the stack is passed as the LIO work buffer**. Tile -> INT AAh:
  +0 x, +2 y, +4 0, +5 tile length, +6/+8 tile far pointer, +0A border, +0B bg tile length,
  +0C/+0E bg tile pointer, +10/+12 work area.
* `ROLL dy[,dx][,Y|N]` (3335) -> INT AEh: +0 dy (-399..399), +2 dx (-639..639), +4 = 1 for `Y`
  (clear the uncovered area; N = 0).
* `VIEW (x1,y1)-(x2,y2)[,fill][,border]` (347D) -> INT A2h: +0 x1, +2 y1, +4 x2, +6 y2 (x 0-639,
  y 0-199 for modes 0/1 else 0-399, x1<x2, y1<y2 strictly), +8 fill palette, +9 border palette
  (FFh none); recomputes the WINDOW scale if active.
* `GET@ (x1,y1)-[STEP](x2,y2),array` (35D0) -> INT ABh: +0..+6 corners, +8 array offset, +0A
  segment, +0C length in bytes. (`GET #` without @ -> file GET.)
* `PUT@ (x,y),array[,mode][,fg,bg]` (3637) -> INT ACh: +0 x, +2 y, +4 array off, +6 seg, +8 len,
  +0A mode, +0B colour switch (1 when fg,bg given), +0C fg, +0D bg.
  Mode tokens: PSET 0, PRESET 1, OR 2, AND 3, XOR 4; default 4 (XOR, as in Microsoft BASIC).
  `PUT@ (x,y),KANJI(code)[,mode][,fg,bg]` -> INT ADh (draws a kanji pattern; +4 = JIS code).
  The array format is the LIO GGET format (word width, word height, then plane data; see
  DOSBox-X PC98_BIOS_LIO_GGET) - not re-derived here.
* `POINT (x,y)` statement (FF02 -> 362E): only moves the last point.
* `DRAW` (3D86) = INT C6h function 33h: **not implemented in the ROM** (default INT C6h = error
  21h). The disk BASIC image n88/diskbasic.bin contains no LIO calls either (unverified whether
  it supports DRAW).

##### 3.4 Graphics functions (verified)

* `POINT(x,y)` (48E0): coordinates transformed like 381E, INT AFh (GPOINT2, block +0 x, +2 y),
  result AL sign-extended (palette, -1 outside); the last point is updated.
  `POINT(n)`: 0 = last x (window units), 1 = last y, 2 = last x physical, 3 = last y physical.
* `VIEW(n)` (4997): n 0-3 -> [62E+2n]. `WINDOW(n)` (49AC): window floats (view values if no WINDOW).
* `PEN(n)` (4A85): 0 -> -1 if a pen event is latched ([737] bit7) and PEN not OFF; 1 -> [454],
  2 -> [456]. INT 9Ah (pen read) always returns AH=0 in this ROM, so no pen events occur
  (the GDC light-pen code at CB74 is unreachable).

---------------------------------------------------------------------------------------------------

#### 4. Sound and other devices

* `BEEP` (5036): no argument -> outputs character 07h (0.2 s buzzer, see 1.1). `BEEP n`: n=0 ->
  INT 8Ah AH=0 (buzzer off), n!=0 -> INT 8Ah AH=1 (buzzer on, stays on). INT 8Ah writes port 37h
  (8255 port C bit 3: 06h = on, 07h = off). There is **no SOUND or PLAY** keyword in this ROM;
  PLAY/VOICE come from the sound board ROM's extension (Appendix D).
* `MOTOR [n]` (5063): cassette motor flag [1546]; switching on -> INT 1Ah AX=0280h, switching off
  -> INT 1Ah AH=01h AL=00h; no argument toggles. The cassette device code at 3E00-3F90 also uses
  INT 1Ah with [1546] (PC-9801 CMT BIOS; meaning of the function numbers inferred).
* `WAIT port,and[,xor]` (7481): loops `in al,dx` until ((value XOR xor) AND and) != 0 - no event
  polling (STOP cannot interrupt). `OUT port,val` (74B1): `out dx,al`. `INP(port)` (74C2):
  `in al,dx`. Ports are 16-bit.
* `TIME$` / `DATE$` (functions 6791 / 6757, statements 53A4 / 5349): INT 1Ch AH=00h reads 6 BCD
  bytes into 0060:1600 (year, month<<4 | weekday, day, hour, minute, second), AH=01h writes them.
  DATE$ returns "YY/MM/DD" (month high nibble is hex 1-C; 10-12 are A-C and are printed as 10-12);
  TIME$ returns "HH:MM:SS". Assignment needs an 8-character string with digits and `/` or `:`;
  checks: month <= 12, day <= 31 (BCD compare), hour <= 23, minute/second <= 59; the weekday nibble
  and the date (for TIME$) are kept from the current clock. `TIME$ ON|OFF|STOP` -> trap 0732.
* `COPY [n]` (7442): n 1-5 (default 3; 0 and 6 are illegal function calls) adjusted (+1 if bit2; +1 in 20-line mode when bit1 and
  bit0|bit2) -> INT C0h (FD20:0008, hard copy to the printer with ESC sequences).
* `LPRINT` / `LLIST`: per character (657E): column [1542], CR resets it; past WIDTH LPRINT (unless
  255) a CR LF (E800:0C08) is sent first; output through INT 1Ah AH=30h (ES:BX string, CX length),
  retried while AH is non-zero and not 3Eh, polling events between retries (so STOP works).
  `LPOS` = [1542].
* `COM ON|OFF|STOP` (257A): traps 073A.. (3 entries). `OPEN "COM:..."`, `TERM` (7074; error 36h if
  [1590] set) use INT 19h (RS-232C BIOS) at 40FD, 4228, D508, DFFE, F508 - not analysed in detail.
* `KANJI` statement token -> Syntax error (3C87). `KPLOAD` = INT C6h fn 32h, `SET` fn 2Ah,
  `ATTR$` fn 29h, `JIS$ KNJ$ KTYPE KLEN KMID$ KEXT$ KINSTR AKCNV$ KACNV$` = INT C6h (3D4A..3D7A):
  all need the disk BASIC extension.
* `MON` (2ABD) -> INT CFh -> "Feature not available".
* `HELP ON|OFF|STOP` (25A4) -> trap 072E and [44E]. `STOP ON|OFF|STOP` (1758/26CB) -> trap 0702,
  [452]=20h when stopped.
* SRQ CMD IRESET ISET POLL RBYTE WBYTE (GP-IB) -> 1789 = error 21h.

---------------------------------------------------------------------------------------------------

#### 5. Summary table

| keyword | handler | behaviour | BIOS / INT / ports |
|---|---|---|---|
| PRINT / ? | 06B1 | items, `;` `,` zones of 14, TAB/SPC, USING | INT C2h + INT 89h (F320) |
| LPRINT | 06AA | as PRINT to printer | INT 1Ah AH=30h |
| PRINT USING | far F8F0:023E | format engine | - |
| CLS | 3115 | 1 text, 2 graphics, 3 both | INT 89h (0Ch), INT A5h |
| LOCATE | 52B0 | clamp, cursor switch | work area only |
| CONSOLE | 5188 | scroll window, key line, colour switch | INT 98h, 9Ch, 9Dh |
| COLOR | 2FDE | text attribute + LIO colours | INT A3h, (95h for COLOR@), A4h for COLOR= |
| WIDTH | 541D | 80/40 x 25/20, LPRINT, files | INT 82h -> INT 18h AH=0Dh,0Ah,0Ch |
| KEY | 25F2 | define, LIST, ON/OFF/STOP | INT 9Dh, C2h, 99h, 8Ch |
| CSRLIN | 666A | [436] | - |
| POS | 6670 | [438] | - |
| INKEY$ | 6398 | 1 byte or "" | INT 88h |
| INPUT$ | 96BA/6893 | n keys without echo | INT 87h, C1h |
| INPUT / LINE INPUT | (9574) | screen editor | INT 84h, C1h; INPUT WAIT INT 85h |
| direct mode line | 0438 | screen editor | INT 86h, 9Fh, C1h |
| KINPUT | 96FF | kanji line input | INT 97h |
| BEEP | 5036 | 07h or buzzer on/off | INT 89h / INT 8Ah -> port 37h |
| MOTOR | 5063 | cassette motor | INT 1Ah |
| WAIT | 7481 | poll port | in |
| OUT / INP | 74B1 / 74C2 | port I/O | out / in |
| TIME$ / DATE$ | 2A65,53A4 / 5349; fn 6791 / 6757 | clock | INT 1Ch AH=0/1 |
| ON TIME$ | 28B6 | timed event | INT 96h -> INT 1Ch AH=2 |
| COPY | 7442 | hard copy | INT C0h |
| SCREEN | 33B3 | mode/pages | INT A1h |
| PSET / PRESET | 323F / 3243 | point | INT A6h AH=1/2 |
| LINE | 3152 | line/box/fill, style, tile | INT A7h |
| CIRCLE | 2D98 | circle/arc/ellipse/fill | INT A8h |
| PAINT | 3274 | flood fill, tiles | INT A9h / AAh |
| VIEW | 347D | viewport | INT A2h |
| WINDOW | 353E | world coordinates | (float math only) |
| ROLL | 3335 | scroll graphics | INT AEh |
| GET@ / PUT@ | 35D0 / 3637 | block transfer, PUT@ KANJI | INT ABh / ACh, ADh |
| POINT stmt / fn | 362E / 48E0 | move / read pixel | - / INT AFh |
| VIEW() WINDOW() | 4997 / 49AC | read back | - |
| PEN | 2699 / fn 4A85 | light pen (inactive) | INT 9Ah (always 0) |
| DRAW | 3D86 | not in ROM | INT C6h fn 33h |
| HELP | 25A4 | HELP key trap | - |
| STOP (ON/OFF) | 1758 | STOP key trap | - |
| COM | 257A | COM traps | - |
| TERM | 7074 | terminal mode | INT 19h |
| MON | 2ABD | not available | INT CFh |
| KANJI | 3C87 | syntax error | - |
| KPLOAD, ATTR$, SET, kanji functions | 3D8C, 4616, 4622, 3D4A.. | disk BASIC only | INT C6h |
| SRQ..WBYTE (GP-IB) | 1789 | error 21h | - |

##### 5.1 Console INT summary (F320 module)

| INT | entry | function |
|---|---|---|
| 80h | BE0A | init console vars, key buffer, row table (row*0A0h) |
| 81h | (CCA2 IRET) | no-op in this ROM (CCA3 = push cursor to GDC + INT 18h AH=11h if [448]&8000h) |
| 82h | CBD8 | set screen size from [42C]/[42E], clear, CRT mode |
| 83h | BDE5 | keyboard pump + collect events into [44A] |
| 84h/85h/86h/97h | B47E/B4AE/B49E/B48E | screen editor (INPUT / INPUT WAIT / direct / KINPUT) |
| 87h | B8AF | read CX/2 keys into [45C] (no echo), stops on events |
| 88h | B910 | get key: AL, AH=FFh if none |
| 89h | B281 | display word string DS:0..CX with control codes |
| 8Ah | C629 | buzzer AH bit0 on/off |
| 8Bh | C4E8 | scroll window: AH bit0=1 -> down AL rows, cursor home; 0 -> up AL rows and place the cursor below the last logical line |
| 8Ch | BECF | newline after the current logical line |
| 94h | C554 | set row AH line attribute mask AL&FEh and re-apply to the row |
| 95h | C58C | set attribute AL in the rectangle [43E..444] |
| 96h | C5C1 | start the ON TIME$ countdown (AL, BX) |
| 98h | CB1A | clear text screen with [43A], home, key line |
| 99h | B32D | display word string raw |
| 9Ah | CB71 | light pen read: returns AH=0 |
| 9Bh | C5E8 | end logical line, next row (scroll) |
| 9Ch | C616 | clear row DX with [47F] |
| 9Dh | C642 | redraw function-key line |
| 9Eh | C653 | flush keyboard buffers |
| 9Fh | D19B | AH=0: if [448]&0800h set 0400h |
| 05h / 06h | C475 / CF1E | COPY key / STOP key (called by the BIOS) |
| C1h / C2h | F3DC / F322 | VRAM words -> bytes (ESC K/H) / bytes -> VRAM words |

##### 5.2 Open points

* PRINT USING output details (rounding, `%` overflow) not traced, only the parser.
* Exact WINDOW transform (482C/4843) and whether y is flipped: not traced.
* INPUT statement prompt/redo logic (9574) belongs to the interpreter part; only the editor
  interface is described here.
* RS-232C device, TERM and cassette function numbers: only located.
* The timer units of INPUT WAIT, BEEP length and ON TIME$ depend on my reading of port 5Eh as the
  upper word of the 307.2 kHz timestamp counter (PC-9821/late PC-9801 hardware): inferred.

## Appendix C: ROM / DISK BASIC interface and the N88 disk file system

Material: `rom/BIOS.ROM` (E800 segment = ROM BASIC), `n88/diskbasic.bin` (24 KB module that the
molemole boot sector loads to 1000:0000), `n88/molemole.nfd`.
Listing addresses: `E800:xxxx` = ROM (rom/e800.lst). Module addresses are given as
`seg:off (file X)`; file offset = (seg-1000h)*16 + off, which is also the offset in n88/diskbasic.lst.
Helper scripts: `n88/work/r.sh` (print a listing range), `n88/work/nfd.py`, `n88/work/n88fs.py`
(N88 directory/FAT reader for NFD r0), `n88/scan/img.py` + `scan2.py` (image readers + scan),
`n88/work/main.bas.bin` (decoded main program of molemole), `n88/scan/gamepack_mod.bin`
(a newer 38 KB module, for comparison).

Tags: **[V]** = verified in code or on the disk image; **[I]** = inferred, not checked
in detail.

---------------------------------------------------------------------------------------------

#### 0. Corrections to the "known so far" list

* The boot sector does **not** write 0:0605h. It sets DS=0060h and does
  `mov byte [0505h],1`, i.e. **0060:0505 (linear 00B05h) = 01h** [V]. The ROM never reads
  0060:0505. Only the module's INT B4h init reads it (see 1.4).
* Module header layout [V] (E800:119F): `byte count`, `byte (ignored)`, `word (ignored by the
  installer)`, then count x {word INT number (low byte used), word offset}. **The ROM does use the
  word at offset 2 of the 1200h header**: E800:01D2 checks `word [1200:0002] == FFFFh` to decide
  whether to call INT C6h DI=34h. molemole's module has 0000h there (old version, see 2.4 and 5).
* Module layout [V]: 1000:0000-1FFF = file system core (INT B0h file/sector services,
  INT B4h init); 1200:0000-1FFF (file 2000-3FFF) = BASIC-level extension (INT C6h functions,
  INT C7h editor helper, kanji functions, double-precision transcendental math);
  1400:0000-1FFF (file 4000-5FFF) = MON extension (INT D0h: 8086 assembler/disassembler opcode
  table at file ~5180h, disk sector command "Dr ,Sur ,Tr ,Sec ").

---------------------------------------------------------------------------------------------

#### 1. Start-up path from a DISK BASIC booter to a running program

##### 1.1 Boot sector (molemole C0 H0 R1, 128 bytes FM) [V]

```
SS:SP = 1FC0:0200
INT 1Bh AH=0Eh? (mov ax,0E5Fh)    ; mode set, AL=5Fh
AL=[0:0584] (boot DA/UA), AH=07h INT 1Bh (recalibrate), retry on CF
read 6000h bytes = 96 x 256 B sectors, INT 1Bh AH=56h, CH=1 (N=1), from C1 H0 R1
    (R 1..26 then flip head, then next cylinder) to ES:BP = 1000:0000
[0:0500] |= 40h                   ; "DISK BASIC module present"
DS=0060h; byte [0505h] = 01h      ; 0060:0505 = flags for INT B4h
RETF to E800:0002
```
Note: AL for the read is still the DA/UA from 0:0584 (the code relies on AL surviving).
Adventureland.d88 has a byte-identical boot sector; gamepack1 loads 9800h bytes and ORs 50h
into 0:0500 (bit 4 too); uruma/anotgen/gaiflame use a two-stage loader at 0E00:0000 (section 5).

##### 1.2 ROM: E800:0002 -> E800:002D [V]

1. `[0:0500] |= 20h` (E800:0000 entry instead clears bit 6 = "no disk BASIC", then joins).
2. DS=SS=ES=0060h, SP=F000h. If `[0060:1594]==0`: `[0:05C0] = IN 31h` (system port B / DIP SW).
3. INT 1Eh vector -> E800:000A. Clears 0060:06A0-0767 and 0060:1400-15B1.
4. If `[0:0500]` bit 6: `[0060:1400] = 1000h` (module segment; `E800:4552` tests this word: CF=1
   when there is no module) and `[0060:1410] = 1600h` (first free segment above the module;
   1000h without module).
5. Memory size from `[0:0501]` -> [1402]/[1404] etc., `[1406]=0202h` (line input buffer),
   `[1408]=[15AE]=1B00h`, `[6A4]=1D00h` (start of free area; FCB buffers and then the program text
   are placed from here, in segment 0060h), stack/string limits.
6. `call E800:0E12` (init), detailed in 1.3.
7. Prints the copyright string (E800:0DD7), computes and prints "nnnnn Bytes free" (string
   E800:0C57).
8. **E800:01D2**: if `word [1200:0002]==FFFFh` and module present: INT C6h DI=34h. (Not done with
   molemole's module; newer modules have FFFFh and a 53-entry table.)
9. **E800:01EA**: `test byte [0:05C0],2` (port 31h bit 1, a DIP switch):
   * bit 1 = 1 (BASIC mode) -> E800:022B: if module present: INT C6h **DI=2Eh**; if CX != 0
     **jmp E800:0303** = execute the line buffer [1406] as a direct-mode statement (same path as
     a typed line; with `[1547]=0`). Otherwise (no module or CX=0): `call E800:0242` (scan option
     ROMs: for each bit of the byte from `E800:21D1(BX=EEh)` far-call C000:0000 + n*200h) and
     `jmp E800:0299` ("Ok" prompt loop). **The option-ROM scan is skipped when an auto-run line
     exists.**
   * bit 1 = 0 (terminal mode) -> E800:01F6: if module present INT C6h DI=2Eh; if CX==0 the
     option ROM scan is done; then prints "Terminal mode" (E800:0C16), sets [15B0]=0299h and
     jumps to E800:715E (TERM). The auto-run line is not executed in this path.
   => An emulator must return bit 1 set in port 31h (via 0:05C0) or ROM BASIC comes up in
   terminal mode.

##### 1.3 E800:0E12 init [V]

* Saves INT 18h vector (0:0060) to [15F1]; INT 80h-FFh -> E800:11C0 (IRET);
  INT C4h -> E800:118C, INT C5h -> E800:1169, INT C6h -> E800:115F (error 21h); INT CDh vector
  offset = 6E9Ch; [0:05FE] = 0060h.
* Installs module headers of ROM segments F320, F520, F758, F990, FD20, and if the module is
  present 1000h, 1200h, 1400h -> INT B0h=1000:000C, B4h=1000:0B3B, C6h=1200:0070,
  C7h=1200:0EF8, D0h=1400:0008.
* Screen init (INT 80h/82h/A0h etc.).
* **E800:0F43**: if module present: print `"Disk version"` (E800:0C27), INT C6h **DI=2Dh** ->
  AL. If AL != FFh: `[0060:0504] = AL` (number of files) and skip the prompt.
  Otherwise: prompt `"How many files(0-15)? "` (E800:0CC1) with INT 84h line input; empty input
  leaves `[504]=FFh`; a number 0-15 is stored in [504]; anything else re-prompts.
* If module present: `BP=[6A4]; INT B4h; [6A4]=BP` (module allocates drive tables, FCBs and
  sector buffers from BP upwards); then if `[0:0500]` bit 4: INT C6h DI=31h.
  Without module the ROM itself builds [504]+1 FCBs (default 2 files) at [6A4].
* `[0060:0A02] = far E800:1275` (pointer to the INT C4h service table), `[15A4]=far E800:119A`,
  10 far pointers at [14AE] -> E800:1163 (error 12h stubs), prints the version banner
  `"NEC N-88 BASIC(86) version 2.0"` (E800:0C36).

So the screen sequence is "Disk version", optionally "How many files(0-15)?", banner, copyright,
"Bytes free", then either the auto-run statement runs or "Ok".

##### 1.4 INT B4h (1000:0B3B) - disk system init [V, field meanings partly I]

Input BP = free pointer (DS=0060h). Rounds BP to even, `[050E]=BP`, copies the 6 drive parameter
templates (90h bytes from 1000:0CFE, see 4.2) to BP. Reads `[0:055C]` (DISK_EQUIP): nibble counts
of bits 0-3 -> [0502] (1 MB FDD units), bits 4-7 -> [0501] (640 KB FDD units), bits 8-11 -> [0500]
(HDD units); total -> **[0503] = number of drives**. Builds one 14h-byte drive table per drive at
**[0508]**: +0 drive number (1..), +1 DA (90h 1 MB FDD | 50h 640 KB FDD | 80h HDD, plus unit),
+6 FAT buffer pointer, +8 pointer to the parameter template. FDD drives get a 256 B FAT buffer,
HDDs a buffer sized from the template's cluster count (word FAT); for HDD it calls INT B1h AH=4.
**Newer module** (gamepack1, anotgen, uruma; FFFFh at 1200:0002; init at 1000:12CC, eight
templates at 1000:1859 including 7000h/7004h for 2DD 640 KB: 80 cylinders, 16 sectors, one
track per cluster, 160 clusters, directory C40, ID R13, FAT R14) [V]:
* Unit mask: when `[0:0500]` bit 0 is set, AL = `[055C] | [0494]>>4 | ([055D] & F0h)`, AH =
  `[055D] << 4`, and the 9000h and 7000h template pairs (60h bytes) are copied. Otherwise AX =
  055Ch (AND F0F0h with 0060:0505 bit 1) rearranged to AL = 1 MB units | 055D bits 4-7 << 4,
  AH = 640 KB units | HDD units << 4, and a template pair is copied for each non-zero nibble of
  AL low, AL high, AH low. HDD units (AH high nibble) add 18h or 30h (parity).
* [0502] = units in bits 0-3, [0501] = bits 4-11, [0500] = bits 12-15, [0503] = all.
* The mask is rotated: if `[0:0501] & 70h`, the low byte's nibbles are swapped; then by the
  header bytes 1000:000C (word), 000D (high byte), 000E (low byte), 000F (word) (anotgen: 0, 0,
  4, 0). Groups of 4 bits from bit 0 get DA type bytes from the header: 1000:0011 (90h) and
  0010 (70h), in the other order when `[0:0501] & 70h` is clear, then 0012 (50h), then 80h.
  With DOSBox-X's values (055Ch = 0011h, 0500h = 73h, 0501h = 24h) the drives are 90h and 70h.
* Mount (1000:0740): sense, ID sector (and a read-ID command for DA 2xh/7xh), FAT copies, then
  the FEh check at 1000:08FD (the older module has it at 1000:069F): the FAT entry of cluster
  (max surface + 1) * clusters per track * directory cylinder (+2 for 5004h) must be FEh,
  otherwise error 45h.

Then 48h bytes are zeroed and each drive table's +8 gets a pointer to an 18h-byte I/O parameter
block: one block per run of consecutive drives of the same type (DA & F0h), plus one more, are
taken from the free pointer (1000:0C62-0C95) [V; the 30h with a 1 MB and a 640 KB unit verified
with the real ROM's [0508]/[050A]].
Then **FCBs**: if [0504]==FFh it is set to [0503]; [0504]+1 FCBs of 28h bytes at **[050A]**
(FCB 0 is the internal one used by LOAD/SAVE/FILES/...), followed by [0504]+1 256-byte buffers at
**[0506]** (FCB+20h points at its buffer); FCB+0 = file number. Returns BP = new free pointer.

`[0060:0505]` (set by the booter): bit 1 set -> `[0:0562]=0800h` instead of 2800h and only the
640 KB FDD nibble of 055C is used; with bit 1 set and bit 0 clear the 640 KB drive tables get
flag +4 |= 02h. With the value 01h written by the molemole booter nothing changes [V code, meaning I].

##### 1.5 The auto-run rule [V]

**INT C6h DI=2Dh (1200:0C9F)**: reads the boot drive DA/UA from `[0:0584]`.
* DA high nibble 90h (2HD): INT 1Bh AH=56h, CH=1 (256 B), **C=35 (23h) H=0 R=23 (17h)**,
  BX=100h, ES:BP = 0060:4000.
* otherwise (2D/2DD): INT 1Bh AH=04h (sense) -> DH = 1 if AH bit 0 (double-sided) else 0; then
  AH=06h, **C=18 (12h), R=13 (0Dh)**, same buffer (CH is not set, inherited [I]).
* retries forever with AH=07h recalibrate between attempts.
* returns AL = byte [0060:4001] if 00h-0Fh, else stores FFh there and returns FFh.

**INT C6h DI=2Eh (1200:0D03)**: if [4001]==FFh -> CX=0. Otherwise takes bytes 0060:4002..40FF,
trims trailing 20h/00h, copies them to the line buffer [1406] with a 00h terminator, CX = length;
always sets [06E4]=FFFFh (direct mode). The ROM then executes that line (1.2 step 9).

So **the auto-run statement is free text stored in the "ID sector" of the directory track**
(2HD: C35 H0 R23, bytes 2-255), and byte 1 of that sector is the files count (00-0F, FFh = ask and
no auto-run). molemole: `00 05 'run"ﾓｰﾙ･ﾓｰ.ﾙ"'` -> 5 files, executes `run"ﾓｰﾙ･ﾓｰ.ﾙ"`.
Adventureland: `00 01 'run"M98"'`; gamepack1: `00 01 'RUN "menu"'`. Byte 0 is 00 on all three
(meaning unknown). The ID sector is read **before** the FCBs are set up (in 0E12) and the
command runs after "Bytes free".

What an emulation has to do when a booter jumps to E800:0002: provide [0:0500] bit 6, 0:0584 =
boot DA/UA, the module at 1000:0000 (already loaded by the booter), port 31h bit 1 = 1, and
honour 0060:0505; the files count and auto-run line come from the ID sector.

---------------------------------------------------------------------------------------------

#### 2. INT C6h - module functions (dispatcher 1200:0070)

Dispatcher [V]: `sti; shl di,1; call [cs:di+000Ch]; iret` (no range check). Table 1200:000C,
**50 entries, DI 00h-31h** in this module. Entry: DS=SS=0060h (ROM work segment), BX usually the
current FCB (`[1538]`), the ROM's FAC at [1414] (type: 2 int, 3 string, 4 single, 8 double) and
[141A..1426] (value / string descriptor pointer). Errors are raised through INT C4h DI=0 (AL =
BASIC error code; does not return).

| DI | 1200:off | ROM caller(s) | function |
|----|----------|---------------|----------|
| 00 | 08AA | dev table op0 (E800:4296), via E800:3C96 | OPEN disk file: name from [152C] (9 bytes) to FCB+6, INT B0h AH=1; append mode (41h) positions at EOF; [1535]=4 (MERGE) on attr&81h -> error 3Bh; [1535]=3 (LOAD) with attr 20h -> [06D7]=1 (protected program) |
| 01 | 0915 | op1 (42A2) | CLOSE disk file: if output pending, pad buffer with one 1Ah then 00h, write (B0h AH=7); B0h AH=2 |
| 02 | 093C | (no call found) | INT B0h AH=9 for drive [FCB+0] (select/mount drive) |
| 03 | 0947 | E800:463D (DSKF) | check/mount disk: uses FCB0 with name FEh.., B0h AH=1, some errors ignored |
| 04 | 098D | E800:465E, 46F1, 6F2C (DSKF, LOF?, FILES) | SI = drive parameter template for drive table BX |
| 05 | 09AA | E800:4631, 6F29 (DSKF, FILES) | select drive AL (1..[0503]): [152B]=AX, BX = drive table; else error 46h |
| 06 | 09CF | op2 (42AE) | read one byte from disk file -> AL (AH=37h, AL=1Ah at EOF) |
| 07 | 0A0F | op4 (42C6) | write one byte AL to disk file |
| 08 | 0A65 | op3 (42BA) | read next sector of file into FCB buffer (B0h AH=6), find valid length in last sector (trailing 00h / one 1Ah) |
| 09 | 0AA3 | op5 (42D2) | write FCB buffer sector (B0h AH=7); error 44h on failure |
| 0A | 0AD6 | none | call INT B0h AH=func, map AH error to BASIC error |
| 0B | 0B08 | E800:4695 (EOF), 9170 | EOF test with look-ahead and state restore: BP=FFFFh if EOF |
| 0C | 0B5B | none | read the drive's directory-track sector (params from template) to [0506] |
| 0D | 0B60 | none | write it back |
| 0E | 0B8D | (used by 2B) | raw sector read via B0h AH=8 (cmd 06h) into [0506] |
| 0F | 0BB5 | (used by 2C) | raw sector write (cmd 05h) |
| 10 | 0A2E | no ROM stub | same as 28h |
| 11 | 0BCB | op0 device 4 | open output-only device 4 ([FCB+13]=4, mode must be 40h/C0h) - output then goes to ROM E800:0518 (screen) [device name I: "SCRN:"] |
| 12 | 0BE2 | op1 device 4 | close: ret |
| 13 | 0BE3 | op0 device 5 | open input-only device 5 ([FCB+13]=5, mode 80h/C0h) [I: "KYBD:"] |
| 14 | 0C03 | op1 device 5 | close: ret |
| 15 | 0C04 | op2 device 5 | input char: line input with INT 87h into the FCB buffer up to CR |
| 16 | 0C52 | op3 device 5 | GET [1544] characters from the keyboard |
| 17 | 10D0 | E800:4B07 (ATN) | ATN of a double (ROM does single itself; E800:500D returns to the C6 stub only when FAC is double and the module exists) |
| 18 | 124E | E800:4B3F (TAN) | TAN double |
| 19 | 11A5 | E800:4B6B (COS) | COS double |
| 1A | 11B1 | E800:4B7C (SIN) | SIN double |
| 1B | 1272 | E800:4C3F (LOG) | LOG double |
| 1C | 137C | E800:4DA3 (EXP) | EXP double |
| 1D | 151B | E800:4E2C | `^` power, double |
| 1E | 147C | E800:4EC6 (SQR) | SQR double |
| 1F | 0223 | function table FF45 | JIS$ (2-byte string -> 4 hex digits) [V] |
| 20 | 0262 | FF46 | KNJ$ [I by order] |
| 21 | 02D0 | FF47 | KTYPE [I] |
| 22 | 0307 | FF48 | KLEN [I] |
| 23 | 0344 | FF49 | KMID$ [I] |
| 24 | 03C5 | FF4A | KEXT$ [I] |
| 25 | 043E | FF4B | KINSTR [I] |
| 26 | 0568 | FF4C | AKCNV$ [I] |
| 27 | 0645 | FF4D | KACNV$ [I] |
| 28 | 0A2E | E800:45C5 | un-get one character on a disk file (dec FCB+22h; used by INPUT# look-ahead) |
| 29 | 0D4C | ATTR$ (E800:4616) | ATTR$: 3-char string "R"/"E"/"P" or spaces from attribute bits 40h/20h/10h (of an open file, a file name, or drive) |
| 2A | 0D95 | SET statement (E800:4622) | SET: parses "P" (10h) and "R" (40h) from a string, sets drive flags or file attribute via B0h AH=4 |
| 2B | 0E6C | DSKI$ (E800:466A) | DSKI$(drive,surface,track,sector): raw read into the file #0 buffer (FCB [050A], buffer at FCB+20h), returns its first 255 bytes [V]. The surface argument is left out (0) when drive table byte +4 bit 2 (two-sided, set by the mount from the sense status) is clear |
| 2C | 0E87 | DSKO$ statement (E800:4676) | DSKO$ drive,surface,track,sector: raw write of the file #0 buffer [V] |
| 2D | 0C9F | E800:0F4F (init) | read ID sector, AL = files count or FFh (1.5) |
| 2E | 0D03 | E800:01FB, 0230 | copy auto-run line to [1406], CX = length (1.5) |
| 2F | 0EF1 | E800:40EB, 41F5 (COM: open/out for channel != 1) | error 21h ("feature not available") - extra RS-232C channels not supported by this module |
| 30 | 0EF6 | E800:16D0, 16F6 (BP=073E/0742 event entries, if [1591]/[1592]) | ret (no-op) [I: event poll for the extra channels] |
| 31 | 0092 | E800:0FD5 (init if [0:0500] bit 4) | ret (no-op) |
| 32 | - | KPLOAD statement (stmt table E800:186A -> 3D8C) | **not in this module's table**: would jump to 1200:D1FBh (garbage) [I: crash, not run] |
| 33 | - | DRAW statement (stmt table E800:17D2 -> 3D86) | **not in table**: would jump to 1200:2EE7h (garbage) [I] |
| 34 | - | E800:01E5, only if [1200:0002]==FFFFh | not called with this module |

The newer 38 KB module on gamepack1 (header word FFFFh) has a 53-entry table (DI 00h-34h) [V].
So this PC-9821 ROM is meant for the newer module; with molemole's module DRAW and KPLOAD are
broken. Everything a BASIC program can do with the old module is within DI 00h-31h.

ROM C6 stubs live at E800:3C96 + 6*n (DI 00h-0Fh), 3CF6 (11h), 3CFC (13h), 3D02 (12h),
3D08 + 6*(n-14h) (DI 14h-28h), 3D86 (33h), 3D8C (32h); 461C (29h), 4625 (2Ah), 4670 (2Bh),
4679 (2Ch). DI 10h has no stub. The function token table (4 bytes per entry: handler, post-routine)
is at E800:A7BD for tokens FF10 (ABS) .. FF4D (KACNV$); entries FF45-FF4D point at the 1F-27 stubs.

**Device dispatch tables** (6 words per operation, index = device type 0-5 from [152A] / FCB+2):
E800:4296 open, 42A2 close, 42AE input byte, 42BA GET/fill, 42C6 output byte, 42D2 PUT/flush.
Device 0 = disk (module DI 0,1,6,8,7,9), 1 = COM (ROM, INT 19h), 2 and 3 ROM devices
[I: LPT/CRT or similar], 4 = module DI 11/12 + ROM 0518 output, 5 = module DI 13-16.

##### 2.1 INT B0h (1000:000C) - file system core [V for numbering, I for some details]

`AH = function (1..16)`, ES=DS=0060h, BX = FCB, AL = drive for some; returns AH = 0 or a BASIC
error code (35h file not found, 3Dh/3Eh/40h/45h/47h ...). Jump table at 1000:0032 (3 bytes each):
| AH | 1000:off | use |
|----|----------|-----|
| 1 | 0065 | open (create for output; reads directory, FAT) |
| 2 | 022E | close (update directory/FAT) |
| 3 | 028D | directory search: FCB+6 = 0 -> next entry, else find name; copies the 16-byte entry to FCB+6 (ROM FILES/NAME call it directly, E800:6F4E, 6F9B) |
| 4 | 02E2 | rename / set attribute (ROM NAME E800:6E54, module SET) |
| 5 | 033D | kill (ROM KILL E800:6E7B) |
| 6 | 038F | read next sector of the file |
| 7 | 03BD | write sector of the file |
| 8 | 04A8 | raw sector I/O through a parameter block (cmd byte = INT 1Bh command 05h/06h), range-checked against the drive template (error 47h): track <= +2, 1 <= sector <= +4, surface <= +6. Templates (18h bytes, key = DA & F0h, drive byte +4 & 4) at 1000:0CFE: 2HD two-sided 76/26/1, 2D two-sided 39/16/1, one-sided entries with surface 0 |
| 9 | 04E7 | select drive AL and mount (read FAT) |
| 10-16 | 0062 | AH=0, nothing |

The ROM calls INT B0h directly in 4 places (FILES, KILL, NAME) [V], so the ROM knows this ABI too.
Physical I/O at 1000:0A37: drives with DA bit 4 set (90h/50h) use INT 1Bh, others (80h HDD) use
**INT B1h** (not installed by the module or the ROM headers; default vector IRET) [V]. For DA 90h
the code switches to N=0, FM for C0 H0 when template flag +4 bit 2 is set (track 0 side 0 is
26 x 128 B FM) [V]. Writes can be followed by verify (command 01h) when drive flag +5 bit 6 is set.
INT 1Bh error codes 60h-7Fh/80h+ map to 3Dh/3Eh/40h.

##### 2.2 INT B4h - init, see 1.4. Only caller: E800:0FC2.

##### 2.3 INT C7h (1200:0EF8) [V]

Called from E800:1538 (EDIT-mode ROLL key, AL = [044D]: bit 7 ROLL UP, else ROLL DOWN). Sets
[449] bit 2 while it runs. See "EDIT" (above, in the implementation notes) for the algorithm:
line numbers read from the rows that start logical lines, [157A] as the fallback, INT 8Bh to
scroll, the line listed through INT C2h/89h at the cursor, the cursor restored to its start.

##### 2.4 INT D0h (1400:0008) [V code, I purpose]

MON extension: checks [0060:1A29] for 'A' (assemble) or 'L' (list/disassemble); has a full 8086
opcode table and a "Dr ,Sur ,Tr ,Sec" disk sector command. In this ROM MON is INT CFh ->
F758:0008, which only prints "Feature not available"; nothing in BIOS.ROM issues INT D0h
(no CD D0 bytes, no far call through 0:0340) [V]. INT D0h is dead code on this machine.

---------------------------------------------------------------------------------------------

#### 3. INT C4h - ROM services for extensions

Handler E800:118C: `sti; cld; shl di,1; call [cs:di+1275h]; iret`. Table E800:1275-1322,
**87 entries (DI 00h-56h)**, followed by code at E800:1324. A far pointer to the table is also
stored at [0060:0A02].

Module thunks 1200:0079-00F2 (file 2079): `mov di,n; int C4h` for n = 00h-14h; the module uses
only these 21 services (all from segment 1200h; segments 1000h and 1400h never call INT C4h).

| DI | ROM | meaning | calls from module |
|----|-----|---------|-------------------|
| 00 | 3AC5 | raise BASIC error AL (no return) | 10 |
| 01 | 3C87 | Syntax error (AL=2) | 2 |
| 02 | 3C8C | Illegal function call (5) | 11 |
| 03 | 3C91 | Type mismatch (0Dh) | 2 |
| 04 | 3AC0 | error with DX=FFFFh (direct-mode style) | 0 |
| 05 | AED0 | double arithmetic primitive (wraps 58F9) [I] | 15 |
| 06 | AEDA | double arithmetic (5A85) [I] | 17 |
| 07 | AEE4 | double arithmetic (5C13) [I] | 7 |
| 08 | AEEE | double arithmetic / compare (4F4B) [I] | 4 |
| 09 | 5FF4 | CDBL (FAC -> double) | 1 |
| 0A | 559D | number to string, 6 digits (single) [I] | 1 |
| 0B | 55A1 | number to string, 11 digits? (double) [I] | 1 |
| 0C | AEF8 | CINT (FAC -> integer, 5F7C) | 3 |
| 0D | 1C1E | CHRGET (next character/token at text pointer) | 7 |
| 0E | AB9E | FRMEVL (evaluate expression into FAC) | 4 |
| 0F | 1E5C | push temporary string descriptor ([14AA] stack; error 10h) | 2 |
| 10 | 7E24 | de-tokenise one program line (LIST/ASCII SAVE) | 1 |
| 11 | 066F | parse decimal number at SI | 0 |
| 12 | 44D6 | parse "#n" and select FCB | 1 |
| 13 | 63EB | parse file spec ("n:name.ext") into [152A]/[152B]/[152C] | 1 |
| 14 | 4491 | BX = current FCB [1538], error 3Ch if not open; AL = device, AH = mode | 1 |

Other entries (for other extension ROMs) include 15h 1196 (`jmp [0A00]`), 1Bh 132A (NEWSTT),
1Ch 1324, 1Eh 0299 (Ok loop), 21h 870C, 3Bh-3Dh 04B4/04CA/0518 (console output), 4Eh 21D1,
53h/54h 4804/481A ... (full list: `python3 -c` over E800:1275, 87 words).

The module also uses (no far calls/jumps into E800 at all, verified: only one junk `jmp far`
inside data) the ROM's interrupt services INT 87h (line input), 89h, 8Bh (console/screen), C2h,
and INT 1Bh/INT B1h for disk.

##### 3.1 Direct use of ROM BASIC work variables (segment 0060h) [V: list from the listing]

Shared with the ROM (both access them):
* screen/keyboard: 042E, 0430, 0432, 0436, 0438 (cursor/scroll window), 0449, 044A, 044B,
  0480(MON), 1412 (text VRAM segment), 157A, 157E (kanji/attribute flag)
* disk/file: 0503 (drive count), 0504 (files), 0506 (buffer base), 050A (FCB base), 051E,
  152A (device), 152B (drive), 152C-1534 (parsed name, 9 bytes), 1535 (open mode: 0 ASCII
  save, 1 binary save, 2 protected save, 3 LOAD, 4 MERGE, 5 BSAVE), 1538 (current FCB),
  1544 (record length / GET count)
* interpreter: 06A4/06A6 (program text start/end), 06D7 (protected program flag),
  06E4 (current line, FFFFh = direct), 06EA (text pointer), 1406 (line buffer pointer),
  1410 (free segment), 1414 (FAC type), 141A-1426 (FAC/value, string descriptor),
  14E2, 0000 (temp word at 0060:0000 used with INT 87h)
* FCB fields (28h-byte FCB): +00 file no./drive, +01 mode (80h input, 40h output, 41h append,
  C0h random), +02 device, +06..+0E name(6)+ext(3), +0F attribute, +10 start cluster,
  +12 attribute for create, +13 device sub-type, +14 status (01 open, 02 dirty, 40h/80h EOF
  states), +18 size/position, +1A unget, +1D record/sector count, +1F flags (02 buffer empty,
  08, 80h), +20 buffer pointer, +22/+23 byte position / valid bytes, +26 column.
Module-private (ROM does not touch, or only coincidentally): 0500-0502, 0505, 0508, 050C, 050E,
1628-1647 (double math temporaries), 16B0-16DF and 1A29-1AC5 (MON), 1A18-1A32 (kanji temps; ROM
uses 1A18 as a temp in RENUM-area code), 4000-40FF (ID sector buffer).
BIOS data area (DS=0): 055C, 0562, 0584, 058C-05A0, 0570/0571, 05C2/05C4.

Conclusion for the interface: the module is binary-coupled to ROM BASIC v2.0 internals (FCB
layout, FAC layout and types, text pointer, line buffer, parsed-name variables, open-mode codes,
error codes, screen variables, INT 87h/89h/8Bh) and the ROM is coupled back (55 INT C6h call
sites, INT B0h called directly, device tables). It can run only on top of the real ROM code or an
emulation that reproduces this work area byte-for-byte.

---------------------------------------------------------------------------------------------

#### 4. N88-BASIC disk file system

##### 4.1 Layout, 2HD (DA 90h, template 9004h) [V on molemole]

* 77 cylinders x 2 heads x 26 sectors x 256 B; C0 H0 = 26 x 128 B FM (boot sector).
* **Cluster = one track (26 sectors)**; cluster n = cylinder n>>1, head n&1; 154 clusters.
* Directory track: **cylinder 35, head 0** (cluster 70). Sectors 1.. hold 16-byte entries,
  16 per sector, searched sector by sector until an entry whose first byte is FFh
  (directory end). R23 = ID sector (1.5), **R24, R25, R26 = FAT (3 identical copies)**; all copies
  are written on update (1000:06A7).
* **Directory entry (16 bytes)**: +0..5 name (6 bytes, space padded, JIS X 0201 incl. kana),
  +6..8 extension (3 bytes), +9 attribute, +10 start cluster (byte; word for HDD), +11..15 FFh.
  First byte 00h = deleted/free slot (remembered for create), FFh = end of directory. No file
  length field: length is given by the FAT (whole sectors) and the content.
* **Attribute bits** [V from ROM/module code]: 80h binary (tokenised) BASIC program;
  01h machine-language (BSAVE) file; 20h protected program (SAVE ,P; stored encrypted, decoded by
  ROM E800:9239 on LOAD; shown as "E" by ATTR$); 10h write-protect ("P", set by SET);
  40h read-after-write verify ("R", set by SET); 00h = ASCII file. ROM SAVE/BSAVE map mode
  0->00h, 1->80h, 2->A0h, BSAVE->01h (E800:4318ff).
* **FAT**: one byte per cluster. 00h-9Fh = next cluster; **C0h+n = last cluster, n = number of
  sectors used in it (C1h-DAh)**; FEh = reserved (system/directory); FFh = free. New clusters are
  first marked C0h. On molemole clusters 0-5 (boot track + the 4 tracks holding the 96-sector
  module) and 70 (directory) are FEh.

Other templates (1000:0CFE, 18h bytes each: +0 type word, +2 last cylinder, +4 sectors/track,
+6 heads-1, +8 clusters/track, +0A clusters, +0C directory cylinder, +0E sectors/cluster, +10 FAT
first sector, +12 last sector of directory track, +14 FAT copies, +16 ID sector) [V values,
I field names]:

| type | cyl | spt | heads | cl/trk | clusters | dir cyl | sec/cl | FAT | ID |
|------|-----|-----|-------|--------|----------|---------|--------|-----|----|
| 9000h 2HD 1-sided | 0-76 | 26 | 1 | 1 | 77 | 35 | 26 | 21 [?] | 19 [?] |
| 9004h 2HD | 0-76 | 26 | 2 | 1 | 154 | 35 | 26 | 24-26 | 23 |
| 5000h 2D 1-sided | 0-34 | 16 | 1 | 2 | 70 | 18 | 8 | 14-16 | 13 |
| 5004h 2D/2DD | 0-39 | 16 | 2 | 2 | 160 | 18 (head 1) | 8 | 14-16 | 13 |
| 8000h HDD | 0-163 | 32 | 4 | 4 | 656 | 80 | 32 | 2 | 1 |
| 8004h HDD | 0-187 | 32 | 8 | 8 | 1504 | 90 | 32 | 2 | 1 |

(For 9000h the sector numbers step by 2 in directory/FAT access [V]; its FAT/ID values look odd.)
HDD uses a word FAT (drive flag +1 bit 4 clear; 4000h/C000h codes instead of 40h?/C0h) [I].

##### 4.2 File contents [V]

* **Tokenised program (attr 80h)**: a raw image of the program text area [06A4]..[06A6],
  **no header byte** (no FFh). Each line: word **length of the line record** (relative link,
  including these 4 bytes and the final 00h), word line number, tokens, 00h. Ends with word
  0000h, rest of the last sector zero. On LOAD the ROM copies sectors to [06A4], strips trailing
  00h of the last sector, sets [06A6] and stores a 0000h end word (E800:8E78-8EEB). Protected
  programs (attr 20h) are decoded per sector by E800:9239.
* **ASCII (attr 00h)**: lines "nnn text" CR LF; CLOSE writes one 1Ah after the last byte and
  pads the sector with 00h; on read the valid length of the last sector is found by skipping
  trailing 00h and one 1Ah.
* **BSAVE (attr 01h)**: 4-byte header **word start offset, word end offset (exclusive)**, then
  end-start bytes. No segment (BLOAD uses DEF SEG or the given offset). `BLOAD ,R` sets the
  INT C3h vector (0:030C) to the start and executes INT C3h (E800:8CD6). Examples: MOL16
  `00 00 34 00` (0000-0034h), MOL6 `00 57 7F 57` (5700-577Fh), MOL2 `00 80 A1 FF`.

##### 4.3 molemole.nfd decoded [V]

Directory (C35 H0 R1-2): `ﾓｰﾙ･ﾓｰ.ﾙ` attr 90h start 47h; `MOLﾀｲﾄ.ﾙ` 11h 45h; `MOLDEM.O` 11h 44h;
MOL1..MOL26 attr 11h. (attr 90h = binary BASIC + write-protected; 11h = BSAVE + write-protected.)
FAT (R24): main program chain 47h -> 48h -> 49h (C2h) = 26+26+2 = 54 sectors = 13824 bytes.
Main program: 473 lines, end word at offset 3543h (13637 bytes used). First lines:
```
0000: 12 00 0A 00 | 01 2A 43 09 'ROSSMEDIA' 00             10 *CROSSMEDIA
0012: 18 00 14 00 | 01 84 01 10 2C 0F 19 2C 10 2C 11 3A DE 01 0F 50 2C 0F 19 00
                                         20 CONSOLE 0,25,0,1:WIDTH 80,25
002A: 0B 00 1E 00 | 01 D0 01 10 2C 12 00                   30 SCREEN 0,2
0035: 19 00 28 00 | 01 98 01 E4 F1 0C 18 A4 3A 82 01 22 'MOLﾀｲﾄﾙ' 22 00
                                         40 DEF SEG=&HA418:BLOAD"MOLﾀｲﾄﾙ"
...   100 ' ﾌﾟﾛｸﾞﾗﾑ ｻｸｾｲﾋﾞ S60年11月1日 By T.Suzuki
...   110 '   MOLMOL MAIN ROUTINE     N88-BASIC(86)
...   120 *MOL.START  130 CLS 3  140 CLEAR ,&H1D00 ...
```
Observed token encoding (for the tokeniser agent; [I] where not obvious): the byte after the line
number and bytes inside the line 01h-07h are space counts (01 = one space; 05 = indentation of
5); 10h-19h = constants 0-9; 0Fh nn = byte constant; 0Ch nnnn = &H constant; F1h = "=";
labels `*` + first char + count + rest (2A 43 09 'ROSSMEDIA'); variable names = first char,
count, rest (41 00 = A, 43 03 'NO2' = CNO2); `'` remarks appear as `00 27 text`
(in line 100: `01 00 27 20 20 20 ...`) [I]. Keyword tokens as in kw.txt (84 CONSOLE, DE WIDTH,
D0 SCREEN, 98 DEF, E4 SEG, 82 BLOAD, 8F CLS, 88 CLEAR).

MOL15, MOL2 and MOL20 (memory images) contain residual copies of another module version and a
boot sector (cluster 40, 64/65, 109) - irrelevant to loading.

---------------------------------------------------------------------------------------------

#### 5. Other images in ~/emu/pc98a/p1-disk/GAMES [V]

Scan: all floppy images up to 3 MB in every game directory (D88, NFD r0/r1, FDI, VFD/.fdd, HDM;
the two DragonKnight1 .fdi files failed to parse; .hdi hard disk images were not scanned).
Criteria: boot track jumps to E800:0002 or loads a module with header `02 00 00 00 B0 00`.

| game dir | image | booter | module | same as molemole? |
|----------|-------|--------|--------|-------------------|
| molemole | game.nfd | 1-stage, 96 sectors -> 1000:0000, retf E800:0002 | B0h->000C, B4h->0B3B, 1200 hdr word 0000h, 50 C6 functions | reference (md5 of 24 KB 9f7ff954e9) |
| アドベンチャーランド | Adventureland.d88 | byte-identical boot sector | identical 24 KB module | **yes, byte-identical**; ID sector `run"M98"`, 1 file |
| gamepack1 | pack1.d88 | 1-stage, 9800h bytes (152 sectors) -> 1000:0000, [0:0500] |= 50h | B0h->0013, B4h->0D2D, 1200 hdr FFFFh, 53 C6 functions (38 KB) | no (newer); ID `RUN "menu"` |
| uruma | Urumaa.D88 | 2-stage: 0A00h-byte loader at 0E00:0000 (handles 2HD and 2DD), [0:0500] |= 50h | B0h->004C, B4h->131B, 1200 hdr FFFFh | no (newer, different again) |
| anotgen | disk1.fdd (VFD) | 2-stage, loader 400h bytes at 0E00:0000, later retf E800:0002 | B0h->0016, B4h->12CC, 1200 hdr FFFFh | no (newer) |
| gaiflame | disk1.fdd / "(Disk 1 of 2).FDD" (VFD) | same as anotgen | same md5 as anotgen | no; anotgen = gaiflame module |

So 6 games boot ROM BASIC with DISK BASIC; there are at least **4 different module versions**
(molemole = Adventureland; gamepack1; uruma; anotgen = gaiflame). Module size beyond the first
24 KB of the 2-stage versions was not determined. Pink Sox 1/8 boot sectors look similar
(`mov byte [0505h],1`) but load to 3000:0000 and jump to 3000:0002 (own program, not ROM BASIC).
Other matches of `02 00 00 00 B0 00` (gokko, joker, ys2, ys3, xak, to_1, ...) are inside data
files, not boot paths.

---------------------------------------------------------------------------------------------

#### 6. Recommendation for DOSBox-X

* (a) "run the real module on an emulated ROM BASIC via INT C4h/C6h" only works if the emulated
  ROM BASIC is the real E800 code (then nothing special is needed: the booter loads the module,
  E800:0002 installs it, INT 1Bh and port 31h/0:0584/0:055C must be right). For an HLE ROM BASIC
  it is not practical: the module reads and writes ~60 ROM work variables, the 28h-byte FCBs, the
  FAC, the text pointer and line buffer, uses 21 ROM services that must behave exactly
  (FRMEVL, CHRGET, error handler, number formatting, de-tokeniser), and the ROM side must make
  55 INT C6h calls and direct INT B0h calls with the same conventions. That is re-implementing
  ROM BASIC bit-exactly.
* (b) For an emulated BASIC, implement DISK BASIC natively: the N88 file system (section 4: dir at
  C35H0 / C18H1, FAT ×3, cluster = track / half track, C0+n end codes, attributes, BSAVE header,
  binary = raw text image), the ID-sector rule for files count + auto-run line, the file
  statements, plus kanji functions and double transcendental math that live in the module.
  When a booter jumps to E800:0002 with 0:0500 bit 6 set, the emulator can ignore the module
  code at 1000:0000 (but keep that memory reserved: [1410]=1600h) and use the boot drive's ID
  sector. Version differences between modules (4 seen) then do not matter. Games that call
  INT B0h/INT C6h directly from machine code were not seen but would need (a) [I].

## Appendix D: Sound board ROM BASIC extension (PC-9801-26K)

Source: `SOUND.ROM` (16 KB at CC00:0000). These notes describe how it behaves. They are
for a native C++ reimplementation in DOSBox-X. They do not copy NEC code or tables.

Notation:
* `CC00:xxxx`: BASIC extension code (ROM file offset = xxxx).
* `CEE0:xxxx`: sound BIOS (INT D2h), ROM file offset = xxxx + 2E00h. A disassembly with
  `ndisasm -e 0x2e00 -o 0` gives CEE0 offsets directly.
* `W` = the extension's work area offset in segment 0060h (`[0060:15E4]`). `W+n` is a byte
  or word in that area.
* Each claim gives its ROM offset. **[I]** marks an inference. Everything else was read
  from the code.
* "Error n" means the ROM BASIC error code. Sound errors are 132 (84h) "Sound buffer
  overflow", 133 (85h) "Sound buffer not allocated" and 134 (86h) "Out of octave".

The extension's init adds **6B0h** to [06A4] (CC00:0016).

---------------------------------------------------------------------------------------------

#### 0. Architecture overview

* The BASIC part (CC00:0000-1D63) parses the statements and compiles MML strings into a
  small byte-code (section 4.3). It hands the byte-code to the **sound BIOS** (INT D2h,
  CEE0:0008). The BIOS keeps six ring buffers and plays them from the OPN timer interrupts.
* Six channels: 0-2 = FM (YM2203 FM ch 1-3), 3-5 = SSG (tone A, B, C). PLAY's 1st-6th
  string arguments map to channels 0-5. There is no rhythm channel (YM2203).
* Ticks: OPN timer A, software-divided, gives **192 ticks per whole note**. The tempo is
  "T = quarter notes per minute" (section 4.4). Timer B (fixed) clocks the software LFO.
* Shared memory: the BIOS work area is the same memory as the BASIC work area. The BIOS is
  initialised with ES = segment of `W` (CC00:00EB-00FA). The BIOS stores far pointer
  `W-seg:0000` at **0000:05E0** (CEE0:01D8-01E4) and reloads DS from it on every call and
  interrupt.
* Unused bytes: CC00:2BC9-2DFF is not referenced. CC00:2C00 holds a partial stale copy of the
  BIOS header and code, and before that are leftover bytes of an MZ loader **[I]**.

#### 1. Initialisation (far call CC00:0000 from the ROM option scan)

ROM BASIC's option-ROM scan (E800:0242) calls CC00:0000 when memory-switch bit 08h is set.
The init code:

1. `push es,ds,si,di,bp,bx`, then DS = SS (0060h).
2. **If `[15E4]` is not 0**: skip steps 3-9 and run only step 10 (CC00:0008). It is a
   re-entry guard: no memory is taken and no hooks are installed again **[I]**.
3. `W = ([06A4] + 15) & FFF0h` -> `[15E4]` (paragraph-aligned old start of program text).
   `[06A4] += 6B0h` and `[06A6] = [06A4]` (empty program). The program text area therefore
   starts 6B0h bytes higher (CC00:0012-0026).
4. `[1593] = 1`, `[159C]` = far CC00:015D (statement hook), `[15A0]` = far CC00:17AD
   (function hook) (CC00:0029-0042).
5. Extension chain table at 0060:0768 (CC00:0044-0072). It reads the memory switch with INT C4h
   DI=4Eh, BX=EEh (E800:21D1), which is the same byte the option scan uses to select ROM slots.
   * Bit 10h set (ROM at D000h present): DI = 1Eh.
   * Else bit 20h set (ROM at D400h present): DI = 28h.
   * Else: skip this step.

   It then writes `[0768+DI]` = far 015D, `[076C+DI]` = far 17AD, `[0770+DI]` = byte 1. So
   0768h holds 10-byte entries {far statement hook, far function hook, flag byte}. The sound
   ROM fills entry 3 (0786h) or entry 4 (0790h). It chains to **entry 2** (statement hook
   `[077C]`, function hook `[0780]`, enable word `[0784]`) (section 2.1). ROM BASIC itself
   never reads 0768h-07FFh. The table is presumably for the extension ROMs at D000h/D400h,
   which the option scan calls after CC00h **[I]**.
6. Error hook: `[15C2]` = far CC00:18A7, `[15CA] = 1` (CC00:0077-0082).
7. Sound BIOS vector: it reads the BIOS header at CEE0:0004/0006 (`D2h`, `0008h`) and sets
   **INT D2h = CEE0:0008** (CC00:0087-00AA, one entry only).
8. MML staging descriptor (section 4.2): `[W+314+4i] = 40h*i` for i = 0..5, and
   `[W+3B0] = 40h` (CC00:00AC-00C9).
9. (falls into step 10)
10. `[W+346] = 0` (no buffers allocated), `cli`, then CC00:0123 (MML defaults, below) and
    CC00:1788 (ON PLAY reset, section 3.5), `sti`, `retf` (CC00:00CF-00E6).

Init does **not** touch the sound board. No OPN register is written, no interrupt vector
except INT D2h is set, and the BIOS work area is not cleared. All of that happens at
`PLAY ALLOC` (section 3.1).

**MML defaults, CC00:0123** (called from init, PLAY ALLOC, the error paths, CLEAR and END):
`[W+3A7]=FFh`, `[W+38C]=0`, `[W+349]=3Fh` (all channels MF), and for i = 0..5:
`[W+372+i]=30h` (L4 = 48 ticks), `[W+378+i]=4` (O4), `[W+38E+i]=0` (no transpose),
`[W+394+i]=0` (not inside {}). It does not reset `[W+380+i]` (voice numbers).

##### 1.1 Work area layout (segment 0060h, base W, 6B0h bytes reserved)

The BIOS part is written by the BIOS (DS = W-seg) unless noted.

| Offset | Size | Meaning |
|---|---|---|
| 000-0BF | 6 x 20h | BIOS channel blocks, channel ch at `W+20h*ch` (table below) |
| 0C0 | b | current tempo (BIOS) |
| 0C1 | b | written by the LFO tick, never read |
| 0C2 | w | LFO random seed (init 037Dh) |
| 0C6, 0C8 | w | LFO scratch (65535/speed, phase) |
| 0CC | b | pause flag (FFh = pause requested) |
| 0CD | b | timer-A software divider n (section 4.4) |
| 0CE | b | divider countdown |
| 0CF | w | free-running LFO counter (+1 per timer-B tick) |
| 0D1 | b | BIOS "current channel" |
| 0D2 | b | PIC mask bit of the board IRQ; 08h means master PIC, else slave |
| 0D3 | b | EOI command (20h) |
| 0D4-0D6 | b | SSG volume register shadow (regs 08h-0Ah, every write via the shadowing path) |
| 0E0+2ch | w | LFO accumulator, per channel |
| 0F0+2ch | w | LFO step direction, per channel |
| 100+34h*ch | 52 b | FM voice parameter store, ch 0-2 (section 5). The BIOS clears 100h-2FFh at INT D2h AH=0 |
| 238 | b | copy of the reg 07h (mixer) value from the last SSG key-on |
| 23A-2CC | b | shadow of OPN registers 20h-B2h (`[23A+reg-20h]`) |
| 2D0 | w | LFO scratch |
| 2D6 | b | voice-load format flag |
| 2D8 | w | timer-A pass activity sum (0 = everything idle) |
| 2DA | b | last OPN status (timer flags) |
| 2DC | b | raw-read flag for parameter reads |
| 300-30B | 6 w | BASIC: PLAY ALLOC sizes (after rounding up to even) |
| 310 | w | BASIC: allocation base segment B; field +0 of the INT D2h AH=01 descriptor |
| 314+4i | w | BASIC: staging offset of channel i (40h*i); descriptor field |
| 316+4i | w | BASIC: staged byte count of channel i; descriptor field |
| 334 | b | ON PLAY state: 80h = OFF, 40h = ON, 20h = STOP |
| 335 | b | always 0 (high byte of the word pushed into the GOSUB frame, section 3.5) |
| 336 | w | ON PLAY handler: line pointer, 0 = none |
| 33E,340,342,344 | w | statement hook entry: saved [06E8], [06EA], SI, ES |
| 346 | b | 1 = buffers allocated (sound active) |
| 347 | b | PLAY ON delay counter (2 -> 1 -> trap enabled) |
| 348 | b | 1 = trap event pending (it happened while STOP) |
| 349 | b | MF/MB bits: bit i set = channel i "foreground" (PLAY waits). Init 3Fh |
| 350+4i | w | channel i MML string-frame pointer (in the BASIC control stack) |
| 352+4i | w | channel i frame base (copied to [0060:1A18] while compiling) |
| 370 | w | 4 x current channel |
| 372+i | b | default note length in ticks (L), init 30h |
| 378+i | b | octave 1-9, init 4 |
| 380+i | b | voice number from the last `@n` (0-81) |
| 383,384 | b | VOICE LFO temporaries (parameter index, count). Overlap 380+3/380+4 |
| 38C | b | number-parser "digit seen" flag |
| 38E+i | b | transpose in semitones (-6..+5) from `_` |
| 394+i | b | 1 = inside `{...}` |
| 3A0+i | b | default length saved by `{`. **Overlaps 3A1/3A3/3A5** (see 4.2 `{`) |
| 3A1 | b | ON PLAY(n) channel flags: bit n-1 is set by the BIOS callback |
| 3A3 | w | array data segment (VOICE n,A% / VOICE COPY) |
| 3A5 | w | array offset (always 0) |
| 3A7 | b | VOICE n temporary (init FFh) |
| 3B0 | w | MML string-frame size, 40h |
| 3B2 | b | channel being compiled (0-5); also the VOICE LFO channel |
| 3B3 | b | bit i = channel i has more MML to compile (next pass) |
| 3B4 | w | staging segment for the current channel (B + 4*i) |
| 3B6 | w | bytes staged for the current channel in this pass |
| 3B8 | w | ON PLAY m |
| 3BA | b | ON PLAY n (0, 1-6, or FFh for any negative n) |
| 3F0,3F2 | w | saved INT 83h vector |
| 400+6n | 6 b | voice table entry n = 0..81: w offset, w segment, w format (1 = ROM byte record, 0 = user word array). Ends at 5EBh |

**BIOS channel block** (`W+20h*ch`, ch 0-5):

| +off | Size | Meaning |
|---|---|---|
| 00 | w | ring buffer segment (= B + 20h, set by BASIC) |
| 02 | w | ring start offset (sum of the sizes of lower channels, set by BASIC) |
| 04 | w | ring size in bytes (0 = channel not allocated, set by BASIC) |
| 06 | w | read index, 0..size-1 |
| 08 | w | bytes queued |
| 0A | w | callback threshold; bit 15 = enabled |
| 0C | dw | callback far pointer |
| 10 | b | current note number |
| 11 | b | default length in ticks (init 30h) |
| 12 | b | gate q, 0-7 (init 6) |
| 13 | b | FFh while the channel has data or a sounding note, else 0 |
| 14 | b | note state: 0 = fetch the next command; FFh = note keyed on; 7Fh = keyed off or rest |
| 15 | b | tick counter inside the current note |
| 16 | b | note length in ticks |
| 17 | b | gate: tick count at which key-off happens |
| 18 | b | LFO: bit 7 enabled; bits 0-1 phase (3 restart, 1 delay, 2 run) |
| 19 | w | LFO phase counter or delay |
| 1B | w | PM depth = p25*p35 |
| 1D | w | base frequency register value (FM: block/fnum word; SSG: period) |
| 1F | b | FFh = channel active (set when data is queued) |

BIOS AH=0 loads +06..+1F from a ROM init table at CEE0:02E8 (CEE0:0202-0276):
+06/+08/+0A = 0, +10 = 0, +11 = 30h, +12 = 6, +13/+18/+14/+1F = 0. Fields +00..+04 are left
as BASIC set them.

##### 1.2 Hardware set-up (done at the first PLAY ALLOC, via INT D2h AH=0, CEE0:01D8)

* **IRQ selection** (CEE0:0AEC). The BIOS writes reg 07h with bit 7 set and bit 6 clear (port
  B output, port A input). It then reads reg 0Eh (SSG port A = board jumpers) and picks the
  IRQ from bits 7 and 6:

  | bit7 bit6 | INT vector | IRQ | PIC mask bit |
  |---|---|---|---|
  | 1 1 | 14h | IRQ12 (INT5) | slave 10h |
  | 1 0 | 12h | IRQ10 (INT41) | slave 04h |
  | 0 1 | 15h | IRQ13 (INT6) | slave 20h |
  | 0 0 | 0Bh | IRQ3 (INT0) | master 08h |

  The vector is set to **CEE0:067A**. `[D2]` = mask bit, `[D3]` = 20h.
* The board IRQ is masked in the PIC (port 02h or 0Ah) during every INT D2h call and is
  unmasked again at the end of the call (CEE0:0B4B / 0B67). Exception: INT D2h with AH not 0
  before init returns without unmasking.
* It clears W+100h..W+2FFh. Each channel is initialised from the table, keyed off, and FM
  channels get TL=7Fh on all four operators (CEE0:0F08). `[F0+2ch] = 1`.
* `[CC]=0`, `[C2]=037Dh`.
* OPN registers 00h-B1h are written 0, except 2Dh-2Fh (prescaler, never written).
* Reg 07h = BFh (all tones and noise off). Regs 08h, 09h, 0Ah = 08h (SSG volume 8 is the
  default; it goes into the shadow at W+D4). Reg 0Bh = FFh, 0Ch = 00h, 0Dh = 01h. Regs 90h,
  91h, 92h = 0.
* Reg 27h = 33h (load and reset both timers). Tempo 120 is set (section 4.4). Reg 26h = E3h
  (timer B), then the IRQ is unmasked.

Ports: 188h = address/status, 18Ah = data (CEE0:11A0). The BIOS waits for status bit 7
(busy) to clear before each access and does 3x `out 5Fh` as an I/O delay. SSG registers
00h-20h are read from the chip. Registers above 20h are read from the shadow (CEE0:0D44).
Every write through CEE0:0CFA updates the shadow. A write to reg 28h also stores the value in
FM voice store byte +32h of channel (value & 3) (CEE0:0D2C). Key-on/off writes therefore
overwrite parameter p49 (section 5) **[V]**.

#### 2. Hook protocol

##### 2.1 Statement hook CC00:015D (called at E800:140D, AL = first byte of the statement)

On entry SI points after that byte and `[06E8]` points at it.

**Recognition** (CC00:015D-01AC). The hook takes the statement if any of these holds:
* `[W+346] = 1` (buffers allocated). Then **every** statement passes through, for the trap
  check and the token handlers below.
* AL = 88h (CLEAR) or BDh (ON).
* The program-text bytes are `'P' 03 'L' 'A' 'Y'`. These are the ROM's variable-name form
  (letter, length of the remaining characters, characters). PLAY is not a ROM token.
* The bytes are `'V' 04 'O' 'I' 'C' 'E'`.

Only the name bytes are compared. A following byte (for example a `$` suffix) is not checked.
If none of these holds: when `[0784]` is not 0 it tail-calls `far [077C]` (the chained
extension). Then it returns `retf` with CF clear (not handled).

**Engaged path** (CC00:01AD):
1. `push ds, di, ax`. Save [06E8], [06EA], SI, ES into W+33E..344. `[15CA] = 1`.
2. If allocated: run the ON PLAY trap check (section 3.5), which may jump into the handler.
3. If `[0784]` is not 0: `call far [077C]`. If that returns CF=1, the statement counts as
   handled.
4. Dispatch (CC00:028B-0347, jump table at CC00:034A):

| Statement text | Handler |
|---|---|
| `P 03 LAY` | CC00:0362 PLAY (ON/OFF/STOP/ALLOC/strings) |
| `V 04 OICE` | CC00:0757 VOICE |
| token BDh ON | CC00:15A7 (only `ON PLAY(`, else back to the ROM) |
| token 88h CLEAR | CC00:171D |
| token 9Dh ERROR | CC00:1704 |
| token D1h STOP | CC00:16DF |
| token 9Ah END | CC00:171A |
| token 87h CONT | CC00:16ED |
| tokens C8h RUN, 8Bh CHAIN, B1h LOAD, B9h NEW | CC00:16FE |
| anything else | not handled |

**Return protocol:**
* Handled (CC00:1905): pop ax, di, ds; CF=1; retf. The handler has left `[06E8]` at the end
  of the statement (it calls CHRGET past the last element). ROM E800:1439 then requires 00h or
  `:` there.
* Not handled (CC00:190A): restore [06E8], [06EA], SI, ES from W+33E..344; pop; CF=0; retf.
  The ROM then runs its own handler. CLEAR, ERROR (other codes), STOP, END, CONT, RUN, CHAIN,
  LOAD and NEW always return this way after their side effect, so the ROM statement still runs.

**Argument parsing** uses INT C4h:
* DI=0Dh CHRGET (E800:1C1E). It returns AL = character or token. BL = class: 0 simple
  variable, 2 array (name followed by `(`), 0Eh punctuation or end, 14h line pointer,
  16h line number (DX), 12h label. For a keyword token BL = AL = the token.
* DI=4Ah: FRMEVL + CINT into [141A].
* DI=0Eh: FRMEVL. DI=0Ch: CINT.
* DI=42h (E800:AF3E -> 6018): to 16-bit unsigned.
* DI=38h (E800:1ED3): line number or label -> line pointer in BX. This rewrites a line number
  in the program text into a pointer, as GOTO does.

Errors are raised with DI=0 (AL=code), DI=1 Syntax, DI=2 Illegal function call, DI=3 Type
mismatch. 7 (Out of memory), 16h (Missing operand) and 11h (Can't continue) go through DI=0
(CC00:193F-1984).

##### 2.2 Function hook CC00:17AD (called at E800:A8DE)

1. If `[0784]` is not 0: `call far [0780]`. If it returns CF=1, `retf` (handled by the chain).
2. The ROM passes BX = 4 x (FF-function index & 7Fh). The hook only accepts **BX = 13Ch**
   (index 4Fh, which the ROM keyword table calls STATUS). It then calls CHRGET and requires
   the next element to be the name `P 03 LAY`, followed by `(n)` (section 3.8).
3. Otherwise: if `[15A0]` is still CC00:17AD (no later extension took the hook), error
   **33 "Feature not available"**. Else `clc; retf`.

The function returns an integer in FAC (`[1414]=2`, `[141A]`) and returns CF=1.

In ROM BASIC, `PLAY(n)` inside an expression is lexed as the array element PLAY(n) (CHRGET
class 2, auto-DIM, value 0). The function is written `STATUS PLAY(n)`: the tokeniser turns
STATUS into FF CFh, the function hook then reads the name PLAY and `(n)` (verified with uruma,
section 8).

##### 2.3 Error hook CC00:18A7 (called from E800:3AE3 when [15CA] is not 0)

**Every** ROM-raised error and warning, trapped by ON ERROR or not, does the following first:
1. CC00:0101: if allocated, INT D2h AX=0200h (stop all sound, section 6).
2. CC00:04B9: reset the voice table. If allocated, reload voice 0 into FM channels 0-2.
3. CC00:0123: MML defaults.
4. `[15CA] = 0`, then the error is re-raised through the ROM:
   * DX = FFFFh (warning form, e.g. overflow during arithmetic): INT C4h DI=4 (E800:3AC0).
     The ROM prints the warning and returns. The hook then rearranges the stack so that its
     `retf` returns straight to the ROM routine that raised the warning (CC00:1948-195E).
     Execution continues, but **the music has been stopped**.
   * Otherwise: INT C4h DI=0 with the same AL. This is normal error processing: ON ERROR
     trap or message, no return.

`[15CA]` is set to 1 again at every engaged statement (CC00:01D1). While buffers are
allocated that is every statement.

**The extension's own errors 132-134** do not go through the ROM. CC00:1C4F is a copy of
the ROM error routine:
* It sets ERR=[06E2], ERL=[06E0] (and [06DE]), [06F8]/[0762]=[06EC], [06FA]=[06EE],
  [06FC]=[06E6]=[06F0], [06FE]/[0764]=[06E8].
* If ON ERROR is set (`[0700]` not 0) and not already in the handler (`[06D4]` toggled 0->1):
  `[06E6]=[06F0]`, BX=[0700], INT C4h DI=1Bh (jump to the handler). **Sound is not stopped**
  in this case.
* Otherwise: CC00:0123, CC00:0101 (stop sound), CC00:04B9. Then the console and printer are
  reset like the ROM does (CC00:1A7A, 1C45, INT C4h 41h). The message comes from the table at
  CC00:1D1F ({code, length, text}: 84h "Sound buffer overflow", 85h "Sound buffer not
  allocated", 86h "Out of octave"), plus `" in "` + line when ERL is not FFFFh, plus CR LF.
  This goes to the console (INT C4h 3Ch), then BEL (07h), then INT C4h DI=1Eh (Ok loop).
  There is no warning form.

`ERROR 132`, `ERROR 133` and `ERROR 134` (only while allocated, CC00:1704) also take this path.
Other ERROR codes go back to the ROM, which re-evaluates the expression.

#### 3. Statements and functions

Common rules:
* Every VOICE form and every PLAY string form gives error 133 if `[W+346] = 0`.
* PLAY ON/OFF/STOP/ALLOC and ON PLAY work without buffers.
* Range errors give 5 (Illegal function call). Shape errors give 2 (Syntax error).

##### 3.1 PLAY ALLOC s0[,s1[,s2[,s3[,s4[,s5]]]]] (CC00:03C7)

`ALLOC` is the variable-name form `'A' 04 'LLOC'` (CC00:0378-038E).

1. Zero W+300..30B. Up to 6 arguments:
   * An argument is empty if the next raw byte is `,`, 00h, `:`, `#` or `;`, or a token other
     than A1h (FN), BAh (NOT), DDh (USR) or F0h-FFh. An empty argument is 0 (CC00:19BE).
   * Otherwise the argument is an expression, CINT'ed.
   * Size_i = (v+1) & FFFEh (rounded up to even, CC00:03F4-03FB).
   * A 7th argument gives Syntax error.
2. Total T = sum of the sizes (16-bit, wraps). Paragraphs P = ((T+15) >> 4) + 20h. If
   `[1404] + P > [1402]`, error 5 (CC00:0426-0435). The buffers live **between BASIC's memory
   top [1404] and the physical top [1402]**, at segment `B = [1402] - P`. A program has to
   lower [1404] first with `CLEAR` (memory-top argument) **[I]**. [1404] is not changed.
3. If already allocated: CC00:0117 = MML defaults + INT D2h AX=0201h (stop, section 6).
4. `[W+346] = 1`, `[W+310] = B`. Channel i: `seg = B+20h`, `start = sum of sizes of channels
   < i`, `size = Size_i` (CC00:0456-0475). The first 20h paragraphs (B:0000-01FF) are the MML
   staging area (6 x 40h bytes). A channel with size 0 is "not allocated": PLAY on it gives
   error 133, and PLAY(n) / ON PLAY(n,...) on it give error 133.
5. `[W+349] = 3Fh` (all MF).
6. Hook INT 83h. If the INT 83h vector offset is not 18C4h, save the old vector at W+3F0 and
   set it to CC00:18C4 (CC00:047B-04A3).
7. MML defaults. INT D2h AH=0 with ES = W-seg (full BIOS and hardware init, section 1.2).
8. Voice table reset CC00:04B9. For n = 0..81, entry n = {offset from the ROM pointer table
   CC00:1D64[n], CS, 1}. Because it is allocated, INT D2h AH=16h loads voice 0 (ES:BX =
   CC00:[1D64], DL=1) into FM channels 2, 1, 0.

There are no default sizes. An omitted size is 0.

##### 3.2 PLAY [#k,] [a$][,b$][,c$][,d$][,e$][,f$] (CC00:051E)

* `PLAY` with nothing after it: Syntax error.
* Optional `#k` (CC00:06A7). The bytes must be `#` followed by a one-digit constant byte
  10h-12h (digits 0-2 are stored as 10h+d). Then a `,` is required, else Syntax error. A
  digit outside 0-2 gives Illegal function call. Effect: an **immediate** write of
  reg 27h = (current & 3Fh) | (k << 6), through INT D2h AH=11h. k=1 selects FM channel 3
  special mode and k=2 selects CSM mode. Channel 3's per-operator F-numbers (A8h-AEh) are
  never written by the BIOS **[I]**.
* If not allocated: error 133.
* Arguments: each one is empty (the next raw byte is `,`) or a string expression. A
  non-string gives Type mismatch (CC00:1439). A string for a channel whose size is 0 gives
  error 133 (CC00:06E7). A 7th argument gives Syntax error.

**Compile and queue loop** (CC00:052C-069F):
1. Reset: staged counts W+316+4i = 0, `[3B2]=0`, `[3B4]=B`, `[3B6]=0`. MML frame pointers
   `[W+350+4i] = [W+352+4i] = [06E6] - 8i`.
2. **First pass**: for each argument in channel order, evaluate it, push a string frame and
   compile it (CC00:0ADB) until the string ends or **58 or more bytes** have been staged for
   that channel in this pass (CC00:0B0E). In the second case bit i of `[W+3B3]` is set and
   the channel's position is kept for the next pass.
3. **Room check** (CC00:0A59). For each channel i:
   * If `free = size - queued` is at least the staged count, continue.
   * Else, if size < staged: error 132 "Sound buffer overflow".
   * Else, if the channel is MF (bit i of `[W+349]`): busy-wait on this channel until room
     appears. The wait polls no events and cannot be broken **[V]**.
   * Else (MB): error 132.
4. INT D2h AH=01h with ES:BX = W+310 (all six channels at once, BIOS CEE0:02F7). The BIOS
   appends each channel's staged bytes to its ring (with wrap-around), marks the channel
   active (+1F=FFh, +13=FFh), clears the pause flag, and enables the timer interrupts. Then
   **`[W+3A1] = 0`**, which clears the ON PLAY(n) channel flags (CC00:05FB-0600).
5. If any bit of `[W+3B3]` is set: reset the staging (as in step 1, but the string frames are
   kept), re-copy each pending channel's current string and continue compiling it. Go to 3.
6. Afterwards: if any channel is MF, loop (CC00:0687-069D):
   * INT C5h DI=1: ROM event poll. The STOP key etc. can break out here.
   * INT D2h AH=1Ah (resume; does nothing unless paused).
   * Continue the loop while any **MF** channel has bytes queued (+08 not 0) or is busy
     (+13 not 0).

   So the default (all MF) **blocks until the music on every MF channel has finished**.
   With MB the statement returns once everything is queued.

Errors during compile happen after earlier passes were already queued, so partial music
plays. Channel state (octave, L, transpose, MB/MF, BIOS tempo, volume, voice) persists from
one PLAY to the next.

##### 3.3 PLAY ON / PLAY OFF / PLAY STOP (CC00:0394-03C5)

These are the ROM tokens BDh, BFh and D1h after PLAY.
* `PLAY ON`: if state is not 40h and `[347]` is not 1, then `[347] = 2`. It takes effect at
  the **second** following statement start (section 3.5). So `PLAY ON:RETURN` arms the trap
  only after the RETURN.
* `PLAY OFF`: `[347] = 0`, state = 80h.
* `PLAY STOP`: if state = 40h, state = 20h.

##### 3.4 ON PLAY(n,m) GOSUB target (CC00:15A7)

Only taken when the text after ON is `P 03 LAY` and CHRGET returns class 2 (array form,
`PLAY(`). Anything else goes to the ROM.

* n: integer expression. 0-8 or negative is allowed. 9-32767 gives Illegal function call.
  * n = 1..6: `[W+20h*(n-1)+4]` (size) must not be 0, else error 133. Then m must be at most
    that size, else Illegal function call.
  * n = 0 or negative: m must be at most at least one of the six words W+4, W+8, ..., W+18h
    (the loop steps 4 instead of 20h). In practice m must be at most the size of channel 0
    **[V, bug]**. Else Illegal function call.
  * n = 7, 8 pass the range check but index past the channel blocks: the "size" read is
    W+C4h/W+E4h, and the BIOS call writes over W+CAh..CFh / W+EAh.. (BIOS globals).
    Behaviour is undefined **[V]**.
* `,m`: integer 0..32767 (negative gives Illegal function call), then `)`. Else Syntax error.
* `[3B8] = m`. All six BIOS callbacks are reset (INT D2h AH=1Dh: CC00:16B8, threshold 0,
  disabled). `[3BA] = n` (FFh for negative). If n is 1..6: INT D2h AH=1Dh for channel n-1
  with threshold m | 8000h and callback CC00:16B8.
* The next token must be GOSUB (A4h), else Syntax error.
  * `GOSUB 0` (line-number constant 0): state = 80h, handler `[336] = 0`.
  * Otherwise, a line number or label goes to the line pointer `[336]` (INT C4h 38h).

  ON PLAY does **not** change the ON/OFF state otherwise (initially OFF). PLAY ON is needed.

##### 3.5 Trap semantics (statement hook, CC00:01E0-0279)

These checks run at the start of every statement while allocated, after the ROM's own event
poll:
1. If `[347] = 1`: state = 40h (ON) and `[3A1] = 0`. Then `[347] >>= 1`.
2. Skip the rest if state = 80h, or direct mode (`[06E4] = FFFFh`), or `[336] = 0`.
3. If `[348] = 1` (pending): fire if state = 40h.
4. Else evaluate the condition (CC00:1756). If true: fire if state = 40h, else (STOP) set
   `[348] = 1`.

Conditions:
* **n = 1..6**: fire if bit n-1 of `[3A1]` is set. The BIOS calls the callback each time it
  fetches a command byte (or several) for that channel and afterwards the channel's queued
  byte count is at most m (CEE0:07AB-07DC). The callback sets bit n-1 (CC00:16B8). `[3A1]` is
  cleared by every PLAY flush and by the enable step 1.
* **n = 0**: fire if the **largest** queued byte count over the allocated channels is at
  most m.
* **n negative**: fire if the **smallest** queued byte count over the allocated channels is
  at most m (initial value FFFFh).

m counts **bytes of compiled MML** in the ring (section 4.3), not notes. A note is 2 bytes.

**Fire** (CC00:022F):
1. state = 80h (OFF), `[348] = 0`, `[3A1] = 0`.
2. `[06E6] = [06F0]`, then push an 8-byte GOSUB frame (Out of memory if below [06AA]):
   `A4h, 08h, word = W+334 contents (= 0080h), [06EE] (start of the interrupted statement),
   [06EC] (its line)`.
3. INT C4h DI=1Bh with BX = `[336]`: continue at the handler line.

RETURN resumes at the start of the interrupted statement, which has not run yet. The frame's
"trap entry" word is the value 0080h instead of an address. ROM RETURN therefore clears bit 0
of byte 0060:0080 (scratch area, harmless) and re-arms nothing. **The handler has to execute
PLAY ON** to receive the next event.

**CC00:1788** (init, RUN, NEW, LOAD, CHAIN, END): state = 80h, `[335] = 0`, `[336] = 0`,
`[3BA] = 0`, `[348] = 0`. The BIOS callbacks and `[3B8]` are not touched.

##### 3.6 VOICE (CC00:0757)

Error 133 if not allocated. The forms are told apart by the element after VOICE:

* **VOICE n, A%** (CC00:07C4): n = integer 0..81, else Illegal function call. A `,` is
  required. Then a **bare array name** (CHRGET class 0, written without parentheses) that
  must already exist, else Syntax error. The array data must be at least 100 bytes, else
  Illegal function call. The element type is not checked: the data is used as 16-bit words.
  * Voice table entry n becomes {offset 0, array data segment, format 0}. This is **by
    reference**: the BIOS reads the array whenever this voice is loaded later.
  * Every FM channel 0-2 whose `[380+ch]` is n is reloaded at once (INT D2h AH=16h, DL=0).
* **VOICE COPY n, A%** (COPY token 85h, CC00:087D): same parsing. It copies voice n's 50
  parameters into the array as 50 words:
  * From a ROM record: bytes sign-extended, except element 20 which is the word stored at
    record bytes 20-21.
  * From an array entry: a plain 50-word copy.
* **VOICE LFO ch [,wave][,delay][,speed][,pm][,am][,pmmul]** (name `L 02 FO`, CC00:0912):
  * ch is an integer 0..6, else Illegal function call. The BIOS channel is ch-1, so 1-6 are
    meaningful. ch = 0 becomes channel FFh, an out-of-range write **[V]**.
  * Up to six comma-separated optional values follow. An empty value (`,,`) skips that
    parameter. VOICE LFO with no values at all gives error 22 "Missing operand". A
    non-punctuation byte where a `,` is expected gives Syntax error.
  * Ranges (else Illegal function call): wave 0-5, delay 0-255, speed 0-3FFFh, pm -128..127,
    am -128..127, pmmul 0-15.
  * Each given value is written **immediately** with INT D2h AH=18h to parameter p10, p15,
    p20, p25, p30, p35 respectively. Each write also switches that channel's LFO on.
* **VOICE REG r, v** (`R 02 EG`, CC00:08DD): r and v are integers 0..255 (unsigned check),
  else Illegal function call. A `,` is required. Immediate OPN register write through
  INT D2h AH=11h. For reg 27h only bits 7-6 come from v; bits 5-0 keep their current value.
* **VOICE INIT** (`I 03 NIT`, CC00:07B0): `[3B3] = 0`, then the voice table reset with voice
  0 reloaded into FM channels 0-2 (CC00:04B9).
* `VOICE` alone gives Syntax error.

##### 3.7 SOUND reg,val

**Not implemented in this ROM.** The ROM has no 'S'/'OUND' match and SOUND is not a ROM BASIC
keyword. On this ROM a SOUND statement is an implicit LET and gives Syntax error. Programs
that use SOUND need another extension or disk BASIC **[I]**. The equivalent here is
`VOICE REG r,v`.

##### 3.8 PLAY(n) function (CC00:17E5, reachable as described in 2.2)

* n = 1..6: bytes queued in channel n-1 (`+08`). Error 133 if the channel size is 0.
* n = 0: the largest queued count over the allocated channels.
* n negative: the smallest. For both, error 133 if nothing is allocated.
* n = 7 or 8: Syntax error. 9..32767: Illegal function call.
* A missing `)`: Syntax error.

##### 3.9 Interaction with ROM statements (taken only while allocated, except CLEAR)

| Statement | Extension action before the ROM runs it |
|---|---|
| CLEAR (any time) | Restores INT 83h if allocated; `[346] = 0`; MML defaults; voice table reset (no reload). **No BIOS stop call**: queued music keeps playing until the queue runs out, from a buffer the program no longer owns **[V]** (CC00:171D) |
| END | ON PLAY reset (1788), then exactly like CLEAR |
| RUN, NEW, LOAD, CHAIN | ON PLAY reset only. Allocation, queued music and voices stay |
| STOP (bare, end of statement) | INT D2h AH=19h (pause), then the ROM STOP. `STOP ON/OFF` etc. go straight to the ROM |
| CONT | If `[06F2]` is not 0: INT D2h AH=1Ah (resume), then the ROM CONT. Else the extension raises error 17 itself |
| ERROR 132-134 | Extension error path (2.3). Other codes go to the ROM |
| any error or warning | Stop all sound (2.3) |

**INT 83h hook CC00:18C4** (installed by PLAY ALLOC):
1. `cli`. Temporarily restore the original vector, `int 83h` (keyboard pump + collect events).
2. If `[0060:044A]` bit 15 (STOP key pending) is set: INT D2h AH=19h (pause).
3. Put CS:18C4 back, `sti`, `iret`.

So a STOP-key break pauses the sound, and CONT resumes it.

#### 4. MML

##### 4.1 Lexical rules (CC00:113E, 14EE, 1168, 11D7)

* The string is copied to 0060:0000 (up to 255 bytes, plus a terminating 0) and read from
  there. Spaces are skipped everywhere. Lower case letters are upper-cased.
* Command letters: `@`, A-Z, plus these symbols, which are mapped before dispatch: `_`
  (transpose), `!` (LFO on), `*` (LFO off), `{` and `}` (braces), `>`, `<`. Any other byte
  gives Syntax error. H, I, J, N, U and W are Syntax error. There is no `&`, `N`, `.` alone,
  or `,`.
* **Numbers, small form** (CC00:1168, used by most commands): decimal digits. Per digit,
  `v = (v mod 256) * 10` as an 8-bit multiply. A result above 255 gives Illegal function call.
  Then the digit is added to the low byte **without** a carry check. So 256..259 wrap to 0..3,
  while 260 and above give an error. After the number, `;` characters are skipped.
* **Numbers, large form** (CC00:11D7, used by M and the value of Z): 16-bit, overflow above
  65535 gives Illegal function call.
* **No digits**: if the next character is `=`, it reads `=name;` (CC00:1260):
  * A name of up to 40 characters: letters, digits, `.`. `_ * ! { } > <` are also accepted
    and stored in their mapped form, so such names never match.
  * Then an optional `% # $` suffix, else the DEFtype table [06B6+letter-'A']. A `!` suffix
    is impossible (mapped as above).
  * Then `;` is mandatory (else Syntax error). The **simple** variable must exist (it is not
    created), else Illegal function call. Its value is loaded into FAC and CINT'ed (16-bit
    unsigned for the large form).

  Otherwise the result is "no number" with CF set. What that does depends on the command.

##### 4.2 Commands (dispatch table CC00:0B2C, index = mapped char - 40h)

In this table "len" means: a length number 1-64 converted to ticks = **192 div n** (integer
division). 0 or above 64 gives Illegal function call. With no number, len is the channel's
default `[372+ch]`. This is followed by any number of `.` and `;`: each `.` adds `c >>= 1`,
where c starts at the base length, so `.` adds len/2 and `..` adds another len/4. `;` is
ignored. Then any number of `^n`, each adding 192 div n with its own dots (`^` with no number
adds 0). **All sums are 8-bit and wrap modulo 256** (e.g. `C1.` = 288 -> 32).

| Cmd | Syntax and range | Emits (section 4.3) | Notes |
|---|---|---|---|
| A-G | note `[+ # -]` [len] | note N, len | N = (octave-1)\*12 + {C0 D2 E4 F5 G7 A9 B11} + accidental (+1 for `+`/`#`, -1 for `-`; one only). **N above 96 or below 0** gives error 134 and resets the octave to 4. Then the transpose `[38E]` is added with no check (CC00:0C1A-0C69) |
| R, P | rest [len] | 80h, len | |
| K | K n, n = 0..96 | n, 00h | Note number n with BIOS default length (0 = channel default). No length suffix, no transpose. With no number: Syntax error |
| L | L n [dots] | 83h, len | Sets `[372]` and the BIOS default. `L` with no number gives length 0 (a 0-tick note) **[V]** |
| O | O n, 1..9 | none | `[378] = n`. 0 or above 9: Illegal function call. With no number: Syntax error |
| > | | none | octave+1. Above 9: error 134 (octave reset to 4) |
| < | | none | octave-1. Below 1: error 134 (octave reset to 4) |
| T | T n, 32..255 | 84h, n | Global tempo (the BIOS timer is shared). With no number: Syntax error |
| Q | Q n, 1..8 | 82h, n-1 | Gate (n/8 of the length). With no number: Syntax error |
| V | V n, 0..15 | FM: 8Ah, n\*8. SSG: 81h, 08h+(ch-3), n | FM: carrier TL becomes 127-8n (section 5). SSG: fixed volume n (envelope mode off). With no number: Syntax error |
| @V | @V n, 0..127 | FM: 8Ah, n. SSG: nothing | Fine FM volume, carrier TL = 127-n |
| @W | @W [len] | 89h, len | Extend: keeps the current key state for len ticks, then key-off (BIOS AH=1Eh) |
| @ | @n, n = 0..81 | 85h, fmt, off.lo, off.hi, seg.lo, seg.hi (from voice table entry n) | `[380+ch] = n`. The BIOS ignores it for SSG. With no number: Syntax error. Above 81: Illegal function call |
| S | S n | SSG: 81h, 08h+(ch-3), 18h; then 81h, 0Dh, n | Envelope mode on and envelope shape n (0..15, else Illegal function call; no number = 0). FM: the number is read and ignored (no range check) |
| M | MB / MF | none | MB clears and MF sets bit ch of `[349]` (background / foreground) |
| M | M n, 1..65535 | SSG: 81h, 0Ch, n.hi; 81h, 0Bh, n.lo | Envelope period. 0 gives Illegal function call. A second number directly after it is read and discarded (CC00:0D35). FM: no output. `M` at the end of the string: Syntax error |
| Y | Y r,v (0..255 each, `,` required) | 81h, r, v | Raw OPN register write at play time |
| Z | Z i,v (i 0..49, v 0..3FFFh, `,` required) | 86h, i, v.lo, v.hi | Set voice parameter i of this channel at play time. **Also switches the LFO on** (BIOS AH=18h). Not limited to FM (section 5) |
| X | `X=name$;` | none (pushes a string) | Plays the string variable `name$` as a substring. The `=name;` form is mandatory. Without it, CF is set and the current FAC (normally the PLAY argument string itself) is pushed **[V]**. A non-string gives Type mismatch. Each level takes 40h bytes of the BASIC control stack; below [06AA] gives Out of memory. When the substring ends, the outer string is re-copied and continued |
| _ | `_x[+#-]`, x = A..G | none | Transpose = key of x relative to C, chosen in -6..+5: A -3, B -1, C 0, D +2, E +4, F +5, G -5. `+`/`#` add 1 (5 wraps to -6), `-` subtracts 1 (-6 wraps to 5). Applies to later A-G notes on this channel |
| ! | | 87h | LFO on |
| * | | 88h | LFO off |
| { | `{...}`[len] | 83h, per-note | Scans ahead (without expanding X) for the matching `}`: missing or empty gives Syntax error. Total = len after the `}` (dots apply, `^` does not). count = number of A-G, R, P letters in between (CC00:1029). `_x` skips its letter. `@x` skips its next character and is not counted. The intended `@W` test is broken: `dec cx` overwrites ZF. If an `@x` pair ends exactly at the `}`, the count goes up by one and the scan carries on past the `}` (cx wraps), counting any later A-G/R/P letters in the string **[V]**. count 0 gives Syntax error. Total < count gives Illegal function call. per-note = total div count (remainder dropped). Saves `[372]` in `[3A0+ch]` and sets `[372]` = per-note. Nesting gives Syntax error |
| } | `}`[len] | 83h, saved | Restores `[372]` from `[3A0+ch]`. Parses and discards the length. Without `{`: Syntax error |

The `{` save byte `[3A0+ch]` overlaps `[3A1]` (ch 1), `[3A3]` (ch 3) and `[3A5]` (ch 5).
For channel 1 the saved length is lost if a flush or an ON PLAY callback happens between `{`
and `}`, because `[3A1]` is cleared or OR'ed **[V]**.

##### 4.3 Compiled byte-code (stream per channel, BIOS interpreter CEE0:0059)

| Byte(s) | BIOS function | Meaning |
|---|---|---|
| 00h-7Fh, len | 13h | Note number N (0 = O1 C), len ticks (0 = channel default +11) |
| 80h, len | 13h | Rest |
| 81h, r, v | 11h | OPN register write (reg 27h: only bits 7-6 from v) |
| 82h, q | 12h | Gate q (stored only if at most 7) |
| 83h, n | 14h | Channel default length +11 = n |
| 84h, t | 15h | Tempo t |
| 85h, f, ol, oh, sl, sh | 16h | Load voice from sh:sl:oh:ol, format f (0 = word array, else ROM bytes) |
| 86h, i, vl, vh | 18h | Set voice parameter i = vh:vl, then LFO on |
| 87h | 1Bh | LFO on |
| 88h | 1Ch | LFO off |
| 89h, len | 1Eh | Extend current note (@W) |
| 8Ah, x | 1Fh | Set all carrier TL parameters to x (FM volume) |
| 8Bh-FFh | none | Ignored (one byte) |

A command cut short by an empty ring is dropped (CEE0:0134). Transposed notes outside 0..7Fh
become command bytes. Values 81h-8Ah are then executed and 8Bh-FFh ignored, and the length
byte is then read as the next command **[V]**.

##### 4.4 Player (BIOS)

**Interrupt** (CEE0:067A, OPN timer IRQ):
1. Mask the board IRQ, `sti`. Disable the timer IRQ enables (reg 27h &= F3h). Read the
   status (188h) & 3, reset those flags in reg 27h, re-enable both IRQ enables.
2. If the timer A flag is set: tempo tick (CEE0:0701). Else, if the timer B flag is set: LFO
   tick (CEE0:07F3). If both are set, only timer A is processed.
3. Exit (CEE0:06C3):
   * If paused (`[CC] = FFh`), or the last timer-A pass found everything idle (`[2D8] = 0`)
     and this interrupt was not timer-B-only: disable the timer IRQ enables, reset both
     flags, and key off all six channels (**auto-stop**). Timers keep counting; AH=01h
     re-enables the IRQs.
   * Unmask the IRQ. EOI: master `out 00h,20h`, or slave `out 08h,20h` and then, if the slave
     ISR is 0, `out 00h,20h`.

**Tempo / tick** (BIOS AH=15h -> CEE0:0410, 09A8):
* Find the smallest n >= 1 with `8*floor(8685/(T*n)) < 1024`.
* Timer A is loaded with `NA = 1024 - 8*floor(8685/(T*n))` (reg 24h = NA >> 2, reg 25h =
  NA & 3).
* `[CD] = n`. A tick is processed every n timer-A overflows (`[CE]` countdown).
* Timer A period = 72*(1024-NA)/φM with φM = 3.9936 MHz (18.03 µs per count) **[I,
  datasheet]**. So tick ≈ n*8*floor(8685/(T*n))*18.03 µs ≈ **1.2525/T s**.
* With 192 ticks per whole note (48 per quarter), T is quarter notes per minute.
* Samples:

  | T | n | NA | tick |
  |---|---|---|---|
  | 120 | 1 | 448 | 10.38 ms |
  | 255 | 1 | 752 | 4.90 ms |
  | 32 | 3 | 304 | 38.94 ms |
  | 64 | 2 | 488 | 19.33 ms |
  | 150 | 1 | 568 | 8.22 ms |

* The default after init is T = 120. Reg 27h bit 0 is cleared, the timer reprogrammed, then
  bit 0 set. `[CE] = 0`.

**Tempo tick** (CEE0:0701), for ch = 0..5:
1. Channel not active (+1F not FFh): only accumulate activity.
2. If +14 = 0 (needs a command): fetch and execute commands (CEE0:0059) until a note or
   rest starts or the ring is empty. After each fetch, if the callback is enabled and
   (threshold & 7FFFh) >= queued, far-call the callback with AX = channel. If the ring is
   empty and nothing is sounding: +13 = 0.
3. Sounding (+14 not 0):
   * If counter +15 >= gate +17 and +14 is not 7Fh: +14 = 7Fh and key off.
   * Then if counter < length +16: counter++.
   * Else (note finished): +14 = 0, key off, LFO restart (+18 |= 3), counter = 0. If bytes
     remain, fetch the next command **in the same tick**. Else +13 = 0 and +1F = 0.
4. Activity `[2D8] += queued | +14`.

A note of length L therefore occupies exactly L ticks. Consecutive notes join without a gap.
Exception (CEE0:07DD-07F0): if a note's bytes were the **last bytes in the ring** when it was
fetched, its counter is not advanced in the fetch tick. That note (and its gate) runs **L+1**
ticks **[V]**. A channel whose ring runs dry after a non-note command stays "active"
(+1F = FFh). Each later tick then tries an empty fetch and runs the callback check again.
Key-off happens at tick `G = floor(L*(q+1)/8)` (8-bit L, q = gate 0-7, default 6 -> 7/8), or
at the end of the note if G >= L. **G = 0 means key-off in the same tick as key-on.**

**Note start** (BIOS AH=13h, CEE0:0439):
1. Key off first. +10 = N. Length 0 means +11. +16 = length.
2. Rest (N = 80h): +14 = 7Fh, counter 0, nothing else.
3. FM (ch 0-2): block = N div 12, f = F-number table[N mod 12]. Write reg A4h+ch =
   (f >> 8) | (block << 3), then A0h+ch = f & FFh. +1D = that word.
4. SSG (ch 3-5): period = SSG table[N]. Write reg 2(ch-3) = low, 2(ch-3)+1 = high. +1D =
   period.
5. Gate +17 = (length*(q+1)) div 8. Counter = 0.
6. Key on:
   * FM: reg 28h = ((p5 & 0Fh) << 4) | ch. p5 is the voice's operator mask, normally 0Fh.
   * SSG: clear the channel's tone-disable bit in reg 07h (store it at W+238), write reg
     08h+(ch-3) = the shadowed volume (W+D4..D6), and re-write reg 0Dh with its current value
     to retrigger the envelope.
7. +14 = FFh, +18 |= 3 (LFO restart).

**Key off** (CEE0:0EC8):
* FM: reg 28h = ch (all operators off).
* SSG: reg 08h+(ch-3) = 0 (raw write, the shadow keeps the set volume) and set the
  tone-disable bit in reg 07h.

**Volume mapping:**
* FM `V n` makes the carriers' TL parameter 8n, so register TL = 127-8n (V15 -> 7, V0 -> 127).
  `@V n` makes TL = 127-n. It is applied to every carrier of the current algorithm (CEE0:061F):
  * ALG 0-3: op4.
  * ALG 4: op4, op2.
  * ALG 5-6: op4, op2, op3.
  * ALG 7: all four.

  The voice registers are rewritten at once. Modulator TL is unchanged. Loading a voice (`@`)
  brings back the voice's own TLs.
* SSG `V n`: register value n (no envelope). `S`: register value 18h (envelope).
* Default SSG volume after init: 8.

**Frequency tables** (read them from the ROM):
* **FM F-number table**: CEE0:1164 = ROM file offset **3F64h**, 12 little-endian words for
  C, C#, ..., B. Samples: C = 0269h, A = 040Eh, B = 048Dh.
  * f = F*2^(block-1)*φM/(72*2^20). This gives O4 C (N=36, block 3) ≈ 130.6 Hz and
    O4 A ≈ 219.6 Hz. The values are within 0.3% of `72*2^20*f/φM/2^(block-1)` **[I]**.
* **SSG period table**: CEE0:1094 = ROM file offset **3E94h**, **104** words for N = 0..103.
  * Entry N for N >= 12 is exactly floor(entry[N-12]/2) **[V]**.
  * Entries 0-11 are close to `4 MHz/(64*f)` with C0 = 16.35 Hz, but not computed exactly
    (e.g. N0 = 3821 = 0EEDh, N9 = 2272, N45 = 284, N57 = 142, N96 = 14).
  * Tone = 3.9936 MHz/(64*period), so **O4 A ≈ 220 Hz**: FM and SSG agree.
* FM N above 95 gives block 8. That ORs 40h into reg A4h **[V]**.
* `K` and the A-G check allow N up to 96. A transpose can reach 101, which is still inside
  the SSG table.

**LFO** (timer B: NB = E3h -> 29*1152/φM ≈ 8.37 ms per tick **[I, datasheet]**; CEE0:07F3).
Per channel each timer-B tick, only when +18 bit 7 is set, the channel is sounding
(+14 not 0) and speed p20 is not 0 (otherwise restart state):
* **Restart (3)**: p15 = 1: start now. p15 = 0: phase = the global counter `[CF]` and
  accumulator = `[CF]`, run. Otherwise: delay counter = (p15-1)*4+1, low byte counted down
  once per tick, then start.
* **Start**: phase = 0. Accumulator = 7FFFh with direction -1 if wave = 4, else 0 with
  direction +1.
* **Run**: value v from the wave p10 (6 shapes):
  * 0 sawtooth. Accumulator += speed*direction; on sign change it is negated.
  * 1 square. Phase div (65535 div speed), bit 0: 0 -> +7FFFh, 1 -> -8000h.
  * 2 triangle. Accumulator += speed*direction; on sign change the direction is reversed.
  * 3 sample-and-hold random. Every (65535 div speed)\|1 ticks: seed = (seed*0383h) mod 7FFFh
    (signed).
  * 4 one-shot decay from 7FFFh to 0.
  * 5 one-shot rise then fall to 0.
* **PM**: if `+1B` (= p25*p35, 8-bit signed product) is not 0, the frequency register =
  base + ((v*depth/32767)*base/32767), 16-bit, written like a note.
  * For FM, "base" includes the block bits **[V]**.
* **AM** (FM only): for each operator k, s = ((p(46+k) & 0Fh)*p30 div 15) taken as an
  **unsigned** byte, then s = s*v/32767. TL register = TL + (s_lowbyte_signed*TL)/127, where
  TL = 127 - p(26+k).
* LFO on/off: `!`/`*`, BIOS 1Bh/1Ch, VOICE LFO, `Z`, and **every voice load** (AH=16h ends by
  switching the LFO on). Voices with p20 = 0 (e.g. the default voice) therefore have no
  audible LFO.

##### 4.5 Pause and resume (BIOS AH=19h, 1Ah)

* AH=19h only sets `[CC] = FFh`. The next timer interrupt stops the timers and keys off all
  channels. The queue is kept.
* AH=1Ah, if paused:
  * `[CC] = 0`.
  * Reg 28h is written three times with byte +33h of FM voice store 0 (normally 0, i.e. key
    off for FM ch 1; the restore is buggy **[V]**).
  * Reg 07h = W+238.
  * Re-enable the timer IRQs.

  Notes resume at the next tick, from where they were.

#### 5. Voices

**ROM voice data:**
* Pointer table CC00:**1D64**: 82 words (voices 0-81), offsets in CS.
* Records at CC00:**1E0A**-2BC8: 69 records of **51 bytes**. Voices 13-81 are records
  0-68 in order.
* Voices 0-12 are aliases of records:

  | Voice | Record | Voice | Record | Voice | Record |
  |---|---|---|---|---|---|
  | 0 | 33 (= voice 46) | 5 | 19 (32) | 10 | 28 (41) |
  | 1 | 9 (22) | 6 | 21 (34) | 11 | 33 (46) |
  | 2 | 12 (25) | 7 | 23 (36) | 12 | 34 (47) |
  | 3 | 15 (28) | 8 | 25 (38) | | |
  | 4 | 17 (30) | 9 | 26 (39) | | |

* **The default voice is voice 0** (record at CC00:249D). It is loaded into FM channels 0-2
  by PLAY ALLOC, VOICE INIT and every error.

**Parameter layout** (50 parameters p0..p49; BIOS CEE0:0F72):
* Record byte = p for p <= 19; p20 is a word in bytes 20-21; byte = p+1 for p >= 21. In a
  user array, element i = p_i (words; only the low byte is used except element 20).
* The parameters form 10 rows of 5: {channel parameter, op1, op2, op3, op4}. op1-op4 are
  algorithm operator numbers, at register offsets +0, +8, +4, +Ch.
* "Inverted" means register = max - value, so larger values are faster or louder.

| p | Meaning | Register |
|---|---|---|
| 0 | FB/ALG (raw) | B0h+ch = p0 |
| 1-4 | AR, inverted 1Fh | 50h+off = (p31-34 << 6) \| (1Fh - AR) |
| 5 | key-on operator mask (low 4 bits) | reg 28h at key-on |
| 6-9 | DR, inverted 1Fh | 60h+off |
| 10 | LFO wave 0-5 | |
| 11-14 | SR, inverted 1Fh | 70h+off |
| 15 | LFO delay | |
| 16-19 | RR, inverted 0Fh | 80h+off = ((0Fh - SL) << 4) \| (0Fh - RR) |
| 20 | LFO speed (word, 0 = no LFO) | |
| 21-24 | SL, inverted 0Fh | (in 80h, above) |
| 25 | PM depth (signed) | |
| 26-29 | TL, inverted 7Fh | 40h+off = 7Fh - TL |
| 30 | AM depth (signed) | |
| 31-34 | KS (raw) | (in 50h, above) |
| 35 | PM multiplier 0-15 | |
| 36-39 | MUL (raw) | 30h+off = (DT << 4) \| MUL, 8-bit |
| 40 | unused | |
| 41-44 | DT (raw, signed) | (in 30h, above). DT -1 lands in register field 7 (= -3 on the chip) and -3 in field 5 (= -1): the BASIC values are written raw **[V]** |
| 45 | unused | |
| 46-49 | AMS per operator (low 4 bits, LFO AM only) | |

Notes on this layout:
* Every register value is computed with 8-bit arithmetic and no masking. An out-of-range
  value spills into neighbouring bits.
* Sample: voice 13 has p0 = 3Ch (FB 7, ALG 4), p5 = 0Fh, and p20 = 0.
* The voice store byte +32h (p49, AMS of op4) is overwritten by every reg 28h write for that
  channel (key-on value (mask << 4)|ch, key-off value ch). So op4's AMS is effectively ch
  after the first note **[V]**.

**Loading a voice** (BIOS AH=16h, CEE0:0509; ignored for ch >= 3):
1. Copy 50 parameters into W+100h+34h*ch.
2. Write all FM registers in the order B0h; 50h, 60h, 70h, 80h, 40h, 30h for op4, op3, op2,
   op1 (each group in that order).
3. Recompute PM depth and switch the LFO on.

The voice table and its by-reference arrays are reset to the ROM voices by CC00:04B9
(PLAY ALLOC, VOICE INIT, CLEAR, END, any error).

#### 6. Synchronisation, stop paths, what ROM BASIC has to provide

* **Sync:** all channels advance on the same tick. A PLAY statement queues all its channels in
  one INT D2h AH=01h call, with the IRQ masked. Channels stay aligned only if their strings
  have equal total length. An idle channel starts its new data at the next tick, while busy
  channels continue their queues. Nothing realigns channels.
* **Buffer full:** MF (default) busy-waits (no events). MB raises error 132. A chunk that can
  never fit (ring smaller than the staged chunk) raises error 132 in both modes. The staged
  chunk is at most about 63 bytes, so rings under about 64 bytes are risky.
* **End of PLAY:** if any channel is MF, PLAY waits until every MF channel is empty and
  silent, polling ROM events (INT C5h).
* **Stop all (BIOS AH=02h, CEE0:0384)**, used by errors and by PLAY ALLOC re-allocation:
  1. Disable the timer IRQs and reset the flags.
  2. For each channel: read/queue 0, +13 = +1F = +14 = 0, FM TL = 7Fh, key off.
  3. If the caller's **BL** is not 0, re-initialise as AH=0 does (clear W+100h-2FFh, channel
     defaults, OPN register init, T120), without re-installing the vector. BASIC calls it
     with AX = 0200h or 0201h and does not set BL, so whether this happens depends on
     leftover register contents **[V]**.

  BASIC always reloads voice 0 into FM ch 0-2 right afterwards (CC00:04B9 or 00AA/04AD).
* **STOP key / STOP / CONT:** pause and resume (sections 3.9 and 4.5).
* **CLEAR / END:** BASIC forgets the buffers. The music already queued keeps playing.
* **RUN / NEW / LOAD / CHAIN:** only ON PLAY is reset. Music, allocation and voices continue.
* **What the ROM BASIC emulation must provide:**
  * The statement hook call at each statement start, with the trap check in it.
  * The error hook before error processing and warnings.
  * The function hook for PLAY(n).
  * Event polling through INT 83h (for the STOP-key pause), INT C5h (for the PLAY wait).
  * GOSUB frames compatible with RETURN.
  * The variables [06E4], [06E6], [06EC], [06EE], [06F0], [06F2], [0700], [06D4], [1402],
    [1404].

  The 0768h trap/hook table is only a chain mechanism between extension ROMs. ROM BASIC does
  nothing with it.

#### 7. INT D2h function summary (as used by the BASIC part)

The dispatcher is at CEE0:013D. AH=03h-0Fh and AH above 1Fh do nothing. All functions mask
the board IRQ during the call. 10h and 17h return BX. The others preserve the registers.

| AH | Inputs | Effect |
|---|---|---|
| 00 | ES = work segment | Full init (1.2), stores 0:05E0 |
| 01 | ES:BX = {seg, 6 x {offset, count}} | Queue data, unpause, start the timers |
| 02 | BL | Stop all; BL not 0 also re-inits |
| 10 | AL = reg | BL = register value (chip for regs up to 20h, shadow above) |
| 11 | AL = reg, BL = value | Write (27h: bits 7-6 only) |
| 12 | AL = ch, BL = q | Gate (if at most 7) |
| 13 | AL = ch, BH = note, BL = len | Start a note or rest immediately |
| 14 | AL = ch, BL = len | Default length |
| 15 | BL = tempo | Tempo |
| 16 | AL = ch, ES:BX, DL = format | Load voice (+LFO on) |
| 17 | AL = ch, BL = idx | BX = raw parameter |
| 18 | AL = ch, BL = idx, DX = value | Set parameter, rewrite the voice, LFO on |
| 19 | | Pause |
| 1A | | Resume |
| 1B / 1C | AL = ch | LFO on / off |
| 1D | AL = ch, ES:BX = callback, DX = threshold \| 8000h | Queue callback |
| 1E | AL = ch, BL = len | Extend the current note |
| 1F | AL = ch, BL = level | Carrier TL = level |

#### 8. Verified on the real ROM (OPN register logs and screens)

These were found or confirmed by running the same programs on the real ROM BASIC with
SOUND.ROM mapped (`pc-98 n88 basic rom` + `pc-98 sound bios=true`) and on the emulation,
logging every write to ports 188h/18Ah.

* **Stop with BL != 0 (section 6):** BASIC's error hook, its own-error path and PLAY ALLOC
  (re-allocation) all reach INT D2h AH=02h with a non-zero BL, so the chip is initialised again
  (CEE0:01F1: work area, channel defaults, register clear, T120) and then BASIC reloads voice 0.
* **IRQ exit (CEE0:06C3):** the TL reset there (CEE0:0F08) uses the current-channel variable
  `[D1]` instead of the loop counter. After the channel loops it is 6, so the auto-stop at the
  end of the music writes only the key-offs (28h = 0/1/2 and the SSG volume/mixer writes).
* **VOICE n,A% reload (CC00:07FE):** the loop keeps the channel in BX and the load helper at
  0822 sets BX to the array offset (0). After a reload the loop continues with channel 1:
  with all three FM channels on voice n the order is 0, 1, 1 and channel 2 keeps its voice.
* **PLAY(n) function:** the tokeniser produces FF CFh (the function STATUS) followed by the name
  PLAY for `STATUS PLAY(n)`, and that is what the function hook accepts (2.2). uruma waits for
  the end of its music with `IF STATUS PLAY(0)<>0 THEN ...`. `PLAY(n)` alone stays an array.
* **STOP key during PLAY's wait:** the event poll goes to E800:155E with `[1428]` = 0: no
  "Break" message, back to "Ok", CONT gives "Can't continue". The music is stopped (BL = 0: no
  re-init, no voice reload) and the allocation stays.
* **The extension's own errors (132-134, CC00:1C88):** they go to the ON ERROR handler whenever
  one is set and not active, also in direct mode (ERL = 65535).
* **Installation with an auto-run line:** see "Sound board extension" in the main part: the
  newer DISK BASIC modules contain their own copy of the option-ROM scan (gamepack1 module
  1000:1F00: INT C6h DI=2Eh, then the CX != 0 case scans MSW4 bits 01/02/04/40/08/80/10/20
  through far calls to C000h + n*200h).
* Timing: T120 gives a tick of 10.368 ms (timer A NA from the tempo divider), timer B 8.352 ms;
  a quarter note at T120 is 498 ms with the key-off at 7/8 (Q8 default 6).
