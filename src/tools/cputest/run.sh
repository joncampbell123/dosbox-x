#!/bin/bash
# Runs the test programs headless in DOSBox-X on several cores and CPU types and prints each
# program's output checksum, so the cores can be compared (and against README.md).
# usage: run.sh [dosbox-x binary] [bench]
#   bench: also times the benchmark loops (host user time, dynamic_rec and normal)
# Uses a temporary directory that is removed on exit.
here=$(cd "$(dirname "$0")" && pwd)
dbx=${1:-$here/../../dosbox-x}
w=$(mktemp -d)
trap 'rm -rf "$w"' EXIT
"$here/build.sh" "$w" >/dev/null || exit 1
ulimit -c 0
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
# run prog core cputype cycles: prints md5 of the program's output (first 8 hex digits)
# (STF and IOS have page faults: the dynamic cores need their paging option to get the fault frames right)
run() {
	paging=auto
	case $1 in IOS.COM|STF.COM) paging=true;; esac
	nx=auto
	case $1 in NX.COM) nx=true;; esac
	weitek=false
	case $1 in WEITEK.COM) weitek=true;; esac
	apic=auto
	case $1 in APIC.COM) apic=true;; esac
	fpu=true
	case $1 in NOFPU.COM) fpu=false;; esac
	hpet=
	case $1 in HPETTIME.COM) hpet='acpi=2.0\nhpet=true\n';; esac
	printf '[dosbox]\nmemsize=16\n'"$hpet"'weitek=%s\n[dos]\nems=false\n[cpu]\nuse dynamic core with paging on=%s\nenable nx=%s\nenable apic=%s\nfpu=%s\ncore=%s\ncputype=%s\ncycles=%s\n[autoexec]\nmount c %s\nc:\n%s > OUT.TXT\nexit\n' \
		"$weitek" "$paging" "$nx" "$apic" "$fpu" "$2" "$3" "$4" "$w" "$1" > "$w/run.conf"
	rm -f "$w/OUT.TXT"
	timeout 600 "$dbx" -conf "$w/run.conf" -nopromptquit -nopromptfolder -fastlaunch -time-limit 300 >/dev/null 2>&1
	if [ -e "$w/OUT.TXT" ]; then
		printf '%s %s' "$(tr -d '\r' < "$w/OUT.TXT" | wc -l)" "$(tr -d '\r' < "$w/OUT.TXT" | md5sum | cut -c1-8)"
	else
		printf 'no-output'
	fi
}
progs="BTV LZG ADS8 ADS16 ADS32 SHS8 SHS16 SHS32 IDN8 IDN16 IDN32 RMW PFW STR SLM SLO ROTNOP LJC1 LJC2 LJC3 LJC4 LJC5 LJC6 LJC7 SMD FPC FPA VGW MLF IOS STF PFSWITCH IDL UDF1 UDF2 UDF3 UDF4 EIPCARRY LOCKPAGE PRIVOP PAGELINK JMPNULL SMCCROSS FPUSWTCH X87PTR X87LAST X87POST X87WAIT X87IRQ X87INT2 X87CMP X87RC CX8PAGE PFERR SYSENT LTRSEL DTLIMIT TSFAULT TSSBAD BADDESC TSSLIM IOLIM VMOPS"
for cpu in 486 pentium; do
	for p in $progs; do
		line="$p $cpu:"
		for core in normal dynamic_x86 dynamic_rec; do
			line="$line $core=$(run $p.COM $core $cpu 'fixed 50000')"
		done
		echo "$line"
	done
done
for cpu in pentium_mmx pentium_iii pentium_4 k6_2; do
	line="MMX $cpu:"
	for core in normal dynamic_x86 dynamic_rec full; do
		line="$line $core=$(run MMX.COM $core $cpu 'fixed 50000')"
	done
	echo "$line"
done
line="P4SYS pentium_4:"
for core in normal dynamic_x86 dynamic_rec full; do
	line="$line $core=$(run P4SYS.COM $core pentium_4 'fixed 50000')"
done
echo "$line"
for cpu in pentium ppro_slow pentium_ii pentium_iii pentium_4; do
	for p in PAE NX TLBUP; do
		line="$p $cpu:"
		for core in normal dynamic_x86 dynamic_rec full; do
			line="$line $core=$(run $p.COM $core $cpu 'fixed 50000')"
		done
		echo "$line"
	done
