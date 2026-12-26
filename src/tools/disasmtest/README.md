# Tests of the debugger's disassembler

`disasmtest.cpp` is a program around `src/debug/debug_disasm.cpp`; `stub/` has the few declarations of DOSBox-X that
the file needs. It reads lines of hexadecimal bytes and prints the length and text of the first instruction of each.

    g++ -O1 -g -std=gnu++14 -fsanitize=address,undefined -Istub -o disasmtest disasmtest.cpp ../../debug/debug_disasm.cpp
    echo "66 0f 6f 07" | ./disasmtest p4 32
    python3 ndisasm.py ./disasmtest
    python3 opcodes.py ./disasmtest

| Script | Tests | Result |
|---|---|---|
| ndisasm.py | 96000 encodings of one byte and 0F opcodes, with and without 66h, F2h and F3h, as 16-bit and 32-bit code: length, name and registers against `ndisasm` (NASM), and memory errors with the sanitizers. Names and encodings that ndisasm treats differently are in `KNOWN` and `NAMES` | 0 other differences |
| opcodes.py | the 256 opcodes of the 8080 mode, NEC's instructions, 3DNow!, and what depends on the CPU type | 570 tests, 0 wrong |

In DOSBox-X: `cputype=v20` or `v30`, `DEBUGBOX V20DOS.COM` (`../v20test`) and a breakpoint at the label `code80`. The
register window shows "8080" in place of "Real" and the code window 8080 instructions; step, step over (F10) and
breakpoints work there.
