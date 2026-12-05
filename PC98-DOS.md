# PC-98 MS-DOS 5.00A: IO.SYS notes for the DOSBox-X DOS emulation

Notes from a decompilation of NEC MS-DOS 5.00A (rea/Ghidra plus a memory
dump of the real system booted in DOSBox-X). They back the PC-98 parts of
the built-in DOS: INT DCh (`src/ints/bios.cpp`, `INTDC_PC98_Handler`), the
CON device (`src/dos/dev_con.h`) and the IO.SYS work area at segment 0060h.
No NEC or Microsoft code is copied.

Reference disks (read only): `~/emu/pc98a/boot.dsk` (1.2 MB, 1024-byte
sectors, files dated 1992-11-11) and `~/emu/pc98a/boot144.dsk` (1.44 MB,
files dated 1994-07-07). Both are MS-DOS 5.00A. IO.SYS, MSDOS.SYS and
COMMAND.COM differ between them. The product and revision numbers at
0060:0020h/0022h are 0104h/04h on boot.dsk and 0105h/05h on boot144.dsk.

Function names and the meaning of most variables follow "Undocumented
9801, 9821 Volume 1" (INTDC.TXT, in `~/doc/pc98/Collections`). Where that
text and the code disagree, the code wins.

## Method

- IO.SYS is a 64 KB image that loads at 0060:0000.
- The resident part after boot is 0060:0000-51CFh. Its code matches the
  file. Its data does not, because the init code fills it in.
- The second half of IO.SYS is the DOS kernel. It is moved to segment
  057Dh, so that file offset 6050h + x = 057D:x. MSDOS.SYS follows it at
  057D:6400h (MSDOS.SYS offset 333h = 057D:6733h).
- A dump of linear 0-1FFFFh, taken by a small COM file run from
  AUTOEXEC.BAT after a real boot, gives the runtime layout:
  - DOS kernel at 057Dh, first MCB at 139Ah, COMMAND.COM at 18F8h.
  - NUL device header at linear 43A8h.
- Ghidra only creates functions reachable from the entry point. A small
  MZ wrapper (the image as segment 0 plus a stub that far-calls every
  handler offset) makes it create the interrupt handlers too.

## Interrupt entry points

IO.SYS sets these vectors to small stubs at 0060:3600-374Fh:

| INT | Stub |
|---|---|
| 05h | 0060:3683 |
| 06h | 0060:3693 |
| 1Ah | 0060:3700 |
| 1Bh | 0060:3730 |
| 29h | 0060:36A3 |
| 31h | 0060:3605 |
| DCh | 0060:36B3 |
| 40h-FFh (except DCh) | 0060:3673 (stub) |

The DOS vectors (20h, 21h, 25h-28h and others) point into 057Dh.

Each stub:

1. Tests 0060:014Eh.
2. If it is set, calls 0060:3B30h, which compares two 16-byte areas and
   calls a far hook on a match.
3. Jumps through a far pointer table at 0060:01E8-0237h into the kernel
   segment. For example, INT DCh goes to 057D:3126.

The hook in step 2 is an A20 guard for DOS=HIGH. The DOS=HIGH code sets
014Eh to FFh, 014Fh to the XMS driver entry (HIMEM.SYS) and 0147h to the
kernel's HMA offset. 3B30h compares the 16 bytes at FFFF:0090h with
0000:0080h (the far pointers at 0060:3B28h/3B2Ch); when they are equal,
A20 is off and it calls XMS function 05h (local enable A20) before the
kernel runs from the HMA. With HIMEM.SYS and DOS=HIGH the real boot
leaves 014Eh = FFh, 014Fh = 0582:00EDh; without them 014Eh is 0.
Some interrupt paths inside IO.SYS (CON, the block driver) test the
flag too.

DOSBox-X's kernel is native code and never runs from the HMA, so it has
no use for the guard and leaves 014Eh at 0. Its 0060h segment ends at
0060:047Fh (the DOS tables start at 00A8:0000h), so the pointers at
0060:3B28h are not there either.

## Device drivers

The chain is NUL, CON, PRN, AUX, CLOCK, then the disk driver.

- The headers are at 0060:3400h, 3412h, and so on.
- They share one strategy routine (0060:3458h) and one interrupt routine.
  The interrupt routine dispatches through a command table: a count byte,
  then near pointers (CON: 0060:3301h).
- CON supports these commands:
  - read (4)
  - non-destructive read (5)
  - flush input (7)
  - write (8, 9)
  - flush output (10)

## INT DCh

The entry saves the caller's registers in the kernel data segment:

