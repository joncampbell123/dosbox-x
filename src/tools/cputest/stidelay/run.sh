#!/bin/bash
# The one instruction delay of STI (gen.py), on each core.
# usage: run.sh [dosbox-x binary] [cores...]
here=$(cd "$(dirname "$0")" && pwd)
dbx=${1:-$here/../../../dosbox-x}
shift
cores=${*:-normal dynamic_x86 dynamic_rec}
w=$(mktemp -d)
trap 'rm -rf "$w"' EXIT
python3 "$here/gen.py" "$w/stidelay.asm" && nasm -f bin -o "$w/STIDELAY.COM" "$w/stidelay.asm" || exit 1
ulimit -c 0
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
for c in $cores; do
for cyc in 3000 60000 max; do
	printf '[cpu]\ncore=%s\ncputype=pentium\ncycles=%s\n[midi]\nmpu401=none\nmididevice=none\n[autoexec]\nmount c %s\nc:\nSTIDELAY > OUT.TXT\nexit\n' "$c" "$cyc" "$w" > "$w/run.conf"
	rm -f "$w/OUT.TXT"
	timeout 100 "$dbx" -conf "$w/run.conf" -nopromptquit -nopromptfolder -fastlaunch -time-limit 60 > "$w/run.log" 2>&1
	out=$(tr -d '\r' < "$w/OUT.TXT" 2>/dev/null | head -1)
	printf '%-12s %-6s %s\n' "$c" "$cyc" "${out:-no output}"
done
done
