# ssefptest

Compares the two ways of `src/cpu/sse_fp.cpp` to do SSE floating point arithmetic: with the floating point of the host
(ordinary numbers, rounding to nearest) and in software. It runs every operation with random and special operands and MXCSR
values both ways and compares the results, the MXCSR and the return value. It stops at the first difference.

Build it in the source tree after `configure`, and run it after changes to `sse_fp.cpp` or with a new compiler or host CPU:

    g++ -O2 -std=gnu++14 -Iinclude -I. $(sdl2-config --cflags) -o ssefptest src/tools/ssefptest/ssefptest.cpp
    ./ssefptest [seconds] [seed]

2026-12-27: no difference in 1000 million operations on x86-64 (GCC 13) and in 600 million on an Apple M1 (Apple clang).
In 32-bit x86 builds there is no host arithmetic, and the program says so.