| Offset | Register |
|---|---|
| 05DBh | AX |
| 05E1h | DS |
| 05E3h | DX |
| 05E5h | BX |
| 075B-0765h | the rest |

CL=09h-15h and 80h-82h go through a 16-entry near table. Any other CL
returns with no registers changed. Results are written back to the saved
registers, so "AX=" below means the value the caller gets.

| CL | Function in 5.00A | DOSBox-X |
|---|---|---|
| 09h | AX=0: 8 SCSI device types from 0060:1DBBh (FFh = none). AX=1, 10h, 11h: MO drive functions, FFFFh when there is no MO | AX=0 from 0000:0482h; MO: FFFFh |
| 0Ah | Initialize RS-232C channel 0, only if RSDRV.SYS is installed (0060:1802h != 0) | nothing (no RSDRV) |
| 0Bh | nothing | same |
| 0Ch | Read programmable keys. AX=0, 1-38h, FFh: see below. AX=39h: Ctrl+XFER/NFER. AX=3Ah: Ctrl+XFER/NFER then Ctrl+F1-F10. AX=100h: data key buffer (202h bytes). AX=101h: free bytes in it | all |
| 0Dh | Set the same keys. AX=100h replaces the data key buffer, 101h adds one record (AX=0 or FFFFh when full), 102h clears it. The function row is redrawn | all |
| 0Eh | RS-232C. DL bits 7-4 = channel (above 20h: return; channels 1-2 without the extension board: AX=FFFFh), bits 3-0 = function: 0 receive length and 1 initialize through RSDRV.SYS, 6 parameters to BX, 7 board check (port B3h = FFh means no board) | 0 returns 0, 1 stores the parameters, 6 and 7 as real |
| 0Fh | 0060:010Ch bit 0 (Ctrl+Fn to the application) by AX=0/1, bit 1 (Ctrl+XFER/NFER) by AX=2/3. AX=8000h/8002h return 1 if the bit is clear | all |
| 10h | Console output. AH=00h-0Eh through a table of (argument setup, routine) pairs. AH=03h adds 2020h and swaps. Counts and patterns use DL only. AH=0Eh ORs DL with 30h and runs the ESC ) handler, so only DL=0 and 3 change the mode | all; AH=0Eh fixed to ignore other DL values |
| 11h | Printer mode bits in 0060:1E57h: bit 0 (AX=0/1), bit 1 (10h/11h), bit 7 (20h/21h). AX=8000h/8010h/8020h return 1 if the bit is clear | all (kept in bios.cpp) |
| 12h | AX = word 0060:0020h, DX = machine type from 0000:0458h, 0481h, 0487h, 0500h, 0501h | same computation |
| 13h | 60h-byte drive list: +00h-0Fh from 0060:006Ch, +1Ah-4Dh attribute/DA-UA pairs for A:-Z: from 0060:2C86h, +4Eh 0060:0038h, +4Fh 0060:013Bh, +50h 0060:0136h | from DOSBox-X's 006Ch list, current drive at +50h |
| 14h | PC-H98 extended attribute mode and 25-line spaced text (needs 0060:05DAh flags or 0000:045Ch bit 6; uses INT 18h AH=2Ah/2Bh/30h/31h) | nothing |
| 15h | AX=0: AX = byte 0060:0022h | same |
| 80h | AX<8000h clears 100h bytes at DS:DX. AX=0: partition counts and start sectors (below). AX=1: copy of 0060:0106-011Fh. AX=8000h/8001h/8002h: AL = 0060:19FBh/27D2h/1E50h, AH=0 | AX=0: SCSI partitions from the IPL1 tables of hard disk images, drive counts from the 006Ch list; AX=1 as real; 800xh return 0 |
| 81h | AX=0: AX = byte 0060:0031h (extended memory at boot). Otherwise allocate BX * 128 KB from the top: subtract from 0000:0401h, BX/DX = start/end in 64 KB units, or AX=1 and BX = what is free, or AX=FFFFh with no extended memory | same |
| 82h | AX=0: AX = 0000:0401h (minus 2 in high-resolution mode), BX = 10h (14h high-resolution), DX = 0401h*2+10h. Otherwise AX=FFFFh | same |

CL=80h AX=0 copies these work areas (057D:3958h):

| Offset | From | Contents |
|---|---|---|
| +00h-03h | 0060:2B48h | MS-DOS partitions on SASI/IDE units 0-3 |
| +04h-0Ah | 0060:1B50h | MS-DOS partitions on SCSI IDs 0-6 |
| +0Ch-0Fh | 0060:00ACh-00AEh, 1DA9h | logical drives on 1MB FD, 640KB FD, SASI/IDE, SCSI |
| +10h-4Fh | 0060:2A88h | SASI/IDE start sectors, 4 dwords per unit |
| +50h-CFh | 0060:1A50h | SCSI start sectors, 4 dwords per ID |

