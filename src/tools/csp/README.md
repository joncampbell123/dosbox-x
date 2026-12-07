# Sound Blaster 16 ASP/CSP: programming notes and tools

The ASP/CSP on the Sound Blaster 16 is an SGS-Thomson ST18932 DSP. Creative used it for
Creative ADPCM, A-law/mu-law, IMA ADPCM, FastSpeech and QSound programs, downloaded by
the drivers. DOSBox-X (`enable asp=true`, `sbtype=sb16`) runs whatever program the guest
downloads on an emulated core (`src/hardware/sb16_csp.cpp`, wired up in
`src/hardware/sblaster.cpp`). These notes describe that emulation for anyone who wants
to write their own CSP programs.

No ST18932 documentation has been found. The model follows the ST18930/31 data sheet,
plus what Creative's programs need to produce bit-exact output. Every guess is marked
*guess* below. Real hardware may differ there, so please report anything you can
check on a real card. Evidence and history are in `TODO.md` ("Sound Blaster 16 ASP/CSP").

## Tools

| File | Purpose |
|---|---|
| `st18asm.py` | Assembler: source in, DSP `01h` byte stream out (`-o`), listing (`-l`), round-trip test (`-t`) |
| `st18dis.py` | Disassembler for DOS `WOxxxx/WIxxxx.CSP` streams and Windows RIFF `.CSP` files (`main`/`init` chunk) |
| `st18sim.py` | Python reference model of the core |
| `st18test.py` | Runs Creative's programs on the model against reference codecs |
| `st18cmp.py` | Compares the C++ core with the Python model, instruction by instruction |
| `st18run.cpp` | Scenario runner for the C++ core (used by `st18cmp.py`) |
| `csptest.c` | DOS test: download, mailbox and DMA playback through a program (Open Watcom) |
| `examples/swap.s` | Minimal program: channel swap, mailbox echo |
| `examples/swap2.s` | The same program written with the shorthands |

Typical cycle:

    python3 st18asm.py -l -o SWAP.CSP examples/swap.s
    (DOS)  csptest swap.csp        ; or csptest -r swap.csp to load through registers

If you change the core, change `sb16_csp.cpp` and `st18sim.py` together and rerun
`st18cmp.py` on Creative's programs.

## Host side

DSP commands (base+0Ch, results on base+0Ah), on top of the normal SB16 set:

| Command | Meaning |
|---|---|
| `01h` | Download. The DSP answers 00h. Send the length minus 1 (low byte, high byte), then the stream: the program bytes, their 16-bit sum and the 16-bit program ID. The DSP answers 00h if the sum matches and the program wrote AAh to the mailbox at start-up, else FFh. The next `03h` returns 55h. |
| `04h m` | Mode register (82h) = m |
| `05h a b` | Register 80h = a, then 81h = b: mailbox word `(b<<8)\|a` to the program, vector 4 |
| `03h` | Read register 80h: low byte of the program's last mailbox word, then vector 5 |
| `0Eh r v` | Write ASP register r |
| `0Fh r` | Read ASP register r |

ASP registers:

| Register | Meaning |
|---|---|
| 80h | Write: data byte of the next mailbox word. Read: low byte of the program's mailbox word, then vector 5. |
| 81h | Write: command byte; sends `(81h<<8)\|80h` to the program on vector 4. Read: high byte of the program's word. |
| 82h | Mode. 70h runs the program. 00h stops it. 8Ch selects memory access from index 0. 8Ah writes with increment, 89h reads with increment. |
| 83h | Program RAM byte (in memory access mode). Otherwise reads 10h. |

The program RAM is 2 KB, 512 words of 32 bits, little-endian. Each byte is stored
permuted: bits 7..0 map to 2, 3, 0, 1, 6, 7, 4, 5. The permutation is its own inverse,
`st18dis.deob`. `st18asm.py` writes permuted bytes, and the 16-bit sum is over those
bytes. `01h` is the DSP ROM doing this for you: 82h = 8Ch, 8Ah, the bytes to 83h,
82h = 00h, 70h.

