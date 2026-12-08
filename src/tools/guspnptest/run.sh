#!/bin/sh
# Run the tests headless in DOSBox-X with gustype=interwave and print the results.
#   run.sh [dosbox-x binary]
set -e
here=$(cd "$(dirname "$0")" && pwd)
dosbox=${1:-$here/../../dosbox-x}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/c"
cp "$here"/*.EXE "$tmp/c/"
cat > "$tmp/t.conf" <<CONF
[dosbox]
isapnpbios=true
memsize=16
[cpu]
cycles=max
[sblaster]
sbtype=none
[gus]
gus=true
gusbase=240
gusirq=5
gusdma=3
gustype=interwave
[autoexec]
mount c "$tmp/c"
c:
IWPORT GUS 240 > OUT.TXT
IWPORT GUS 220 >> OUT.TXT
IWPORT GUS 260 >> OUT.TXT
IWPORT GUS 240 >> OUT.TXT
IWPORT MPU 300 >> OUT.TXT
IWMEM >> OUT.TXT
IWIRQ 5 >> OUT.TXT
IWIRQ 7 >> OUT.TXT
IWIRQ 11 >> OUT.TXT
IWIRQ 15 >> OUT.TXT
IWIRQ 5 >> OUT.TXT
IWDMA 1 >> OUT.TXT
IWDMA 3 >> OUT.TXT
IWDMA 5 >> OUT.TXT
IWDMA 6 >> OUT.TXT
IWDMA 7 >> OUT.TXT
IWDMA 3 >> OUT.TXT
IWMPU 240 332 >> OUT.TXT
exit
CONF
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy "$dosbox" -conf "$tmp/t.conf" -nopromptquit -nopromptfolder -fastlaunch -time-limit 240 >/dev/null 2>&1 || true
cat "$tmp/c/OUT.TXT"
fail=0
if grep -q "failed" "$tmp/c/OUT.TXT"; then fail=1; fi

# IWSYNTH: enhanced mode voices from ROM and DRAM, recorded through the integration device.
# The ROM image holds a square wave of period 64 (+/-64) in its first 64KB.
mkdir "$tmp/cap"
python3 -c "
import sys
b = bytearray(b'\xff' * (1 << 20))
for i in range(0x10000): b[i] = 64 if (i % 64) < 32 else 256 - 64
open(sys.argv[1], 'wb').write(b)" "$tmp/rom.bin"
cat > "$tmp/s.conf" <<CONF
[dosbox]
isapnpbios=true
memsize=16
captures=$tmp/cap
[cpu]
cycles=max
integration device=true
[sblaster]
sbtype=none
[gus]
gus=true
gusbase=240
gusirq=5
gusdma=3
gustype=interwave
gusmemsize=8192
gus rom file=$tmp/rom.bin
[autoexec]
mount c "$tmp/c"
c:
IWSYNTH > SYNTH.TXT
exit
CONF
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy "$dosbox" -conf "$tmp/s.conf" -nopromptquit -nopromptfolder -fastlaunch -time-limit 60 >/dev/null 2>&1 || true
cat "$tmp/c/SYNTH.TXT"
if grep -q "failed" "$tmp/c/SYNTH.TXT"; then fail=1; fi
# expected: 44100 Hz voice rate / period 64, 32, 16
python3 -c "
import sys, wave, array
want = [44100.0 / 64, 44100.0 / 32, 44100.0 / 16]
names = ['ROM 8-bit', 'DRAM 8-bit SUAI 1', 'DRAM 16-bit']
files = sorted(sys.argv[1:])
bad = len(files) != 7
if len(files) >= 4:
    # offset mode, LOFF 0 ROFF FFFh: left only
    w = wave.open(files[3]); a = array.array('h', w.readframes(w.getnframes()))
    rl = (sum(v * v for v in a[0::2]) / max(len(a) // 2, 1)) ** 0.5
    rr = (sum(v * v for v in a[1::2]) / max(len(a) // 2, 1)) ** 0.5
    ok = rl > 100 and rr < rl / 100
    bad |= not ok
    print('IWSYNTH offset mode: left rms %.0f, right rms %.0f %s' % (rl, rr, 'passed' if ok else 'failed'))
for i, f in enumerate(files[:3]):
    w = wave.open(f); r = w.getframerate(); ch = w.getnchannels()
    d = array.array('h', w.readframes(w.getnframes()))[::ch]
    d = d[len(d) // 4:]                     # skip the start
    # smooth over 8 samples (the 44.1 to 48 kHz resampling leaves ripple near the edges), then count
    # rising edges with hysteresis at a quarter of the peak
    m = [sum(d[k:k + 8]) / 8.0 for k in range(0, len(d) - 8)]
    t = max(abs(v) for v in m) / 4 if m else 1
    x = 0; hi = m[0] > 0 if m else False
    for v in m:
        if not hi and v > t: hi = True; x += 1
        elif hi and v < -t: hi = False
    hz = x * float(r) / max(len(m), 1)
    ok = abs(hz - want[i]) < want[i] * 0.03
    bad |= not ok
    print('IWSYNTH %s: %.0f Hz (want %.0f) %s' % (names[i], hz, want[i], 'passed' if ok else 'failed'))
if len(files) >= 6:
    def chan(f):
        w = wave.open(f); return w.getframerate(), array.array('h', w.readframes(w.getnframes()))[0::2]
    # tremolo: RMS over 5ms windows swings by more than 4x
    r, d = chan(files[4]); n = r // 200
    env = [(sum(v * v for v in d[k:k + n]) / n) ** 0.5 for k in range(len(d) // 4, len(d) - n, n)]
    ok = min(env) > 0 and max(env) / min(env) > 4
    bad |= not ok
    print('IWSYNTH tremolo: window rms %.0f to %.0f %s' % (min(env), max(env), 'passed' if ok else 'failed'))
    # vibrato: pitch over 40ms windows (smoothed rising edges) sweeps by more than 15%
    r, d = chan(files[5]); m = [sum(d[k:k + 8]) / 8.0 for k in range(0, len(d) - 8)]
    t = max(abs(v) for v in m) / 4; edges = []; hi = m[0] > 0
    for k, v in enumerate(m):
        if not hi and v > t: hi = True; edges.append(k)
        elif hi and v < -t: hi = False
    win = r * 40 // 1000; fr = []
    for s0 in range(len(m) // 8, len(m) - win, win // 2):
        e = [x for x in edges if s0 <= x < s0 + win]
        if len(e) > 2: fr.append((len(e) - 1) * float(r) / (e[-1] - e[0]))
    ok = len(fr) > 4 and max(fr) / min(fr) > 1.15 and min(fr) > 500 and max(fr) < 900
    bad |= not ok
    print('IWSYNTH vibrato: %.0f to %.0f Hz %s' % (min(fr) if fr else 0, max(fr) if fr else 0, 'passed' if ok else 'failed'))
if len(files) == 7:
    # effects: the delayed wave from voice 8, silent for the first ~23ms (1000 frames)
    w = wave.open(files[6]); r = w.getframerate(); d = array.array('h', w.readframes(w.getnframes()))[0::2]
    onset = next((k for k, v in enumerate(d) if abs(v) > 200), len(d)) * 1000.0 / r
    m = [sum(d[k:k + 8]) / 8.0 for k in range(0, len(d) - 8)]
    t = max(abs(v) for v in m) / 4; edges = []; hi = m[0] > 0
    for k, v in enumerate(m):
        if not hi and v > t: hi = True; edges.append(k)
        elif hi and v < -t: hi = False
    f = (len(edges) - 1) * float(r) / (edges[-1] - edges[0]) if len(edges) > 2 else 0
    ok = 20 <= onset <= 40 and abs(f - 44100.0 / 64) < 44100.0 / 64 * 0.02
    bad |= not ok
    print('IWSYNTH effects: onset %.1f ms, %.0f Hz %s' % (onset, f, 'passed' if ok else 'failed'))
if len(files) != 7: print('IWSYNTH: %d WAV files recorded, want 7 failed' % len(files))
sys.exit(1 if bad else 0)" "$tmp"/cap/*.wav || fail=1
exit $fail