The init code (057D:5C2Ch) takes the IPL1 entries with system byte 81h,
91h or A1h and converts their C/H/S with the INT 1Bh AH=84h geometry
into sectors. The stored start is in 256-byte units: a partition at
cylinder 1 of an 8-head 17-sector 512-byte disk gives 110h. The end
sectors go to 0060:1AD0h (not copied). DOSBox-X's BIOS shows hard disk
images 2 and up as SCSI IDs 0 and up, and DOSBox-X fills +04h and +50h
the same way from those images. Tested with one and two images against
the real IO.SYS; only +0Fh differs with two disks (from the fixed DA/UA
list).

### Programmable key table

IO.SYS keeps every key string with a length byte in front. The table
uses 16-byte entries except where noted:

| Address | Contents |
|---|---|
| 0060:2D2Eh | F1-F10, VF1-VF5, Shift+F1-F10, Shift+VF1-VF5 |
| 0060:2F0Eh | 11 editor keys, 8-byte entries |
| 0060:2F76h | Ctrl+XFER/NFER |
| 0060:2F86h | Ctrl+F1-F10, Ctrl+VF1-VF5 |

Reads copy the string without the length byte and add a terminating 0.
Writes count up to 15 (5 for editor keys) non-zero bytes.

The key numbers in AX 01h-29h map to the internal order through a byte
table:

| AX | Keys |
|---|---|
| 01-0Ah | F1-F10 |
| 0B-14h | Shift+F1-F10 |
| 15-1Fh | Editor keys |
| 20-24h | VF1-VF5 |
| 25-29h | Shift+VF1-VF5 |
| 2A-33h | Ctrl+F1-F10 |
| 34-38h | Ctrl+VF1-VF5 |
| 39h | Ctrl+XFER/NFER |

The editor keys are ROLL UP, ROLL DOWN, INS, DEL, the four arrows,
HOME/CLR, HELP and Shift+HOME/CLR. The defaults are:

| Key | Default |
|---|---|
| INS | ESC P |
| DEL | ESC D |
| Up | 0Bh |
| Left | 08h |
| Right | 0Ch |
| Down | 0Ah |
| HOME/CLR | 1Ah |
| Shift+HOME/CLR | 1Eh |
| ROLL UP, ROLL DOWN, HELP | nothing |

DOSBox-X used to call the last entry "KEYPAD-" and left HOME/CLR empty.
HOME/CLR now types 1Ah, as on the real system. The DOSBox-X shell turns
it (and Shift+HOME/CLR, scan AEh) into its HOME key instead of echoing a
clear screen. Real COMMAND.COM shows `^Z`.

### Data keys

A character key (00-7Eh, A0-DFh) can be made to type a string.

- **Buffer:** 512 bytes at 0060:307Ah, with the record count at 3078h and
  the bytes used at 3076h.
- **Record layout:** length byte, 00h, key code, then the string.
- **Adding a record:**
  - A length below 3 does nothing.
  - An existing record for the key is removed first.
  - A length of exactly 3 only removes it.
  - A record that does not fit returns FFFFh.
