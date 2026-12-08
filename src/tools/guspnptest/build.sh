#!/bin/sh
# Build the DOS test programs with Open Watcom (16-bit DOS, small model).
# WATCOM defaults to ~/src/open-watcom-v2/rel; set it to use another install.
set -e
cd "$(dirname "$0")"
: "${WATCOM:=$HOME/src/open-watcom-v2/rel}"
export WATCOM PATH="$WATCOM/binl64:$PATH" INCLUDE="$WATCOM/h"
for p in IWIRQ IWDMA IWPORT IWMEM IWMPU IWROMDMP IWSYNTH; do
	wcl -q -bt=dos -ms -fe=$p.EXE $p.C
done
rm -f ./*.o ./*.obj ./*.err
