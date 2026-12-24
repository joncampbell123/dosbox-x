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
