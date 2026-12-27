# fpu80test

`src/fpu/fpu_soft80.cpp` calculates with the 80-bit numbers of the x87 in software, for hosts that have no x87 (ARMv8,
64-bit Visual Studio builds) and `fpu precision=extended` in dosbox.conf. This program compares it with the x87 of the
computer it runs on, so it needs an x86 CPU and GCC (for libquadmath):

    g++ -O2 -I../../fpu -o /tmp/fpu80test fpu80test.cpp ../../fpu/fpu_soft80.cpp -lquadmath
    /tmp/fpu80test [tests for each operation, 2000000] [seed, 1] [only this operation]
    /tmp/fpu80test bench

Operands are random and edge values (denormals, pseudo-denormals, zeros, infinities, exponents that meet, significands
that are halves of the shorter formats), with all precisions and rounding modes, and with overflow and underflow masked
or not. Compared are all 80 bits of the result, the exception flags except DE, C1, and for FPREM, FPREM1 and FUCOM all
condition codes. It prints the first ten differences of an operation and the number of them; the exit code is 1 if there
are any. `-m32` tests the code for hosts without 128-bit integers.

On a Zen 4: 0 differences in 60 million tests of each operation. How many bits FPREM reduces in one step when it is not
done (C2=1) is up to the CPU: the code does it as the Zen 4 does. NaNs, unsupported numbers, and operations that are
invalid or divide by zero are not in the test, fpu.cpp deals with them.

## Sine, arctangent, logarithm and the others

FSIN, FCOS, FPTAN, FPATAN, F2XM1, FYL2X and FYL2XP1 come after that. Real CPUs differ from each other in the last bit
there, so the code aims at the correctly rounded result, and the test makes two checks:

- "checked with 113 bits": the result and C1 against the function of libquadmath, rounded to 64 bits. This leaves out
  the results that 113 bits cannot decide, denormal results, and arguments the instruction is not defined for.
- "x87": not more than one unit in the last place from the CPU, and the same exception flags (except DE).

On a Zen 4, 4 million tests of each: 0 wrong. 0.4 to 2.5% of the results are one bit from the CPU's, 12% for FPTAN.
For large angles the code uses the pi of 66 bits that Intel's and AMD's FPUs have, so FSIN of pi is not that of a C
library. FSINCOS is FSIN and FCOS together.

`gen_tables.py` (needs mpmath) makes src/fpu/fpu_soft80_tables.h, the constants of these functions.

## DOSBox-X as on an ARM host

To test the whole FPU code of such hosts on x86-64, in another directory:

    ./configure --disable-fpu-x86 CXXFLAGS="-O2 -DFPU_NO_LONG_DOUBLE"

Then core=normal and core=dynamic_rec use it (dynamic_x86 has its own code for the x87). The programs X87CMP, X87POST,
LONGX and LONGU of src/tools/cputest, the other x87 programs, 3DNOW and MMX have to print the same with
`fpu precision=extended` as in a normal build, except for the last bit of the instructions above: on a Zen 4 this is
seen in 11 of the 700 sequences of LONGX and 13 of LONGU (the comments in longx.asm and longu.asm say what a number is).
