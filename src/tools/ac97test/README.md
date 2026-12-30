# ac97test: the AC'97 audio controller ([ac97] type=ich)

`ac97test.c` is a DOS program that programs the Intel 82801AA's audio function directly: registers and
reset, the descriptor list (halting after the last valid buffer, going on after a write to LVI), 3 seconds
of playback at 22050 Hz with interrupts, and a recording at 44100 Hz at the same time. Then a recording alone
at 44100 Hz. Neither recording may have noise.

`ac97test.py` builds it with Open Watcom, runs it in DOSBox-X without a window, and checks the frequencies
of the captured playback:

    ac97test.py [--core normal|dynamic|kvm] [--savestate]

`--savestate` saves a state during the playback and loads it again (needs a build with the debugger). The
helper functions are those of `../audiopci/apcitest.py`.
