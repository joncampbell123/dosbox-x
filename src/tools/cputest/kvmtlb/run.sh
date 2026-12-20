#!/bin/bash
# run.sh [dosbox-x]: KVMTLB.COM (see kvmtlb.asm) on every core, and on kvm with each kvm vga core.
# Every result must be 0000. For kvm, "switches" must not be 0, or the test did not test anything.
# kvm/normal runs five times: without the flush in KVM_EnterState() about half of the runs fail.
here=$(dirname "$(realpath "$0")")
bin=$(realpath "${1:-$here/../../../dosbox-x}")
tmp=$(mktemp -d) || exit 1
trap 'rm -r "$tmp"' EXIT
nasm -f bin -o "$tmp/KVMTLB.COM" "$here/kvmtlb.asm" || exit 1
cd "$tmp" || exit 1
ulimit -c 0
for c in normal dynamic_x86 dynamic_rec kvm/normal kvm/normal kvm/normal kvm/normal kvm/normal kvm/dynamic; do
	core=${c%/*}
	vga=auto
	[ "$core" = kvm ] && vga=${c#*/}
	cat > t.conf <<C
[dosbox]
memsize=16
[cpu]
core=$core
kvm vga core=$vga
cputype=pentium
cycles=max
[midi]
mpu401=none
mididevice=none
[autoexec]
mount c $tmp
c:
KVMTLB i >I.TXT
KVMTLB c >C.TXT
exit
C
	rm -f I.TXT C.TXT
	SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy timeout 120 "$bin" -conf t.conf -nopromptquit \
		-nopromptfolder -fastlaunch -time-limit 100 > out.log 2>&1
	rc=$?
	sw=$(grep -o '[0-9]* times on the emulated core' out.log | cut -d' ' -f1)
	echo "$c rc=$rc INVLPG: $(tr -d '\r\n' < I.TXT) CR3: $(tr -d '\r\n' < C.TXT)${sw:+ switches: $sw}"
done
