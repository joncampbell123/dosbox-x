# timelimit

    python3 timelimit.py [--dosbox PATH] [--core CORE ...]

Test for the command line option `-time-limit`: DOSBox-X has to end after 10 seconds, also if the guest restarts every three
seconds (`reboot.asm`), or if a save state is loaded that was saved earlier or later than that. The limit is in emulated time,
which stands still in the debugger and is slower than real time if the host is too slow. Needs a DOSBox-X with the debugger,
and nasm. Takes about 30 seconds; exit status 0 if all pass.
