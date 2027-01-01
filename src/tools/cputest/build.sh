#!/bin/sh
# Builds the test programs (generated .asm and bench/*.asm) with nasm into OUTDIR (default ./out).
# usage: build.sh [outdir]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/out}
mkdir -p "$out"
for g in setcc_bt lazyflags flagedge rmw rmwpage strings strlimit seglimop rotnop lazyjcc idle cpuinfo undef smcdisp fpuconv fpuarith vgawrite mulflags iostring stackframe mmx 3dnow long cmovseq mediaseq weitek; do
	python3 "$here/gen_$g.py" "$out" >/dev/null
done
python3 "$here/gen_mediaseq.py" "$out" 1 moves >/dev/null
python3 "$here/gen_mediaseq.py" "$out" 1 arith >/dev/null
python3 "$here/gen_mediaseq.py" "$out" 1 rcp >/dev/null
python3 "$here/gen_mediaseq.py" "$out" 1 sse3 >/dev/null
for f in "$here"/bench/*.asm; do cp "$f" "$out/"; done
cp "$here/pfswitch.asm" "$here/eipcarry.asm" "$here/lockpage.asm" "$here/privop.asm" "$here/pagelink.asm" "$here/jmpnull.asm" "$here/smccross.asm" "$here/fpuswtch.asm" "$here/x87ptr.asm" "$here/x87last.asm" "$here/x87post.asm" "$here/x87wait.asm" "$here/nofpu.asm" "$here/x87irq.asm" "$here/x87int2.asm" "$here/x87cmp.asm" "$here/x87rc.asm" "$here/cmov.asm" "$here/newops.asm" "$here/vmops.asm" "$here/mediasmc.asm" "$here/x87smc.asm" "$here/cx8page.asm" "$here/pferr.asm" "$here/pfagain.asm" "$here/sysent.asm" "$here/ltrsel.asm" "$here/dtlimit.asm" "$here/tsfault.asm" "$here/tssbad.asm" "$here/baddesc.asm" "$here/tsslim.asm" "$here/iolim.asm" "$here/p4sys.asm" "$here/pae.asm" "$here/nx.asm" "$here/tlbup.asm" "$here/k6sys.asm" "$here/k8sys.asm" "$here/i7sys.asm" "$here/apic.asm" "$here/long.asm" "$here/fpustate.asm" "$here/mmxstate.asm" "$here/xmix.asm" "$here/rtc.asm" "$here/pmtimer.asm" "$here/tscpit.asm" "$here/tscvga.asm" "$here/repouts.asm" "$here/steptime.asm" "$here/hpettime.asm" "$out/"
for a in "$out"/*.asm; do
	n=$(basename "$a" .asm | tr a-z A-Z)
	nasm -f bin -w-number-overflow -o "$out/$n.COM" "$a"
done
ls "$out"/*.COM | wc -l | sed 's/^/COM files: /'
