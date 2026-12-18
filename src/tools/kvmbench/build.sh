#!/bin/bash
# Builds the KVM core benchmarks (gen_kvmbench.py) with nasm into OUTDIR (default ./out).
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/out}
mkdir -p "$out" || exit 1
python3 "$here/gen_kvmbench.py" "$out" || exit 1
for a in "$out"/*.asm; do
	n=$(basename "$a" .asm | tr a-z A-Z)
	nasm -f bin -o "$out/$n.COM" "$a" || exit 1
done
echo "COM files: $(ls "$out"/*.COM | wc -l)"
