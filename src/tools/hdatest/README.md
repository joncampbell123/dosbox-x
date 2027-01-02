# hdatest: the High Definition Audio controller ([hdaudio] type=ich6)

`hdatest.c` is a DOS program (32-bit, with the CauseWay extender) that programs the Intel ICH6 controller and
the codec directly: registers and reset, commands through CORB/RIRB and the immediate command registers, what the
codec says about itself, amplifiers and pins, then 3 seconds of playback at 44100 Hz with interrupts and a
24-bit recording at 48000 Hz at the same time, both started together with SSYNC. Then a recording alone at
44100 Hz, which must be free of noise.

`hdatest.py` builds it with Open Watcom, runs it in DOSBox-X without a window, and checks the frequencies
of the captured playback:

    hdatest.py [--core normal|dynamic|kvm] [--savestate]

`--savestate` saves a state during the playback and loads it again (needs a build with the debugger). The
helper functions are those of `../audiopci/apcitest.py`.
