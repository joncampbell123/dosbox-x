# Z80 test

Tests `src/cpu/core_z80.cpp`, the Z80 of the PC-88 (see `src/tools/pc88test`), with the suite of
https://github.com/SingleStepTests/z80 (MIT licence, not included). It has 1000 cases for each of 1604 opcodes:
registers, memory, ports and the number of T states after one instruction, with the undocumented instructions
and flags.

    g++ -O2 -std=c++11 -I../../../include z80test.cpp ../../cpu/core_z80.cpp -o z80test
    ls v1/*.json | tr '\n' '\0' | xargs -0 -P 8 -n 100 ./z80test

Result: 1604000 tests, 0 wrong. The suite has no interrupts.
