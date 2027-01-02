#!/bin/bash
# run.sh [dosbox-x]: triple faults and CPU resets from protected mode (triple.asm) on every core.
# "ok": back in real mode through the CMOS shutdown byte (a-e), or one reboot (A-E).
here=$(dirname "$(realpath "$0")")
bin=$(realpath "${1:-$here/../../../dosbox-x}")
tmp=$(mktemp -d) || exit 1
trap 'rm -r "$tmp"' EXIT
nasm -f bin -o "$tmp/TRIPLE.COM" "$here/triple.asm" || exit 1
cd "$tmp" || exit 1
ulimit -c 0
for core in normal dynamic_x86 dynamic_rec kvm; do
	line=
	for k in a b c d e A B C D E; do
		rm -f RESULT.TXT FLAG.TXT
		cat > t.conf <<C
[dosbox]
memsize=8
[cpu]
core=$core
cputype=pentium
cycles=20000
[midi]
mpu401=none
mididevice=none
[autoexec]
mount c $tmp
c:
echo start>>RESULT.TXT
if exist FLAG.TXT exit
echo x>FLAG.TXT
TRIPLE $k >>RESULT.TXT
echo after>>RESULT.TXT
exit
C
		SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy timeout 60 "$bin" -conf t.conf -nopromptquit \
			-nopromptfolder -fastlaunch -time-limit 20 > out.log 2>&1
		rc=$?
		r=$(tr -d '\r' < RESULT.TXT | tr '\n' ' ')
		case $k in
			[a-e]) want="start back in real mode after " ;;
			*) want="start start " ;;
		esac
		if [ $rc = 0 ] && [ "$r" = "$want" ]; then line="$line $k:ok"; else line="$line $k:FAIL(rc=$rc $r)"; fi
	done
	echo "$core$line"
done
