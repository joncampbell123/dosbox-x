#!/bin/bash
# Code replaced without a CPU write after it has run, on each core: by DMA (dmacode.asm) and by the
# ROM paging of an ATI VGA Wonder XL (atirom.asm, which must print 0).
# usage: run.sh [dosbox-x binary] [cores...]
here=$(cd "$(dirname "$0")" && pwd)
dbx=${1:-$here/../../../dosbox-x}
shift
cores=${*:-normal dynamic_x86 dynamic_rec}
w=$(mktemp -d)
trap 'rm -rf "$w"' EXIT
nasm -f bin -o "$w/DMACODE.COM" "$here/dmacode.asm" || exit 1
nasm -f bin -o "$w/ATIROM.COM" "$here/atirom.asm" || exit 1
python3 - "$w/ati.bin" <<'E' || exit 1
import sys
r = bytearray(65536)
r[0:4] = bytes([0x55,0xAA,0x40,0xCB])	# 32KB, init: RETF
for p in range(4,16): r[p*4096:p*4096+3] = bytes([0xB0,p,0xCB])	# MOV AL,p / RETF
r[0x7fff] = (-sum(r[:0x7fff])) & 255	# checksum
open(sys.argv[1],'wb').write(r)
E
ulimit -c 0
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
# run <core> <program> <more config>
run() {
	printf '[cpu]\ncore=%s\ncputype=pentium\n[midi]\nmpu401=none\nmididevice=none\n%b\n[autoexec]\nmount c %s\nc:\n%s > OUT.TXT\nexit\n' "$1" "$3" "$w" "$2" > "$w/run.conf"
	rm -f "$w/OUT.TXT"
	timeout 60 "$dbx" -conf "$w/run.conf" -nopromptquit -nopromptfolder -fastlaunch -time-limit 30 > "$w/run.log" 2>&1
	out=$(tr -d '\r' < "$w/OUT.TXT" 2>/dev/null | head -1)
	printf '%-12s %s: %s\n' "$1" "$2" "${out:-no output}"
}
for c in $cores; do
	run "$c" DMACODE '[sblaster]\nsbtype=sb16\nsbbase=220\nirq=7\ndma=1'
	run "$c" ATIROM "[dosbox]\nmachine=svga_ati_vgawonderxl\n[video]\nvga bios use rom image=true\nvga bios rom image=$w/ati.bin"
done