- **Escape sequence:** `ESC [ ... p` assigns a key. The argument is a list
  of decimal numbers and quoted strings separated by `;` (see "ESC [
  parameters"). The handler ignores the parameter count: it takes the
  parameters up to the first zero word after the first one, and their low
  bytes. The first byte is the key, the rest is the string. A first byte
  of 0 makes a record with the second byte at +1 and 00h as the key code
  (`ESC [ 0 ; 59 ; "dir" p` gives `06 3B 00 64 69 72`). So `ESC [ 65 ; 0 ;
  66 p` only removes key 65, and a `;` inside the quotes ends the string.
- **Console input:** a key with a non-zero character code, outside the
  special input mode (0060:0106h) and outside kanji lead bytes in kanji
  mode, is looked up in the buffer. If it is found, the key is consumed
  and the string is copied to 0060:00C0h. 0060:0104h gets the pointer
  and 0060:0103h the count; later reads drain them.

DOSBox-X keeps the buffer in `bios.cpp` (the real offsets lie inside
DOSBox-X's own DOS data) and expands keys in `device_CON::Read`.

## CON driver

The output code is at 057D:0A9Ch. 0060:0128h counts the bytes of the
current escape sequence. Three tables of (character, handler) entries
select the handler: control codes, the character after ESC, and the
final character of `ESC [`.

**Control codes**

| Code | Action |
|---|---|
| 07h | beep (INT 18h AH=17h/18h) |
| 08h | cursor left; from column 0 to column 79 of the line above |
| 09h | cursor only, to the next multiple of 8 columns; from column 72 on to column 0 of the next line (scrolling at the bottom) |
| 0Ah | line feed, scrolling at the bottom of the scroll range |
| 0Bh | cursor up, no scrolling |
| 0Ch | cursor right; from column 79 to the next line |
| 0Dh | carriage return |
| 1Ah | clear the screen, home the cursor |
| 1Bh | ESC |
| 1Eh | home the cursor |

The column can be 80 after a character in the last column (0060:011Ch).
The next character goes to the next line, or is dropped when
0060:0117h is set (`ESC [ ? 7 l`). Moves that change only the line
(0Ah, 0Bh, `ESC [ A`, `ESC [ B`) keep this state. BS goes to column 79,
`ESC [ C` does nothing, and `ESC [ D` counts back from 80. `ESC [ 6 n`
reports column 81. After 80 characters and a bare LF, the next
character therefore lands one more line down.

**After ESC**

| Character | Action |
|---|---|
| `[` | parameters follow |
| `=` | two bytes follow: line and column plus 20h |
| `*` | clear the screen, home the cursor |
| `(` | one more byte follows; it is ignored |
| `)` | one more byte follows: `3` graph mode, `0` kanji mode |
| `D` | line feed |
| `E` | carriage return and line feed |
| `M` | cursor up; scrolls down at the top line |
| other | ends the sequence |

**ESC [ parameters**

- The parameters are 20 words at 0060:2852h, cleared at ESC. `;` moves
  to the next one; the 20th `;` ends the sequence (its text is then
  printed). Digits make 16-bit values (`ESC [ 257 A` goes to the top
  line, `ESC [ 286 m` is ignored, 65547 is 11).
- A quote (`"` or `'`) XORs 0060:012Ah with FFh. Without a prefix that
  starts or ends a quoted string. Each byte inside it, control codes
  and finals included, goes as the low byte into the next parameter, and
  a `;` inside it moves on without storing (a zero parameter). Whenever
  the XOR leaves 012Ah non-zero (a string starts, or any quote after a
  prefix) the pointer first steps back one parameter, so `ESC [ "ab" p`
  gives the parameters 61h, 62h, and `ESC [ 5 "<01h>" A` replaces the 5
  with 1. Quoted bytes work with every final (`ESC [ "<1Fh>" m` is red).
  After a prefix the quote leaves 012Ah at the prefix XOR FFh, which
  matches no prefix: `ESC [ > 5 " h` does nothing. A quote right after
  `[` points below the buffer, and digits then go outside it.
- Any byte below `:` other than a quote is a digit of its low 4 bits
  if those are 0-9 (a space is 0, `!` is 1). Others, control codes
  included, are looked up as finals and do nothing.
- `>`, `?` and `=` set a prefix (0060:012Ah = 1, 2, 3). The sequence
  ends after a final only when 0060:012Ah is 0. Only `h`, `l`, `H`,
  `f`, `L` and `> 3 n` clear it (without acting, except `h`/`l` and
  `>3n` on high resolution machines). Every other final acts as without
  the prefix (`n` still reports the position) and the sequence stays
  open: more digits add to the last parameter, and the following text
  is taken as finals, CR and LF included.
- 0060:0128h counts the bytes; the sequence also ends when it wraps,
  with the 254th byte after `[`.
- Most finals act only on exactly one parameter: A, B, C, D, J, K, L, M,
  n, s, u, h, l. With more parameters they do nothing.

| Final | Action |
|---|---|
| `A` `B` `C` `D` | move by n (0 = 1), stopping at the screen edge (B: at the scroll range) |
| `H` `f` | two or more parameters: line;column, 0 and 1 both the first, clamped. One parameter: 0 homes the cursor, other values do nothing |
| `J` | 0 to the end, 1 from the start, 2 the whole screen and home |
| `K` | 0 to the end of the line, 1 from the start, 2 the whole line |
| `L` `M` | insert or delete n lines, then a carriage return |
| `m` | attribute, see below |
| `n` | 6: report the position as `ESC [ ll ; cc R`, always two digits each |
| `s` `u` | parameter 0 only: save or restore the position and the attribute (0060:0126h, 012Bh, 0140h) |
| `p` | data key (see above) |
| `h` `l` with `>` | 1 function key row off/on, 3 20/25 lines, 5 cursor off/on |
| `h` `l` with `?` | 7 line wrap on/off (0060:0117h); 3 the 25-line spaced text mode, 5 the PC-H98 extended attribute mode (see below) |
| `h` `l` without a prefix or with `=` | nothing |
| `>` 3 `n` | 25 lines on a high-resolution machine |

**ESC [ ... m**

Each `m` builds a new attribute that starts as 01h (visible):

| Parameter | Bits |
|---|---|
| 0 | none (it does not reset the earlier parameters) |
| 1 | all color bits (white) |
| 2 | 10h |
| 4 | 08h (underline) |
| 5 | 02h (blink) |
| 7 | 04h (reverse) |
| 8, 16 | clear 01h (secret) |
| 17-23 | color: red, blue, magenta, green, yellow, cyan, white |
| 24-29, 38, 39 | color 0 |
| 30-37 | color (ANSI order) |
| 40-47 | color and reverse (when 0060:05D6h bit 0 is set) |
| 48 and up | ignored |

Every parameter above 16 first clears the color bits. Without color
bits, the color of the erase attribute (0060:0114h) is used. After
30 or 40 (black), only the low 5 bits are kept. The result goes to
0060:011Dh and 013Ch.

**Slow scrolling (Ctrl+F9)**

The scroll-up routine (057D:1348h) sets 0060:011Fh to E000h when
0060:0118h is set, else to 1. After scrolling it runs a `nop; loop`
loop that many times. Deleting lines (`ESC [ M`) enters after that
setting and uses the value left by the last scroll. Scrolling down has
no delay. DOSBox-X waits for the same number of instructions at the
current CPU speed. Timed under the same cycles setting, 900 scrolled
lines take 11 s (real) and 10 s (DOSBox-X) with slow scrolling, 0 s
without.

**20 and 25 lines (`ESC [ > 3 h/l`, Ctrl+F6)**

0060:0113h is 0 for 20 lines. INT 18h AH=0Bh/0Ah changes bit 0 of the
CRT mode, and AH=11h/12h restores the cursor display from 0060:011Bh.
The screen is cleared, the function key row redrawn, and the cursor
homed.

**Input**

- Keys with character code 0 are dispatched on the high nibble of the
  scan code.
- **Ctrl+F1-F10 (92h-9Bh):** with 0060:010Ch bit 0 set they type their
  key strings. Otherwise:

  | Key | Action |
  |---|---|
  | Ctrl+F4 | kanji/graph mode |
  | Ctrl+F5 | hexadecimal input |
  | Ctrl+F6 | 20/25 lines |
  | Ctrl+F7 | function key row |
  | Ctrl+F8 | clear the screen |
  | Ctrl+F9 | slow scrolling (0060:0118h) |

- **Ctrl+XFER/NFER (B5h/B1h):** with 0060:010Ch bit 1 set it types the
  key 39h string (0060:2F76h). Otherwise it switches the kanji code
  input mode on and off (0060:0106h = FFh, handler at 0958h). This needs
  kanji mode and no kana lock, else it beeps.
- **Kanji code input mode:**
  - Display: the hidden text line at A000:1F00h is cleared (attribute
    C1h) and gets the label "〔16進〕" from 0060:18B5h. INT 18h AH=0Fh
    then shows two areas: the screen without its last line, and that
    line at the bottom.
  - Shifted screen: when the function key row is off and the cursor is
    on the last line, the first area starts one line lower (offset A0h,
    0060:00B9h = 2), so the cursor line stays visible.
  - Restoring: leaving the mode sets the areas back to the whole screen.
    The tables are at 0060:18F9h (normal resolution) and 18C9h (high
    resolution).
  - Digits: four hexadecimal digits are a JIS code. 0060:00B8h is
    1 + the digits so far, and the first byte is kept at 0060:1929h. A
    first byte of 00h types the half-width characters: 21h-7Eh from row
    29h, A1h-DFh from row 2Ah (as 21h-5Fh); 7Fh-A0h are rejected.
  - Result: the code is converted to Shift-JIS and typed, and the mode
    ends.
  - Errors: a wrong digit, or a code outside 21h-7Eh, beeps and starts
    the code over. Control codes are typed as usual.
  - Ctrl+F1-F10 functions are ignored while the mode is on.
- **Hexadecimal input:** sets 0060:0106h to 1. The next two hexadecimal
  digits (either case) type one byte. 0060:0106h counts the digits and
  0060:0109h holds the first. Any other key beeps, ends the mode, and is
  typed as is. Keys with character code 0 work as usual meanwhile.

**25-line spaced text mode and PC-H98 attributes (`ESC [ ? 3/5 h/l`, INT DCh CL=14h)**

INT DCh CL=14h takes AX=0/1 (extended attributes on/off), 10h/11h
(spaced mode on/off), 8000h/8010h (query, 0 = on). The escapes use the
same routines. Everything is skipped unless 0060:05DAh bits 6-7 or
0000:045Ch bit 6 are set. The returned AX comes from 0060:05DBh, which
keeps the caller's AX when nothing happens.

- **Extended attributes (`?5`, AX=0/1/8000h):** need 0060:05DAh bit 7
  (PC-H98). INT 18h AH=2Bh/2Ah bit 7 is changed, the screen cleared and
  the attribute reset. 0060:05D6h is 0 when they are on; `ESC [ 40-47 m`
  then sets a background color in the high attribute byte (0060:013Dh).
  Without bit 7 nothing happens.
- **Spaced mode (`?3`, AX=10h/11h/8010h):** with 0060:05DAh bit 6 clear
  and 0000:045Ch bit 6 set (PC-9821), INT 18h AH=31h is read.
  - On: when BH bits 4-5 are not yet 11b, IO.SYS goes to 25 normal lines
    (as Ctrl+F6), then INT 18h AH=30h with BH=31h and AL bits 2-3 set
    (640x480, 31 kHz).
  - Off: when AL bit 2 or BH bits 1-4 are set, AH=30h with BH=01h and AL
    bit 2 clear.
  - Both: AH=0Ch, the cursor display from 0060:011Bh, clear screen and
    attribute reset. AH=31h is checked again; if 640x480 did not stick,
    25 normal lines are set up again.
  - Flag: 0060:05D8h = 0 when on. `?3h` acts only when it is 1, `?3l`
    only when it is 0.
- **`>3n`:** high resolution only (0060:0037h bit 3): 25 lines again.

**DOSBox-X**

`device_CON` follows all of this except:

- the PC-H98 extended attribute mode (`?5`, CL=14h AX=0/1/8000h), and
  with it the background colors of `ESC [ 40-47 m`, which IO.SYS skips
  on other machines just like DOSBox-X;
- `>3n` (no high resolution mode);
- 0060:05D6h-05DBh, which lie inside DOSBox-X's DOS data: the spaced
  mode flag is kept internally;
- digits while the pointer is below the first parameter (after a quote
  right after `[`): IO.SYS writes them in front of its buffer, DOSBox-X
  drops them.
- `L`/`M` counts above the screen height are cut to it (not compared
  with IO.SYS).

A second test (PQ.COM, 21 sequences) checks words, the 20-parameter
limit, quoted bytes with `A`, `m` and `p`, a quote after a prefix, and
the data key records; the cursor, the attribute and the data key buffer
match the real IO.SYS.

A test COM file runs about 70 sequences and dumps text VRAM and the work
area after each group. The screens match. Key codes put into the BIOS key buffer test the Ctrl+F5,
F6 and F9 and Ctrl+XFER paths, and give the same bytes and work area
values. The same method tests the kanji code input mode: codes from
both JIS rows and the half-width rows, wrong digits and codes, control
codes, Ctrl+F keys and graph mode. The label line and the shifted screen
match in screenshots. A TAB test writes 09h over a line of `x`
through INT 21h AH=06h, INT 29h, AH=40h in cooked and raw mode, and
AH=02h. AH=06h, INT 29h and raw writes leave the `x` in place, as
IO.SYS only moves the cursor. Cooked writes and AH=02h get spaces from
the kernel. DOSBox-X sends CON writes through INT 29h on PC-98, so its
kernel side expands TAB in cooked mode before that.

The kernel expands TAB from its own column count (CARPOS), not from the
cursor. Bytes from 20h up except DEL add one, escape sequence bytes
after ESC included (ESC itself and other control codes do not). CR sets
it to 0, BS takes one off, LF leaves it. AH=06h, INT 29h and raw writes
are not counted. IBM PC MS-DOS 5.0 (the install disk 1, with and without
ANSI.SYS) has the same kernel rule: cooked AH=02h, 09h and 40h output
expands TAB from CARPOS even after INT 10h moved the cursor, while INT
29h, raw writes and AH=06h show the TAB as a character (09h in text
VRAM). DOSBox-X now does this on the IBM PC too (DOS/V and JEGA keep
their own TAB handling), and AH=0Ah takes the width of an echoed TAB
from CARPOS; an IBM test of 12 cases and a line input test with TAB and
BS give the same text VRAM as MS-DOS 5.0. A test with escape sequences, BS, DEL, control codes,
LF and mixed AH=02h/06h/40h output gives the same text VRAM. A line feed test
(80 characters, then LF followed by a character, CR, BS, wrap off, the
bottom line and `ESC [ 6 n`) gives the same text VRAM and report. A
prefix test (finals after `>`, `?` and `=` that keep the sequence
open, digits after a final, a space as 0, CR/LF and ESC swallowed, a
position report inside, the ending finals) gives the same text VRAM,
attributes and report. A third test switches the spaced mode with
`ESC [ ? 3 h/l` and INT DCh CL=14h AX=10h/11h, and queries it with
AX=8010h. It gives the same values (including AX=1 straight after
`?3h`, from the BIOS's AH=31h answer) and the same 640x480 screen.

## Line input (INT 21h AH=0Ah, COMMAND.COM)

Tested by stuffing keys into the BIOS buffer before INT 21h AH=0Ah and at
the COMMAND.COM prompt:

| Code | Kernel line input |
|---|---|
| 01h, 02h, 04h, 05h, 07h, 0Bh, 0Ch, 0Fh, 11h, 12h, 14h, 16h, 19h, 1Ah, 1Ch-1Fh | stored, echoed as `^` and the code + 40h (1Ch shows as `^¥`) |
| 06h | ignored |
| 08h, 7Fh | delete the last character (two columns for a `^X` one) |
| 09h | stored, expanded on screen |
| 0Ah | not stored, new line on screen |
| 0Eh, 10h | printer echo on/off (as ^P); 13h pauses |
| 15h, 17h | erase the line |
| 18h | cancel the line: `¥`, new line, back to the start column |
| 1Bh | starts a two-byte template command (below); ESC and the letter are not stored |

The cursor keys reach the kernel through the CON editor key table (up
0Bh, right 0Ch, ...), so COMMAND.COM echoes them as `^K`, `^L` (a, up,
right, b at the prompt gives `a^K^Lb`).

### Template commands

The buffer contents are the template when the byte after them (at
+2 + count) is CR. The function keys send the commands; their names
are the ones shown in the function key row. Measured with the template
`abcdef`:

| Keys | Name | Effect |
|---|---|---|
| ESC S (F1) | C1 | copy one template character |
| ESC T x (F2) | CU | copy up to the next x after the template position; nothing if there is none |
| ESC U (F3) | CA | copy the rest of the template |
| ESC V (F4) | S1 | skip one template character |
| ESC W x (F5) | SU | skip up to the next x after the template position; nothing if there is none |
| ESC E (F6) | VOID | cancel the line like ^X; the template stays |
| ESC J (F7) | NWL | the line so far becomes the template: `@`, new line, back to the start column |
| ESC P (INS key, F8) | INS | insert mode on/off: typed characters do not move the template position |
| ESC Q (F9) | REP | insert mode off |
| ESC Z (F10) | ^Z | store 1Ah, echoed `^Z` |
| ESC R | | store 1Bh, echoed `^[` |
| ESC and any other letter (ESC D from the DEL key too) | | nothing |

A typed or copied character moves the template position by one (not in
insert mode), BS moves it back, and ^X, ^U and ^W reset it. Examples:
C1 C1 X gives `abX`, CU d gives `abc`, SU d CA gives `def`, INS X REP Y
CA gives `XYbcdef`, QR NWL CA gives `QR`.

**DOSBox-X**

INT 21h AH=0Ah does the same on PC-98, template commands included (39
key sequences give the same buffers as the real kernel, and the same
screen lines). ^N is not emulated. The DOSBox-X shell echoes the same codes as `^X` while it
edits a line, but keeps its own editing: the cursor keys (character code
0 from the BIOS) move and recall history, while CTRL+K and CTRL+L type
^K and ^L. ^U, ^W, ^X and ESC keep their shell meaning. The test gives
the same AH=0Ah buffers and screen lines, and the same prompt line
before and after BS.

## Work area values set at boot (0060:xxxx)

| Offset | Real 5.00A | DOSBox-X |
|---|---|---|
| 0020h | product number, 0104h | 0104h (DOS 5+), 0004h otherwise |
| 0022h | internal revision, 04h | same |
| 002Eh | DOS kernel segment | not set |
| 0031h | extended memory at boot (0000:0401h) | same |
| 0032h | text VRAM segment, A000h (E000h in high resolution) | A000h |
| 0036h, 0037h | copy of the word at 0000:0500h (0501h bit 3 = high resolution) | same |
| 0038h, 013Bh | FFh when one floppy drive holds A: and B: | 00h |
| 0046-0049h | INT 1Eh vector before IO.SYS hooks it | not set (DOSBox-X does not hook INT 1Eh) |
| 0068-006Bh | memory switches 1-4 (0068h/0069h are the RS-232C mode and speed) | same |
| 008D-008Fh | memory switches 5-7 | same |
| 00AC-00AEh | logical drives on 1MB FD, 640KB FD, SASI/IDE HD (CL=80h +0Ch-0Eh) | counted from DOSBox-X's list |
| 006C-007Bh | DA/UA of drives A:-P: | DOSBox-X's fixed list |
| 013Ch | display attribute word, E1h | E1h |
| 013Eh | attribute used for clearing, E1h | E1h |
| 0117h | line wrap off flag, 00h | 00h |
| 012Bh, 0140h | `ESC [ s` saved attribute, E1h | E1h |
| 014Eh-0152h | DOS=HIGH A20 guard (see "Interrupt entry points") | 0 |

The rest of 0060:0000-01FFh that differs between a real boot and
DOSBox-X is IO.SYS's own code and state: jumps at 0000h and 0025h, the
segment of the relocated part at 0023h/004Eh (0436h), the kernel
segment at 002Eh (057Dh), near pointers to its entry stubs (0080-0087h),
dispatch indexes for its device routines (0055h-0063h, 007C-007Fh),
leftovers of the escape sequence parser (0129-0135h), the DOS=HIGH HMA
offset at 0147h and the far pointer table into the kernel at
0160-01FFh. None of them mean anything without the real IO.SYS code, so
DOSBox-X does not set them.

## The 1994 IO.SYS (boot144.dsk, "5.00A-H")

The three system files have the same size as the 1992 ones and differ only
in a few patched places. Most patches are jumps into zero padding.

**Version and revision**

- 0060:0020h/0022h are 0105h/05h (1992: 0104h/04h).
- The sign-on in IO.SYS and in COMMAND.COM says "5.00A-H".

**Init: stack**

- The init entry sets SP to FFFEh instead of FFFFh.

**Init: ROM check removed**

- The 1992 init calls a routine at 5EB0h. It compares BIOS ROM strings
  ("Copyright (C) 1983 by NEC Corporation" at E800:0DD8h/0DE2h, code
  bytes at F520:018Eh and FD80:17C0h, and F000h/F400h:0000h) with copies
  in IO.SYS.
- In that build every outcome returns without doing anything.
- 1994 replaces the call with NOPs and points the dead fall-through at
  other code.

**Init: text display on PC-9821**

- 1992 starts the text display with INT 18h AH=0Ch.
- 1994 first checks for a PC-9821 BIOS: normal mode, word F8E8:0000h =
  2198h and F8E8:0005h bit 6 set. If found, it calls INT 18h AH=0Dh
  (text display off) instead.

**Init: large hard disk fixes**

- The partition start computation was cylinder * heads + head, then
  * sectors + sector. The second MUL dropped the high word of the first
  product. It is now cylinder * (heads * sectors) + head * sectors +
  sector, kept in 32 bits.
- A `MOV BX,100h / DIV BX` now clears DX first.
- A 32-bit by 16-bit `DIV` that could overflow is replaced by a 32-bit
  division by repeated subtraction (0060:3CB8h).

**Kernel: floppy DA/UA by media**

- For drives with flag 10h at 0060:2CBBh (dual-mode floppy drives), the
  floppy request path now picks the DA by the media descriptor and the
  interface mode from port BEh bit 0. The unit from 2CBAh is ORed in and
  the result stored in 0060:1771h.

| BEh bit 0 | Media | DA |
|---|---|---|
| 1 | FBh, or F9h with 1440 sectors (720 KB) | 10h |
| 1 | F0h (1.44 MB) | 30h |
| 1 | others | 90h |
| 0 | 01h, FEh, 02h, or F9h with 2400 sectors | F0h |
| 0 | others | 70h |

**MSDOS.SYS: Shift-JIS fix**

- A loop that steps back over letters and digits (MSDOS.SYS offset
  164Ch-1675h) now first checks whether the byte before is a Shift-JIS
  lead byte. If so, it treats the pair as one character instead of
  testing the trail byte on its own.

**INT DCh**

- The INT DCh test gives the same results as the 1992 IO.SYS except for
  CL=12h and CL=15h (the product number and revision).
- DOSBox-X keeps reporting the 1992 values (0104h/04h).

## Comparison test

A test COM file calls every INT DCh function above and writes the
registers and buffers to a file. It was run under the real 5.00A, booted
from a copy of boot.dsk, and under DOSBox-X's own DOS.

Everything matches except values that depend on the setup:

- the drive list (one real floppy drive against DOSBox-X's fixed C:/A:
  list);
- the cursor row in the CL=80h AX=1 copy;
- 0000:0401h, which DOSBox-X's XMS sets to 0.

Typing a data key (`ESC [ "z";"VER";13 p`, then `z`) gives the same
result in both.