When mode 70h starts a program, the core restarts: registers, PC, stack, FIFO and flags
are cleared. The data RAM is kept, so a first program (Creative's `init` chunks) can
prepare data for a second one. The start-up code runs until the program reaches its
idle loop.

Once a program runs, normal SB16 DMA playback or recording goes through it, with any
of the usual commands (B0h-BFh, C0h-CFh). Start DMA the usual way. The DSP does not
touch the samples; the program reads and writes them.

## The program's view

### Interrupt vectors

Word addresses 0-5, each normally a branch:

| Vector | Event |
|---|---|
| 0 | Reset (start-up code) |
| 1 | Not used by Creative; never raised |
| 2 | ADC sample tick (recording), once per frame |
| 3 | Playback sample tick, once per frame |
| 4 | Mailbox command: the host wrote register 81h |
| 5 | The host read register 80h (*guess*, see below) |

The emulator raises an interrupt only while the program sits in its idle loop: a
branch to itself (`idle: B ALWAYS idle`) with the stack empty. It then runs the
handler until the program is back there, so every handler must end in `RTI`, and
interrupts never nest. Each handler gets at most 4096 instructions; past that, the
program continues on the next event and a warning is logged once. Start-up gets 1M
instructions. There is no cycle timing.

Sample ticks happen only while DMA runs, at the DMA sample rate: one tick per frame,
mono or stereo.

Vector 5 *(guess)*: Creative's programs answer a read request in two steps. Vector 4
acknowledges with the command byte and leaves the value in `E[1FEh]`; vector 5 copies
`E[1FEh]` to 808h. So the host reads the acknowledgement, then the value.

### Memory and I/O

All data words are 16 bits.

| Space | Size | Notes |
|---|---|---|
| X | 256 words | XRAM |
| Y | 256 words | YRAM |
| E | 000h-1FFh | ERAM (addresses wrap at 200h) |
| E | 800h-808h | I/O, below |

| ERAM | Direction | Meaning |
|---|---|---|
| 800h, 801h | read | Next playback DMA word; each read takes one. On 8-bit DMA, two bytes per word, the first in the low byte (*guess*). The DSP IRQ fires when the block ends. |
| 802h | write | Recording output, one DMA word |
| 803h | write | Recording output, second word of a stereo pair (ignored for mono) |
| 804h, 805h | write | DAC left, right (signed 16-bit; the last value written plays for the frame) |
| 806h, 807h | read | ADC left, right (signed 16-bit; for 8-bit recording, the sample in the high byte) |
| 808h | read | Mailbox word from the host: command (81h) high, data (80h) low |
| 808h | write | Mailbox word to the host |

The program must write AAAAh to 808h before it first reaches its idle loop, or the
`01h` download is refused. Creative's programs acknowledge each command by writing the
command byte to the low byte of 808h; the Windows 95 driver depends on that.

External branch conditions: BE3, BE5 and BE6 read 1; BE4, BS0, BS1, BS2 and RDYOIN
read 0. What drives them on the card is unknown. Creative's start-up code waits for
BE3 and BE5.

### Registers

| Register | Notes |
|---|---|
| A, B | 32-bit accumulators |
| D | 32-bit ALU result register; every ALU result also goes here |
| F | FIFO of four 32-bit entries. Writing to F pushes; reading pops the oldest (0 if empty). |
| T | 16-bit temporary |
| M, N | 16-bit multiplier inputs |
| P | 32-bit product (below) |
| X0, X1, Y0, Y1 | Pointers into X and Y |
| E0, E1, C0, C1 | Pointers into ERAM (12 bits). C0/C1 accesses are not modelled and read 0. |
| S | Shift count, set by `SVR ... mid=2` |
| flags | SR (sign), CR (carry), Z, OVF; MOVF (sticky overflow, cleared when tested); SI, CI (not set by anything) |

A 16-bit operand enters the 32-bit ALU in bits 31-16, low half zero. Moving A, B, D
or F to memory or to the Z bus takes bits 31-16.

Multiplier: P = M × N, as a 32-bit integer with no shift (*guess* for the scaling).
M is signed. N is signed if it came from `R->N`, unsigned if it came from an OPIM
immediate (*guess*). The product appears in P two instructions after M or N is loaded,
and stays until they change.

`INI` sets two modes, and every `INI` sets both, whether or not you name them:

- **SAT**: saturate on overflow. The result takes the sign of the true result (of L
  for `ASL`).
- **MODE=REAL**: clear the low 16 bits of every ALU result.

Creative's code writes `MODE=REAL SAT` on every `INI`. Leaving them out switches both
off.

## Instructions

The syntax is `st18dis.py`'s, using the field names of the ST18930 data sheet.
Numbers are hex, except shift counts and `rN`, which are decimal. Labels and
`name = value` constants can stand for any number. `.org`, `.word` and `.id` are
directives, and `;` starts a comment. One instruction per line, executed in order.
P lags its inputs, as described above; nothing else does.

Operand sources:

- **L by pointer** (OPIN, OPIM): `[X0] [X1] [Y0] [E1] [C0] [C1] T`. `RIN` is not
  modelled.
- **L direct** (OPDI, shifts): `X[a] Y[a] E[a] T[a]` (T ignores the address).
- **R by pointer**: `[X0] [E0] [Y0] [Y1]`.
- **ALU form** `OP(L,R)->dst`: `L` may be `P` (the product) instead of the L operand.
  `R` may be `A/B` in OPIN (the destination accumulator; A if the destination is D or
  F), or `A` in OPDI and OPIM.

### ALU operations

l and r are the 32-bit ALU inputs.

| Name | Result | Name | Result |
|---|---|---|---|
| `ADD` | l + r | `AND` / `OR` / `XOR` | bitwise |
| `ADDC` | l + r + CR | `COMR` | ~r |
| `ADDS` | r + (l >> 4) | `COML` | ~l |
| `ADDX` | not modelled | `TRAA` | l |
| `SUB` | l − r | `TRAB` | r |
| `SUBR` | r − l | `CLR` | 0 |
| `SBC` | l − r − 1 + CR | `SET` | FFFFFFFFh |
| `SBCR` | r − l − 1 + CR | `ASL` | l << 1 (overflow) |
| `SUBS` | r − (l >> 4) | `ASR` | l >> 1 (arithmetic) |
| `SGN` | r, or −r if SR is set (ST18932) | `LSL` / `LSR` | logical, by 1 |
| `NOP` | no ALU result | `LSLB` / `LSRB` | logical, by 8 |
| `NORM` | (normalising shift count of l) << 16 (*guess*) | `ROR` | rotate right by 1 |
| | | `RCE`, `RCER`, `RCR`, `LCCR` | not modelled |

All operations set Z and SR. Adds, subtracts, shifts and rotates also set CR. OVF is
set by overflowing adds, subtracts and `ASL`, and cleared by every other operation.
OPIN and OPDI skip the R memory read when the operation doesn't use R. That matters
for 800h/801h, where every read consumes a DMA word.

### Forms

`OPIN op(L,R)->D|F|A|B L=src R=src [L->T] [L->M] [R->N] Z=D|F|A|B|T|CCR [mods] [Z->dst] [Z->T]`
: The general instruction. The Z bus value is taken *before* the ALU runs, so
  `Z=A Z->[E1]` stores the old A. It goes to `[Y0] [Y1] [E0] [E1] [X0] [X1]` and/or T.
  `L->T`, `L->M` and `R->N` copy the operands. The mods `X+1 X-1 Y+1 Y-1 CE+1 CE-1`
  post-increment or post-decrement the pointers this instruction used, of that RAM
  (CE: E or C pointers).

`OPDI op(L,R)->A|F L=X[a] R=src Z=D|F [Z->dst]`
: Direct address. The Z destination is a memory location by pointer, or a pointer
  register (`X0 X1 Y0 Y1 E0 E1 C0 C1`), which takes the low 12 bits.

`OPIM op(L,R)->A|F L=src R=#imm`
: Immediate in bits 31-16. Also loads M = L and N = imm.

`ASR|LSL|LSR|ROR n L=X[a]|P ->A|F low4=x`
: Shift by n (0-15), or by S if bit 3 of `low4` is set. Sets Z and SR.

`SVR src [a] mid=m ->X|Y|E [Z->T]`
: Store `X0..C1` (pointer values), `A`, `B`, `D`, `F` (pop) or `STA` (flags) at a
  direct address. `mid=2` also sets S from the value. Creative writes the DACs with
  `mid=0`; other mid values are not modelled (Creative uses mid=10h, perhaps a DMA
  request).

`SVR2 rN [a] mid=m ->X|Y|E`
: Second register bank (*guess*): r3 = S, r8 = T.

`B [NOT] cond target [X±1]`, `BSR ...`
: Absolute branch. BSR pushes the return address. `via RAS` returns, popping the
  stack, instead of jumping to the target. The Z transfer fields are not modelled for
  branches.
: Conditions: `ALWAYS SR CR Z OVF MOVF SI CI` and external `BE3 BE4 BE5 BE6 BS0 BS1
  BS2 RDYOIN`.

`BC [NOT] cond A|B|T|F [RTI]`, `BCSR ...`
: Computed branch to bits 8-0 of A or B (high half), T, or F (pop). `BC ALWAYS NONE
  RTI` returns from an interrupt.

`INI [J=#jj] [K=#kkk] [MODE=REAL] [SAT]`
: Load immediates; always sets SAT and MODE.
: K: `X0 X1 E0 E1 C0 C1` (12 bits). For X0/X1, bit 7 turns on circular addressing:
  X0 then steps between the X0 value from the same `INI` and X1.
: J: `Y0 Y1` (7 bits, bit 7 circular in the same way), and `EF` (empty the FIFO).
: Hardware loop: `INI LCD=#jj LCI-LCR=#kkk` repeats a block that starts jj&7 words
  after the following instruction. The block is ((jj bit 7) × 16 + kkk bits 11-8 + 1)
  words long and runs (kkk & FFh) + 1 times.

`RINI rN=#v`
: Second control register bank (*guess*). Only r1 is used: a shift limit. Creative's
  programs do `RINI r2=#030000` before their idle loop; copy that.

The real core has two stack levels. The emulator keeps 16 entries, dropping the oldest
beyond that.

### Shorthands

`st18asm.py` also accepts lowercase shorthands with comma-separated operands. Each
one stands for exactly one instruction above, so the disassembler shows the full form.

| Shorthand | Instruction |
|---|---|
| `ld A\|F, X[a]` | `OPDI TRAA(L,R)->A\|F L=X[a] R=[X0] Z=D` (X, Y or E) |
| `ldi A\|F, #v` | `OPIM TRAB(L,R)->A\|F L=T R=#v` (also loads M = T, N = v) |
| `st R, X[a]` | `SVR R [a] mid=0 ->X` (R: `A B D F STA` or a pointer) |
| `add\|sub\|and\|or\|xor A\|F, X[a]` | `OPDI op(L,A)->A\|F L=X[a] R=[X0] Z=D` (A op memory; `sub` is A − memory, `SUBR`) |
| `ptr P, #v` | `INI P=#v MODE=REAL SAT` |
| `jmp t`, `call t`, `ret` | `B ALWAYS t`, `BSR ALWAYS t`, `B ALWAYS 0000 via RAS` |
| `jif C, t`, `jifnot C, t` | `B C t`, `B NOT C t` |
| `rti` | `BC ALWAYS NONE RTI` |
| `idle` | `B ALWAYS` to its own address: the idle loop |
| `nop` | `.word 0` |

Anything else (pointer-indexed loads and stores, the multiplier, loops, shifts) uses
the full syntax. The two forms can be mixed freely.

## Example

`examples/swap.s`, the whole program:

```
        B ALWAYS start          ; 0 reset
        BC ALWAYS NONE RTI      ; 1
        BC ALWAYS NONE RTI      ; 2 ADC tick
        B ALWAYS tick           ; 3 playback tick
        B ALWAYS mail           ; 4 mailbox
        BC ALWAYS NONE RTI      ; 5 host read
start:  INI E1=#808 MODE=REAL SAT
        OPIM TRAB(L,R)->A L=T R=#aaaa
        OPIN NOP(L,R)->D L=T R=[X0] Z=A Z->[E1]   ; 808h = AAAAh
w3:     B NOT BE3 w3
w5:     B NOT BE5 w5
        RINI r2=#030000
idle:   B ALWAYS idle
tick:   OPDI TRAA(L,R)->A L=E[800] R=[X0] Z=D     ; left in
        SVR A [805] mid=0 ->E                     ; right out
        OPDI TRAA(L,R)->A L=E[801] R=[X0] Z=D     ; right in
        SVR A [804] mid=0 ->E                     ; left out
        BC ALWAYS NONE RTI
mail:   OPDI TRAA(L,R)->A L=E[808] R=[X0] Z=D
        SVR A [808] mid=0 ->E                     ; echo
        BC ALWAYS NONE RTI
```

`examples/swap2.s` is the same program with the shorthands (`jmp start`, `ptr E1, #808`,
`ld A, E[800]`, `st A, E[805]`, `rti`, `idle`).

Creative's programs, disassembled with `st18dis.py`, are the best examples of
everything else: the multiplier, loops, the FIFO, circular buffers. `st18test.py`
shows how to drive one on the Python model before trying it in DOSBox-X.
