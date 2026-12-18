#!/bin/bash
# Profile DOSBox-X's dynamic cores (dynamic_x86, dynamic_rec) with Linux perf,
# with the translated blocks named by guest CS:EIP (see src/cpu/perf_jit.h).
#
# usage: scripts/perf-dyn-x86.sh <output dir> <dosbox-x binary> [dosbox-x arguments...]
#
# Example (a CPU bound run: fixed cycles above what the host can do, so that
# every run executes the same guest work and only host time changes):
#   scripts/perf-dyn-x86.sh /tmp/prof src/dosbox-x -conf doom.conf -time-limit 250
#   with [cpu] core=dynamic_x86 (or dynamic_rec), cycles=fixed 2000000 and the program run
#   from [autoexec], followed by "exit".
#
# Needs perf access: kernel.perf_event_paranoid at 2 or lower
#   (sudo sysctl kernel.perf_event_paranoid=2).
#
# Output in <output dir>:
#   perf.data, perf.jit.data   raw and JIT-injected samples
#   jit-<pid>.dump, jitted-*.so  the translated blocks (one ELF file each)
#   report.txt                 samples per symbol, all of DOSBox-X
#   report-blocks.txt          samples per translated block only
#   summary.txt                share of time in translated code, the code
#                              cache stubs, DOSBox-X itself and the rest
# Look at a hot block with:
#   perf annotate -i <dir>/perf.jit.data "dynx86 0170:0001A2B4/32"
# The directory can be large (one small ELF file per translated block):
# delete it when done.

set -e
if [ $# -lt 2 ]; then
	sed -n '2,30p' "$0"
	exit 1
fi
out=$1; shift
dosbox=$1; shift

mkdir -p "$out"
out=$(cd "$out" && pwd)
# keep perf's build-id cache in the output directory, not in ~/.debug
export PERF_BUILDID_DIR="$out/buildid"

DOSBOX_X_PERF=jitdump DOSBOX_X_PERF_DIR="$out" \
	perf record -k mono -F 2000 -o "$out/perf.data" -- "$dosbox" "$@"

perf inject --jit -i "$out/perf.data" -o "$out/perf.jit.data"

perf report -i "$out/perf.jit.data" --stdio --no-children --sort dso,sym \
	--percent-limit 0.2 > "$out/report.txt" 2>/dev/null
perf report -i "$out/perf.jit.data" --stdio --no-children --sort sym \
	--percent-limit 0.1 2>/dev/null | awk '/^#/ || / dyn(x86|rec) [0-9A-F]+:/' \
	> "$out/report-blocks.txt"

# share per area: translated blocks, stubs, the dosbox-x binary, the rest
perf report -i "$out/perf.jit.data" --stdio --no-children --sort dso,sym \
	--percent-limit 0 2>/dev/null | awk '
	/^#/ || NF < 3 { next }
	{
		p = $1; sub("%", "", p)
		line = $0
		if (line ~ /dyn(x86|rec) runcode\+link stubs/) stub += p
		else if (line ~ /dyn(x86|rec) [0-9A-F]+:/) block += p
		else if ($2 ~ /dosbox-x/) host += p
		else other += p
	}
	END {
		printf "translated blocks   %6.2f%%\n", block
		printf "runcode/link stubs  %6.2f%%\n", stub
		printf "dosbox-x functions  %6.2f%%\n", host
		printf "other (libs,kernel) %6.2f%%\n", other
	}' > "$out/summary.txt"

cat "$out/summary.txt"
echo "reports in $out"
