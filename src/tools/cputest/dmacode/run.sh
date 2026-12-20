#!/bin/bash
# DMA writes into code that has already run (dmacode.asm), on each core.
# usage: run.sh [dosbox-x binary] [cores...]
here=$(cd "$(dirname "$0")" && pwd)
dbx=${1:-$here/../../../dosbox-x}
shift
cores=${*:-normal dynamic_x86 dynamic_rec}
w=$(mktemp -d)
trap 'rm -rf "$w"' EXIT
nasm -f bin -o "$w/DMACODE.COM" "$here/dmacode.asm" || exit 1
ulimit -c 0
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
for c in $cores; do
	printf '[cpu]\ncore=%s\ncputype=pentium\n[midi]\nmpu401=none\nmididevice=none\n[sblaster]\nsbtype=sb16\nsbbase=220\nirq=7\ndma=1\n[autoexec]\nmount c %s\nc:\nDMACODE > OUT.TXT\nexit\n' "$c" "$w" > "$w/run.conf"
	rm -f "$w/OUT.TXT"
	timeout 60 "$dbx" -conf "$w/run.conf" -nopromptquit -nopromptfolder -fastlaunch -time-limit 30 > "$w/run.log" 2>&1
	printf '%-12s %s\n' "$c" "$(tr -d '\r' < "$w/OUT.TXT" 2>/dev/null | head -1)"
done
