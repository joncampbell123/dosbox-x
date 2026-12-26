# NEC V20 and V30 tests (cputype=v20, v30)

`src/cpu/core_v20.cpp` has everything of the V20 core that does not depend on DOSBox-X above a thin layer
of macros. With `V20_STANDALONE` defined it takes that layer from `v20_standalone.h` (1 MB of memory, the
registers, I/O that reads FFh), so these programs run the same code without the emulator.

    g++ -O2 -std=gnu++14 -I. -o v20test v20test.cpp -lz
    g++ -O2 -std=gnu++14 -I. -o cpmtest cpmtest.cpp
    nasm -f bin -o V20DOS.COM v20dos.asm

| Program | Tests | Result |
|---|---|---|
| v20test | the V20 test suite of Daniel Balsom, recorded from a real V20: https://github.com/SingleStepTests/v20 (MIT licence, not included), the files of `v1_native_binary`. Registers, memory and flags after each instruction, with the initial state of the suite. `ls v1_native_binary/*.MOO.gz \| xargs -P 8 -n 10 ./v20test`; `-v n` shows n wrong tests of each file | version 1.0.5: 3125000 tests, 0 wrong |
| cpmtest | CP/M programs that test an 8080 (not included), in the 8080 mode: TST8080, 8080PRE, CPUTEST, 8080EXM, from https://altairclone.com/downloads/cpu_tests/ | all pass; 8080EXM takes about a minute |
| V20DOS.COM | in DOSBox-X: BRKEM, CALLN, RETEM, DOS calls and timer interrupts from 8080 code, the mode flag, single step | 13 lines with "ok" |

`masks.h` has the flags that the instructions leave undefined, from the metadata of the suite; v20test does
not compare them. The suite has no BRKEM and nothing for the 8080 mode. The mode switches follow NEC's
user's manual (October 1986); the 8080 instructions, flags and undocumented opcodes are those of an Intel
8080, whether the real V20 differs somewhere is not known.
