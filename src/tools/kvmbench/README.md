# KVM core benchmarks

Small DOS programs that each do a fixed amount of one kind of work that costs exits under
`core=kvm`, for comparing the KVM core with the emulated cores (see KVM-TODO.md).

| Program | What it does |
|---|---|
| CBBENCH | 100000 INT 21h AH=30h (callback round trips) |
| IOBENCH | 1000000 `IN AL,61h` (port read exits) |
| OUTBENCH | 1000000 `OUT 80h,AL` (queued port writes) |
| VGABENCH | mode 13h, 20 full-screen fills with `REP STOSD` |
| VESABNCH | VESA mode 101h, 20 frames of 5 banks (bank switch through INT 10h) |
| PLANBNCH | mode 12h: 200000 PutPixels (bit mask, latch load, write), 768000 plane reads; mode X: 100 fills |
| RETRACE | 70 frames of waiting for vertical retrace on 3DAh |
| PITWAIT | 18 waits for a reload of PIT channel 0, polling its count (latch, two reads) |
| NULL | nothing: the start-up and shut-down time that run.sh subtracts |

- `build.sh [outdir]` writes the sources with `gen_kvmbench.py` and assembles them with nasm.
- `run.sh [dosbox-x] [runs] [cores...]` runs each program headless at `cycles=max` on each core
  (default: normal, dynamic_x86, dynamic_rec, kvm) and prints the best wall time of `runs` runs
  (default 3) less NULL's, in seconds. With `KVM_BENCH_LOGDIR=dir` it keeps each run's log, which
  has the KVM core's exit statistics. Its temporary directory is removed when it exits.

The times include the program's own mode sets and DOS calls, so only the comparison between cores
means much. Run nothing else on the host meanwhile.
