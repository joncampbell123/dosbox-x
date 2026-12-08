#!/usr/bin/env python3
"""mkiwrom.py FFF DAT OUT: InterWave stand-in ROM image (4 MB) from an FFF/DAT patch set.

0: 512-byte header ("INTRWAVE"), 200h: the FFF chunks, then the wave data.
Mega-Em 3.11 plays a ROM wave from voice address start (8-bit) or 2 * start (16-bit, counted in
samples), with the loop points as sample offsets from there and a one-shot end of start + size - 1
(8-bit) or 2 * (start + size - 1) (16-bit). So 16-bit waves are stored 4-byte aligned, with
start = byte address / 4 and size = samples / 2 (rounded up). Waves that overlap in the DAT are
copied together; a group whose 16-bit waves need different alignments gets a second copy."""
import struct, sys
fff = bytearray(open(sys.argv[1], 'rb').read())
dat = open(sys.argv[2], 'rb').read()
ROMSIZE = 0x400000

waves = []          # (FFF offset of the WAVE data, start, size, is16)
def walk(p, end):
    while p + 8 <= end:
        cid = bytes(fff[p:p+4]); ln = struct.unpack_from('<I', fff, p + 4)[0]
        if cid == b'FFFF': walk(p + 8, p + 8 + ln)
        elif cid == b'PROG': walk(p + 16, p + 8 + ln)
        elif cid == b'WAVE':
            size, start = struct.unpack_from('<II', fff, p + 12)
            waves.append((p + 8, start, size, not (fff[p + 8 + 0x1F] & 1)))
        p += 8 + ln
walk(0, len(fff))

# groups of overlapping waves in the DAT
spans = sorted((w[1], w[1] + w[2] * (2 if w[3] else 1)) for w in waves)
groups = []
for a, b in spans:
    if groups and a < groups[-1][1]: groups[-1][1] = max(groups[-1][1], b)
    else: groups.append([a, b])

rom = bytearray(b'\xff' * ROMSIZE)
top = (0x200 + len(fff) + 15) & ~15
where = {}          # (group start, start & 3 of the 16-bit waves it serves) -> ROM address of the group
for a, b in groups:
    need = sorted(set(w[1] & 3 for w in waves if a <= w[1] < b and w[3])) or [0]
    for m in need:
        top += ((a - m) - top) & 3       # DAT byte s lands at top + s - a: aligned when s = m (mod 4)
        assert top + (b - a) <= ROMSIZE, 'patch set too large for a 4 MB ROM'
        rom[top:top + (b - a)] = dat[a:b]
        where[(a, m)] = top
        top += b - a

import bisect
gstart = [g[0] for g in groups]
for off, start, size, is16 in waves:
    a = gstart[bisect.bisect_right(gstart, start) - 1]
    m = (start & 3) if is16 else min(k[1] for k in where if k[0] == a)
    addr = where[(a, m)] + (start - a)
    if is16:
        assert addr % 4 == 0
        struct.pack_into('<II', fff, off + 4, (size + 1) // 2, addr // 4)
    else:
        struct.pack_into('<II', fff, off + 4, size, addr)

hdr = bytearray(512)
hdr[0:8] = b'INTRWAVE'
hdr[8] = 1; hdr[9] = 1                              # revision, series number
hdr[10:26] = b'GSFULL4M'.ljust(16, b'\0')            # series name
hdr[26:36] = b'11/29/95'.ljust(10, b'\0')            # date
struct.pack_into('<HHI', hdr, 36, 1, 0, ROMSIZE)     # vendor revision, ROM size
hdr[44:172] = b'Stand-in ROM built from GSFULL4M.FFF/.DAT'.ljust(128, b'\0')
hdr[172:236] = b'DOSBox-X'.ljust(64, b'\0')
hdr[236:364] = b'GSFULL4M patch set as a ROM image'.ljust(128, b'\0')
rom[0:512] = hdr
rom[0x200:0x200 + len(fff)] = fff
open(sys.argv[3], 'wb').write(rom)
print('ROM %s: FFF %d bytes at 200h, %d waves in %d groups, data up to %Xh of %Xh' % (sys.argv[3], len(fff), len(waves), len(groups), top, ROMSIZE))
