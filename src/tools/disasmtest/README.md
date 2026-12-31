# Tests of the debugger's disassembler

`disasmtest.cpp` is a program around `src/debug/debug_disasm.cpp`; `stub/` has the few declarations of DOSBox-X that
the file needs. It reads lines of hexadecimal bytes and prints the length and text of the first instruction of each.

    g++ -O1 -g -std=gnu++14 -fsanitize=address,undefined -Istub -o disasmtest disasmtest.cpp ../../debug/debug_disasm.cpp
    echo "66 0f 6f 07" | ./disasmtest p4 32
    echo "48 8b 05 10 00 00 00" | ./disasmtest p4 64
    python3 ndisasm.py ./disasmtest
    python3 opcodes.py ./disasmtest

| Script | Tests | Result |
|---|---|---|
| ndisasm.py | 505056 encodings of one byte, 0F, 0F 38 and 0F 3A opcodes, with and without 66h, F2h and F3h, as 16-bit, 32-bit and 64-bit code, the last also with REX prefixes: length, name and registers against `ndisasm` (NASM), and memory errors with the sanitizers. Names and encodings that ndisasm treats differently are in `KNOWN`, `KNOWN64` and `NAMES` | 0 other differences |
| opcodes.py | the 256 opcodes of the 8080 mode, NEC's instructions, 3DNow!, what depends on the CPU type, what `core_i7` has more than `opteron`, and 64-bit code: the registers that REX selects, addresses relative to RIP, 64-bit constants, the instructions that are not there | 684 tests, 0 wrong |

In DOSBox-X: `cputype=v20` or `v30`, `DEBUGBOX V20DOS.COM` (`../v20test`) and a breakpoint at the label `code80`. The
register window shows "8080" in place of "Real" and the code window 8080 instructions; step, step over (F10) and
breakpoints work there.

64-bit code: `cputype=opteron`, and `LONG S` of `../cputest` stays in 64-bit mode for 4 seconds, with known values in all
registers and a timer interrupt. The debugger shows 64-bit registers and addresses while the guest is in that mode.
