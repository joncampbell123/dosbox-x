#!/bin/bash
# Runs the KVM core benchmarks headless on several cores at cycles=max and prints the wall time
# of each (best of N runs, minus NULL.COM's start-up time), in seconds.
# usage: run.sh [dosbox-x binary] [runs] [cores...]
#   default cores: normal dynamic_x86 dynamic_rec kvm
# KVM_BENCH_LOGDIR=dir keeps each run's log there (the KVM core's exit statistics are in it).
# Uses a temporary directory that is removed on exit.
here=$(cd "$(dirname "$0")" && pwd)
dbx=${1:-$here/../../dosbox-x}
runs=${2:-3}
if [ $# -ge 2 ]; then shift 2; else shift $#; fi
cores=${*:-normal dynamic_x86 dynamic_rec kvm}
w=$(mktemp -d)
trap 'rm -rf "$w"' EXIT
"$here/build.sh" "$w" >/dev/null || exit 1
ulimit -c 0
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
progs="NULL CBBENCH IOBENCH OUTBENCH VGABENCH VESABNCH PLANBNCH RETRACE PITWAIT"
# one prog core: prints the best wall time in seconds
one() {
	local best=
	for r in $(seq 1 $runs); do
		printf '[dosbox]\nmemsize=16\n[dos]\nems=false\n[cpu]\ncore=%s\ncycles=max\n[autoexec]\nmount c %s\nc:\n%s\nexit\n' \
			"$2" "$w" "$1" > "$w/run.conf"
		local t0=$(date +%s.%N)
		timeout 300 "$dbx" -conf "$w/run.conf" -nopromptquit -nopromptfolder -fastlaunch -time-limit 200 > "$w/run.log" 2>&1
		local t1=$(date +%s.%N)
		[ -n "$KVM_BENCH_LOGDIR" ] && cp "$w/run.log" "$KVM_BENCH_LOGDIR/$1.$2.$r.log"
		local t=$(echo "$t1 - $t0" | bc)
		if [ -z "$best" ] || [ $(echo "$t < $best" | bc) = 1 ]; then best=$t; fi
	done
	echo $best
}
printf '%-9s' "program"; for c in $cores; do printf '%12s' $c; done; echo
declare -A base
for c in $cores; do base[$c]=$(one NULL $c); done
printf '%-9s' "(start)"; for c in $cores; do printf '%12.2f' ${base[$c]}; done; echo
for p in $progs; do
	[ $p = NULL ] && continue
	printf '%-9s' $p
	for c in $cores; do
		t=$(one $p $c)
		printf '%12.2f' $(echo "$t - ${base[$c]}" | bc)
	done
	echo
done
