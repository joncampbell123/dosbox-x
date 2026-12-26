#!/usr/bin/env python3
"""Assembles the ROMs for the PC-8801 and writes them as a C header, or as a ROM file for pc88test and other emulators.

    python3 makerom.py                  writes include/pc88_rom.h
    python3 makerom.py file.rom         writes a file of 112 KB, as "pc-88 rom" takes it
"""
import os,sys
sys.dont_write_bytecode = True
import z80asm

HERE = os.path.dirname(os.path.abspath(__file__))
HEADER = os.path.join(HERE,'..','..','..','include','pc88_rom.h')
SIZE = 0x1C000
PARTS = (('main.asm',0x00000),('disk.asm',0x14000),('nmode.asm',0x16000))

def build():
	rom = bytearray(b'\xFF' * SIZE)
	for name,at in PARTS:
		code = z80asm.assemble_file(os.path.join(HERE,name))
		rom[at:at + len(code)] = code
	return rom

def runs(rom):
	"""the parts that are not FFh"""
	at = 0
	while at < SIZE:
		if rom[at] == 0xFF: at += 1; continue
		end = last = at
		while end < SIZE and end - last < 8:	# shorter gaps cost less than a new part
			if rom[end] != 0xFF: last = end
			end += 1
		yield at,bytes(rom[at:last + 1])
		at = last + 1

def header(rom):
	data = bytearray()
	for at,b in runs(rom): data += bytes((at & 255,at >> 8 & 255,at >> 16,len(b) & 255,len(b) >> 8)) + b
	data += b'\xFF\xFF\xFF'
	out = ['/* Written by src/tools/pc88rom/makerom.py from the assembler sources there. Do not edit.',
		' * Parts of the ROM file: 3 bytes offset, 2 bytes length, data. The rest is 0xFF. Offset 0xFFFFFF: the end. */',
		'static const unsigned char pc88_rom[%u] = {' % len(data)]
	for i in range(0,len(data),24): out.append('\t' + ','.join('%u' % b for b in data[i:i + 24]) + ',')
	out[-1] = out[-1][:-1]
	return '\n'.join(out + ['};',''])

if __name__ == '__main__':
	rom = build()
	if len(sys.argv) > 1:
		with open(sys.argv[1],'wb') as f: f.write(rom)
	else:
		with open(HEADER,'w',newline='\n') as f: f.write(header(rom))
