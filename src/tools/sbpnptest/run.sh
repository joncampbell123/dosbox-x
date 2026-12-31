#!/bin/bash
# Moves the ports of the Plug & Play Sound Blasters in DOSBox-X and checks where they answer, see README.md.
#   run.sh [dosbox-x binary] [AWE32 ROM file]
# WATCOM defaults to ~/src/open-watcom-v2/rel; set it to use another install.
here=$(cd "$(dirname "$0")" && pwd)
dbx=${1:-$here/../../dosbox-x}
rom=$2
: "${WATCOM:=$HOME/src/open-watcom-v2/rel}"
export WATCOM PATH="$WATCOM/binl64:$PATH" INCLUDE="$WATCOM/h"
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
w=$(mktemp -d)
trap 'rm -rf "$w"' EXIT
(cd "$w" && cp "$here/sbpnp.c" . && wcl -q -bt=dos -ms -fe=SBPNP.EXE sbpnp.c &&
	cp "$here/sbpnp2.c" . && wcl -q -bt=dos -ms -fe=SBPNP2.EXE sbpnp2.c) || exit 1
printf '\xea\x00\x00\xff\xff' > "$w/REBOOT.COM"	# jmp FFFF:0000

# run name sbtype core commands
run() {
	mkdir "$w/$1"
	cp "$w/SBPNP.EXE" "$w/REBOOT.COM" "$w/$1"
	printf '[dosbox]\nmemsize=16\n[cpu]\ncore=%s\ncputype=pentium\ncycles=fixed 30000\nisapnpbios=true\n[midi]\nmpu401=intelligent\nmididevice=none\n[joystick]\njoysticktype=2axis\n[sblaster]\nsbtype=%s\n[emu8k]\nrompath=%s\n[autoexec]\nmount c "%s"\nc:\n%b\nexit\n' \
		"$3" "$2" "$rom" "$w/$1" "$4" > "$w/$1/run.conf"
	(cd "$w/$1" && timeout 60 "$dbx" -conf run.conf -nopromptquit -nopromptfolder -fastlaunch -time-limit 100 > log 2>&1 < /dev/null)
}
# run2 name sbtype sbtype-of-the-second-card core: two cards, a GUS and an NE2000
run2() {
	mkdir "$w/$1"
	cp "$w/SBPNP2.EXE" "$w/$1"
	printf '[dosbox]\nmemsize=16\n[cpu]\ncore=%s\ncputype=pentium\ncycles=fixed 30000\nisapnpbios=true\n[midi]\nmpu401=intelligent\nmididevice=none\n[sblaster]\nsbtype=%s\nsbbase=220\nirq=5\ndma=1\nhdma=5\n[sblaster2]\nsbtype=%s\nsbbase=240\nirq=9\ndma=3\nhdma=6\n[gus]\ngus=true\ngusbase=260\ngusirq=11\ngusdma=7\n[ne2000]\nne2000=true\nnicbase=280\nnicirq=10\nbackend=nothing\n[autoexec]\nmount c "%s"\nc:\nsbpnp2 > out.txt\nexit\n' \
		"$4" "$2" "$3" "$w/$1" > "$w/$1/run.conf"
	(cd "$w/$1" && timeout 60 "$dbx" -conf run.conf -nopromptquit -nopromptfolder -fastlaunch -time-limit 50 > log 2>&1 < /dev/null)
}
fail=0
check() { # name, text that has to be in OUT.TXT
	if tr -d '\r' < "$w/$1/OUT.TXT" | grep -q "$2"; then echo "ok   $1"; else echo "FAIL $1"; tr -d '\r' < "$w/$1/OUT.TXT"; fail=1; fi
}
types="sb16pnp sb16vibra sb16vibra16s awe32 sb32 awe64 awe64gold"
for t in $types; do run "$t" "$t" normal 'sbpnp > out.txt' & done
wait
run dynamic sb16pnp dynamic 'sbpnp > out.txt' &
# after a restart of the guest there is one card, at the configured ports
run restart sb16pnp normal 'if exist flag goto two\necho x > flag\nsbpnp m 260 300 0 > one.txt\nreboot\n:two\nsbpnp s > out.txt' &
wait
run2 two sb16pnp sb16pnp normal &
run2 two-vibra sb16vibra sb16vibra normal &
run2 two-mixed sb16vibra16s awe64 normal &
run2 two-dynamic sb16pnp sb16pnp dynamic &
wait
for t in $types dynamic two two-vibra two-mixed two-dynamic; do check "$t" '^0 failed'; done
check restart 'cards: 1$'
check restart 'active 1, I/O 220 330 388'
[ $fail = 0 ] && echo "all passed"
exit $fail
