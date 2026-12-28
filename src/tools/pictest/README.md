# pictest: the PIC mask register and the timer interrupt

A DOS program (Pentium or later, for RDTSC) that checks what a guest sees of port 21h, which the KVM
core queues instead of handling each write at once:

    nasm -f bin -o pictest.com pictest.asm
    pictest > out.txt

It leaves IRQ 0 and the mask as they were. The first two numbers must be 0 on every core: no timer
interrupt may arrive while it is masked, and the register must read back what was written. The others
are for comparing two builds or cores:

- the time from unmasking a requested IRQ 0 to its handler, after the IRQ waited for a timer period
  and right after it was requested. The time stamp counter also counts while DOSBox-X waits for the
  host's time, so single values of 1 to 3 ms are normal; compare the averages of several runs, best
  with a fixed cycle count (`cycles=200000`).
- how many mask register writes fit into four timer periods.
- how much a loop gets done while IRQ 0 comes in, and while it is masked and waits all the time. A
  waiting IRQ must not slow the guest down.

# ticktest: a program gets time to run between two timer interrupts

    nasm -f bin -o ticktest.com ticktest.asm
    ticktest

IRQ 0 comes at 1000 Hz for 10 seconds, and a loop looks at the counter of its handler all the time. It
prints how many ticks the loop saw late (another one had come already) and how many came at once at
the most. Expected: 0 and 1 on the emulated cores. On the KVM core a few are possible, more on a busy
host and with low fixed cycles, where a millisecond has little time for the guest. In 10000 ticks:

| core=kvm, idle / busy host | before 2026-12-28 | since |
|---|---|---|
| cycles=20000 | 260-395 / 730-878 | 27-29 / 12-15 |
| cycles=50000 | 63-77 / 60-79 | 6-8 / 1-2 |
| cycles=200000 | 12-15 / 11-19 | 0 / 0 |
| cycles=max | 0-1 / 5-7 | 0 / 0-1 |
