# PC-88 test

Runs a PC-88 disk in the PC-8801 of DOSBox-X (`src/hardware/pc88.cpp`) without DOSBox-X and without a
window, about 25 times as fast as the real machine, and writes the picture to a file.

    g++ -O3 -std=c++11 -I../../../include pc88test.cpp ../../hardware/pc88.cpp ../../cpu/core_z80.cpp -o pc88test
    ./pc88test -font ANEX86.BMP -frames 2800 -out game disk1.d88 disk2.d88

`disk.d88#1` is the second image of a file with several. Nothing is written to the image files.

| Option | |
|---|---|
| -rom file | the ROMs, 112 KB, see below. Without: the built-in ROMs, which have no BASIC |
| -font file | the PC-98 font as an Anex86 bitmap, for text and as kanji ROM |
| -mode v2, v1h, v1s, n | the mode switch |
| -frames n | how long to run, 62 frames are about a second |
| -every n | write a picture every n frames, name.nnnnn.ppm, instead of one at the end |
| -key frame:row:bit | press a key for 6 frames, by its place in the matrix (9:6 is the space bar, 1:7 RETURN) |
| -state n | save the state at frame n, run something else and load it. The result has to be the same as without |
| -calls | list the ROM addresses that code in RAM calls |
| -trace | registers of both CPUs before each instruction, on stderr |
| -dump file | the 64 KB of each CPU at the end |

The last line tells how often the color changes along the lines of the picture. 0 is a blank screen.

The ROM file: 00000h N88-BASIC (32 KB), 08000h the part of N-BASIC for 6000h, 0C000h the four extension ROMs of
8 KB, 14000h the ROM of the disk unit (8 KB), 16000h N-BASIC 0-5FFFh.
