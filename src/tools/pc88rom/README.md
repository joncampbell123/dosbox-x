# ROMs for the PC-8801

DOSBox-X boots PC-88 disks with these when there is no file with the ROMs of a real PC-8801 (`pc-88 rom` in the
[pc98] section). The interface below was found by running and disassembling the real ROMs. The code
is our own, not a copy of NEC's or Microsoft's. There is no BASIC. A program that needs it ends with a message on the screen.

    python3 makerom.py              assembles the sources and writes include/pc88_rom.h
    python3 makerom.py own.rom      writes a file as "pc-88 rom" and pc88test -rom take it

Run the first one after every change, the build of DOSBox-X does not do it.

| File | |
|---|---|
| main.asm | the computer, 0000h-7FFFh |
| disk.asm | the disk unit, which has a Z80 of its own, 0000h-1FFFh |
| nmode.asm | N mode, 0000h-5FFFh: only the way to the message |
| z80asm.py | the assembler. `at` is `org` that fails if the code before it is too long |

## The computer

At the start: text RAM F3C8h (V2: F000h-FFFFh is the fast text RAM), work area E600h-EFFFh, interrupt mode 2 with the
vectors at F300h, stack E5F4h. The first sector of the disk is read to C000h and called with A=1, F=0, BC=1, DE=C100h,
HL=C000h. A disk that starts with FFh has no boot sector.

Programs use more than the routines:

- Bytes of the ROM: 0006h (3Bh) and 79D7h (39h, of the version "1.9") tell which model it is.
- 113 hooks of three bytes from ECBBh, C9h each. EDFFh is called for each command to the disk unit.
- The interrupt stubs from E7EAh. They turn the ROM on, call 3391h (`jp (hl)`), and turn it off again. HL is 3080h
  vertical blank, 4143h clock, 3167h serial, 3079h others; programs jump there from handlers of their own.
- E6C0h-E6C3h: what was written to the ports 30h, 40h, 31h, E4h. EF5Dh: 3 if the disk unit has the fast transfers.

| Address | |
|---|---|
| 181Ah | WIDTH, HL = text "80,25" |
| 235Ah, 23ABh | HL = DE * HL, DE / HL |
| 3583h, 35CEh, 35D9h | wait for a key, look for a key, clear the buffer |
| 369Ah, 369Ch, 369Dh | disk: A sectors (369Ah: one) from track B sector C to HL (369Dh: DE), carry: write. Carry back: error |
| 36E2h | start of the disk unit, A = number of drives |
| 3722h, 373Ah, 3766h, 3790h | parts of it: command with parameters, B sectors to and from DE, status |
| 37C9h, 37D2h, 3847h | command, byte to the unit, byte from it. With EF15h not 0, L is a second byte |
| 39C2h | carry: the mode switch is at V1 |
| 3DCBh | kind of unit of drive A |
| 3E0Dh, 3EC0h | print A, beep on and off |
| 4021h, 4047h | clear the last line, read the clock to F00Dh |
| 428Bh, 4290h | cursor off, on |
| 429Dh, 431Eh, 42E9h, 4350h | address of a character, of a line, clear a line, character with attribute |
| 433Fh | wait for the vertical blank |
| 44A4h, 44D5h | address in the RAM below 8400h -> window at 8000h, and back |
| 4494h, 5E40h, 5E49h, 5F0Eh | cursor to HL, right, home; clear the text |
| 6EC6h, 6EDEh, 7071h, 714Eh | COLOR, SCREEN, CONSOLE, LOCATE, HL = text |
| 6F6Bh, 6FD1h | text of B columns and C lines; only the CRTC and its DMA |
| 71C6h | CLS B |

Numbers in the text of a statement can be as BASIC keeps them: 11h-1Ah for 0-9, 0Fh and a byte, 1Ch and a word.

## The disk unit

Commands (first byte with ATN): 0 start, 1 write, 2 read to the buffer (5000h), 3 send the buffer, 4 copy, 5 format,
6 status (80h good, 81h error, C0h there is data), 7 drives (bits 4-7), 8 test the RAM, 9, 0Bh, 0Ch memory, 0Dh run,
0Eh load, 0Fh save, 10h boot, 11h, 12h as 1 and 3 with two bytes for each handshake, 13h result bytes, 14h sense,
15h, 16h fast memory, 17h, 18h one or two sides (bit for each drive), 19h, 1Ah verify, 1Fh-24h for later units.

Games load code of their own that uses the ROM of the unit: its routines, the table of commands at 011Bh, the work
bytes from 7F00h and some bytes that copy protections look at (00EDh, 035Bh, 0375h, 06CCh, 075Fh) are at the places of
the real one. 7F17h not 0 keeps a whole track in the buffer. Command 17h 0Fh is sent at the start: without it, loaders
that count both sides read the wrong tracks.

## Tests

With src/tools/pc88test, the first disk of 968 programs in V2 mode, 2300 frames (37 s) with the space bar pressed once,
beside the real ROMs (2026-12-26):

| | |
|---|---|
| about 450 | go the same way: the same picture, or the same one at a slightly other time (69 are blank with both by then) |
| 482 | end with the message, they need BASIC |
| about 35 | are blank or stop. With the real ROMs, some of these only show the BASIC screen |

Useful for finding what is missing: log the calls from RAM into the ROM with both ROMs and compare the order of the
addresses, and the bytes between the two CPUs. Pictures alone hide mistakes, and small ones look like timing.
