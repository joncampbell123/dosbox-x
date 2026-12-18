# CPU core test programs

Small DOS .COM programs that compare the DOSBox-X CPU cores (normal, dynamic_x86, dynamic_rec)
with each other and with real CPUs. Most of them fold their results into one checksum or one
line per case, so two runs are compared by the md5 of the output.

* `build.sh [outdir]` generates the .asm files and assembles them with nasm (default `./out`).
* `run.sh [dosbox-x] [bench]` builds into a temporary directory, runs each program on normal,
  dynamic_x86 and dynamic_rec with cputype=486 and pentium, and prints the line count and the
  first 8 hex digits of the output's md5 (CR removed). `bench` also times the loops in `bench/`.

| Program | Generator | Tests | Needs |
|---|---|---|---|
| BTV | gen_setcc_bt.py | SETcc after ALU ops, BT/BTS/BTR/BTC (register, memory, bit offsets past the operand), BSF/BSR flags | 386 |
| LZG | gen_lazyflags.py | the 16 conditions right after an instruction vs. after PUSHFD/POPFD; prints only mismatches (names in lzg-names.txt) | 386 |
| ADS8/16/32 | gen_flagedge.py | ADC/SBB with CF 0/1 on edge values, all 16 SETcc | 386 |
| SHS8/16/32 | gen_flagedge.py | SHL/SHR/SAR by CL 1-31 on edge values | 386 |
| IDN8/16/32 | gen_flagedge.py | INC/DEC/NEG with CF 0/1 | 386 |
| RMW | gen_rmw.py | ADC/SBB/RCL/RCR to memory: plain data, across a 4 KB boundary, on the code page | 386 |
| PFW | gen_rmwpage.py | the same on a read-only page (paging, CR0.WP), #PF counted | 486, real mode |
| STR | gen_strings.py | REP MOVS/STOS: sizes, a16/a32, DF, overlaps, page crossings, 16-bit wrap, code page | 386 |
| SLM | gen_strlimit.py | REP MOVS/STOS near the limit of expand-up/down segments, #GP and partial progress | 386, real mode |
| ROTNOP | gen_rotnop.py | rotates and shifts to a read-only page whose count changes nothing (CL=0, 32, RCL/RCR byte by 9/18/27, ...) | 486, real mode |
| LJC1-6 | gen_lazyjcc.py | Jcc after an ALU op or INC/DEC that follows another flag-setting op in the same block (all 16 conditions, flags after the op); LJC5/6 with MOV/LEA/PUSH/POP before the Jcc | 386 |

"Real mode" means plain DOS without EMM386 or another V86 monitor: these programs enter
protected mode themselves. Programs whose output has no line break print one checksum.

The benchmarks in `bench/` (BSB bit scan, JPB conditional jumps, ADB ADC/SBB, SBL, SHB shifts,
NDB NEG/INC/DEC, RPB REP MOVSD/STOSB/MOVSW) are loops for timing host user time; they print a
checksum at the end.

## Results under DOSBox-X (main-ai, 2026-12-17)

Same on all three cores unless noted. `n md5` = output lines and md5 prefix.

| Program | 486 | pentium |
|---|---|---|
| BTV | 641 46aac0bd | 641 c89dde15 |
| LZG | empty (no mismatches) | empty |
| ADS8 / ADS16 / ADS32 | 856537bb / 3ebe8c29 / 451ab084 | same |
| SHS8 / SHS16 / SHS32 | dff3d065 / 6fd6fd86 / bc30fab8 | be0aed3f / 6fd6fd86 / bc30fab8 |
| IDN8 / IDN16 / IDN32 | 4049717c / fec632e4 / db14d426 | same |
| RMW | 420 503516a3 | 420 9306f643 |
| PFW | 144: normal a1d68274, dynamic 50d85554 | same |
| STR | 588 9745c84a | same |
| SLM | 2160 f8e31065 | same |
| ROTNOP | 158: normal c10748cc, dynamic 5e8b241c | normal d4d87648, dynamic 20bcdc4f |
| LJC1 / LJC2 / LJC3 | 48 d26c4526 / 48 22f2d90e / 48 4f304a25 | same |
| LJC4 / LJC5 / LJC6 | 48 63cc7faf / 48 d0bebd98 / 48 ab9e9a83 | same |

PFW and ROTNOP differ between the cores, which is what they look for: the dynamic cores write back
(and take #PF on a read-only page) for a rotate or shift to memory whose count changes nothing,
the normal core does not touch memory then. What a real 486 and Pentium do is still to be
checked on hardware.
