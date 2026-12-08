#!/bin/sh
# Run the tests headless in DOSBox-X with gustype=interwave and print the results.
#   run.sh [dosbox-x binary]
set -e
here=$(cd "$(dirname "$0")" && pwd)
dosbox=${1:-$here/../../dosbox-x}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/c"
cp "$here"/*.EXE "$tmp/c/"
cat > "$tmp/t.conf" <<CONF
[dosbox]
isapnpbios=true
memsize=16
[cpu]
cycles=max
[sblaster]
sbtype=none
[gus]
gus=true
gusbase=240
gusirq=5
gusdma=3
gustype=interwave
[autoexec]
mount c "$tmp/c"
c:
IWPORT GUS 240 > OUT.TXT
IWPORT GUS 220 >> OUT.TXT
IWPORT GUS 260 >> OUT.TXT
IWPORT GUS 240 >> OUT.TXT
IWPORT MPU 300 >> OUT.TXT
IWMEM >> OUT.TXT
IWIRQ 5 >> OUT.TXT
IWIRQ 7 >> OUT.TXT
IWIRQ 11 >> OUT.TXT
IWIRQ 15 >> OUT.TXT
IWIRQ 5 >> OUT.TXT
IWDMA 1 >> OUT.TXT
IWDMA 3 >> OUT.TXT
IWDMA 5 >> OUT.TXT
IWDMA 6 >> OUT.TXT
IWDMA 7 >> OUT.TXT
IWDMA 3 >> OUT.TXT
IWMPU 240 332 >> OUT.TXT
exit
CONF
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy "$dosbox" -conf "$tmp/t.conf" -nopromptquit -nopromptfolder -fastlaunch -time-limit 240 >/dev/null 2>&1 || true
cat "$tmp/c/OUT.TXT"
if grep -q "failed" "$tmp/c/OUT.TXT"; then exit 1; fi