done
for t in "PFAGAIN 386" "PFAGAIN 486" "PFAGAIN pentium_4" "CMOVSEQ ppro_slow" "PFERR pentium_iii" "MEDIASMC pentium_iii" "X87SMC pentium_iii" "MEDIASEQ pentium_4" "MEDIASEQ core_i7" "MEDIAMOV pentium_4" "MEDIAFP pentium_4" "MEDIARCP pentium_4" "MEDIASS3 core_i7" "MMXSTATE pentium_4" "XMIX pentium_mmx" "3DNOW k6" "3DNOW k6_2" "K6SYS k6" "K6SYS k6_2" "FPUSTATE pentium_iii" "3DNOW opteron" "K6SYS opteron" "K8SYS opteron" \
	"P4SYS opteron" "PAE opteron" "NX opteron" "MMX opteron" "X87WAIT pentium_mmx" "X87IRQ pentium_mmx" "X87INT2 pentium_mmx" "X87CMP pentium_mmx" "X87CMP opteron" "LONG opteron" "LONGI opteron" "LONG3D opteron" "LONGX opteron" "LONGU opteron" "LONGS opteron" "LONGC opteron" "APIC pentium_iii" "APIC pentium_4" "APIC opteron" \
	"I7SYS core_i7" "PAE core_i7" "NX core_i7" "LONG core_i7" "LONGI core_i7" "LONGX core_i7" "LONGU core_i7" "LONGS core_i7" "LONGC core_i7" "LONG4 core_i7" "SSE4 core_i7" "MMX core_i7" "APIC core_i7"; do
	set -- "$1" "$2" $t
	line="$3 $4:"
	for core in normal dynamic_x86 dynamic_rec full; do
		line="$line $core=$(run $3.COM $core $4 'fixed 50000')"
	done
	echo "$line"
done
# the dynamic core with the FPU of the other cores
for t in "FPC pentium" "FPA pentium" "X87PTR pentium" "X87RC pentium" "X87IRQ pentium_mmx" "XMIX pentium_mmx" "MMX pentium_mmx" "MMX pentium_iii" "FPUSTATE pentium_iii" "MMXSTATE pentium_4"; do
	set -- "$1" "$2" $t
	line="$3 $4:"
	for core in normal dynamic_nodhfpu; do
		line="$line $core=$(run $3.COM $core $4 'fixed 50000')"
	done
	echo "$line"
done
for cpu in 386 486old 486 pentium_iii; do
	line="NEWOPS $cpu:"
	for core in normal dynamic_x86 dynamic_rec full; do
		line="$line $core=$(run NEWOPS.COM $core $cpu 'fixed 50000')"
	done
	echo "$line"
done
for cpu in 486 pentium ppro_slow; do
	line="CMOV $cpu:"
	for core in normal dynamic_x86 dynamic_rec full; do
		line="$line $core=$(run CMOV.COM $core $cpu 'fixed 50000')"
	done
	echo "$line"
done
for cpu in 8086 8086_prefetch 80186 v20 286 386 486 pentium; do
	line="NOFPU $cpu:"
	cores="normal dynamic_x86 dynamic_rec full"
	case $cpu in *_prefetch) cores=normal;; esac
	for core in $cores; do
		line="$line $core=$(run NOFPU.COM $core $cpu 'fixed 5000')"
	done
	echo "$line"
done
for cpu in 8086 8086_prefetch 80186 v20 286 286_prefetch 386 386_prefetch 486 486_prefetch pentium; do
	line="STEPTIME $cpu:"
	cores="normal dynamic_x86 dynamic_rec full simple"
	case $cpu in *_prefetch) cores=normal;; esac
	for core in $cores; do
		line="$line $core=$(run STEPTIME.COM $core $cpu 'fixed 5000')"
	done
	echo "$line"
done
line="HPETTIME pentium_iii:"
for core in normal dynamic_x86 dynamic_rec full simple; do
	line="$line $core=$(run HPETTIME.COM $core pentium_iii 'fixed 50000')"
done
echo "$line"
for cpu in 386 486; do
	line="WEITEK $cpu:"
	for core in normal dynamic_x86 dynamic_rec full; do
		line="$line $core=$(run WEITEK.COM $core $cpu 'fixed 50000')"
	done
	echo "$line"
done
if [ "$2" = bench ]; then
	for b in BSB JPB ADB SBL SHB NDB RPB; do
		for core in dynamic_rec normal; do
			printf '[dosbox]\nmemsize=16\n[cpu]\ncore=%s\ncputype=pentium\ncycles=fixed 2000000\n[autoexec]\nmount c %s\nc:\n%s.COM > OUT.TXT\nexit\n' \
				"$core" "$w" "$b" > "$w/run.conf"
			/usr/bin/time -f '%U' -o "$w/time.txt" "$dbx" -conf "$w/run.conf" -nopromptquit -nopromptfolder -fastlaunch -time-limit 300 >/dev/null 2>&1
			echo "$b $core: $(tail -1 "$w/time.txt") s user, result $(tr -d '\r' < "$w/OUT.TXT")"
		done
	done
fi
