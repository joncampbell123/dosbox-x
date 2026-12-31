#!/usr/bin/env bash
# Lets the 32-bit cc1plus.exe of an old MinGW use 4 GB of memory instead of 2 GB on 64-bit Windows:
# sets the "large address aware" bit (20h) in its PE header. The normal and the prefetch core need
# more than 2 GB to compile with these compilers. The code the compiler generates stays the same.
#
# large-address-aware.sh <folder of the toolchain>
set -e
test -d "$1" || { echo "usage: $0 <folder of the toolchain>"; exit 1; }
found=0
while IFS= read -r exe; do
	pe=$(od -An -tu4 -j60 -N4 "$exe" | tr -d ' ')
	sig=$(od -An -tx1 -j"$pe" -N4 "$exe" | tr -d ' ')
	test "$sig" = "50450000" || { echo "$exe: not a PE file"; exit 1; }
	ofs=$((pe + 22))
	old=$(od -An -tu1 -j"$ofs" -N1 "$exe" | tr -d ' ')
	printf "\\$(printf '%03o' $((old | 32)))" | dd of="$exe" bs=1 seek="$ofs" conv=notrunc 2>/dev/null
	echo "$exe: large address aware"
	found=1
done < <(find "$1" -type f -name cc1plus.exe)
test "$found" = 1 || { echo "no cc1plus.exe in $1"; exit 1; }
