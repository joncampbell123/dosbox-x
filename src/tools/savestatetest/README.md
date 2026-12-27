# Save states during calls of DOSBox-X's DOS kernel and BIOS

`savestat.c` reads the DOS time in a loop (`delay()`). For each call the DOS kernel of DOSBox-X runs INT 1Ah in an emulation
loop of its own, on the host's stack, which a save state does not contain. DOSBox-X has to save and load outside of such calls.

    savestatetest.py [--dosbox PATH] [--core CORE ...] [--runs N] [--keep]

Each run saves a state at a random time, loads it in the same DOSBox-X and in a new one, and checks that the program goes on
where it was saved and that DOSBox-X comes back to the DOS prompt after it. The run "key" saves while the program waits for a
key, a call that does not end: BREAK must stop the guest anyway. Four runs at a time, about 15 seconds for each four.

Needs a DOSBox-X with the debugger and Open Watcom (`WATCOM`, default `~/src/open-watcom-v2/rel`).

core=kvm shows the problem best, since the guest spends most of its time in callbacks there: without the wait about half
of the runs fail.
