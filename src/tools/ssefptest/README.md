# ssefptest

Compares the two ways of `src/cpu/sse_fp.cpp` to do SSE floating point arithmetic: with the floating point of the host
(ordinary numbers, rounding to nearest) and in software. It runs every operation with random and special operands and MXCSR
values both ways and compares the results, the MXCSR and the return value. It stops at the first difference.

Build it in the source tree after `configure`, and run it after changes to `sse_fp.cpp` or with a new compiler or host CPU:

    g++ -O2 -std=gnu++14 -Iinclude -I. $(sdl2-config --cflags) -o ssefptest src/tools/ssefptest/ssefptest.cpp
    ./ssefptest [seconds] [seed]

2026-12-27: no difference in 1000 million operations on x86-64 (GCC 13) and in 600 million on an Apple M1 (Apple clang).
32-bit x86 (`-m32 -msse`, GCC 13): none in 90 million. There the host functions must not contain x87 or MMX instructions,
because the guest's registers may be in the host FPU; this prints nothing if that is so:

    g++ -m32 -O2 -msse -std=gnu++14 -Iinclude -I. $(sdl2-config --cflags) -c -o sse_fp.o src/cpu/sse_fp.cpp
    objdump -d --no-show-raw-insn sse_fp.o | grep -E '^ .*\s(f[a-z]+|emms)\s|%mm[0-7]|%st'

The program says so if a build has no host arithmetic (32-bit x86 with Clang).
