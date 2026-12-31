#!/usr/bin/env python3
"""spktest.py [--dosbox PATH] [--old PATH] [--only NAME...] [--jobs N] [--keep]

The sound of the PC speaker while other sound cards render the mixer in the middle of a millisecond: runs spktest.c in
DOSBox-X and measures the WAV capture. The helpers are those of ../audiopci/apcitest.py.

  tone, notes, pwm   a 600 Hz tone, two notes in turns, digitized sound. "-opl" writes to the FM chip at the same time,
                     "-accurate" has "sample accurate=true". They have to sound like the speaker alone
  pc98, pc98-opl     the beep of a PC-98, "-opl" with the FM board
  reset              the computer restarts during a tone, the next tone has to be right
  state              a save state is loaded in the middle of a tone (needs the debugger)
  state-new          the same state in a new DOSBox-X, where the speaker is silent

--dosbox  the DOSBox-X binary (default: src/dosbox-x of this tree)
--old     another binary that writes the state for state-new
--only    only these tests
--jobs    so many at the same time (default 4)
--keep    keep the work directory and print its path (it is deleted otherwise)

Needs Open Watcom (WATCOM, or ~/src/open-watcom-v2/rel). Exit status 0 if all tests pass."""
import argparse, array, glob, os, shutil, subprocess, sys, tempfile, time, wave
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'audiopci'))
import apcitest as ap

TESTS = ('tone', 'tone-opl', 'tone-accurate', 'notes', 'notes-opl', 'pwm', 'pwm-opl', 'pwm-accurate', 'pc98', 'pc98-opl',
         'reset', 'state', 'state-new')

def run(binary, d, name, mode, save=None, load=None):
    """the samples of the WAV file"""
    os.mkdir(d)
    cap = os.path.join(d, 'capture')
    os.mkdir(cap)
    shutil.copy(os.path.join(os.path.dirname(d), 'spktest.exe'), d)
    ctl = ap.Control() if save or load else None
    pc98 = 'pc98' in name
    dos = 'dx-capture /A spktest %s\n' % mode
    if name == 'reset': dos = 'if exist second goto second\necho 1 > second\n%s:second\ndx-capture /A spktest tone\n' % dos
    with open(os.path.join(d, 'test.conf'), 'w') as f:
        f.write('[dosbox]\nmachine=%s\ncaptures=%s\n%s[cpu]\ncputype=486\ncycles=fixed 30000\n[mixer]\nrate=44100\n%s'
                '[sblaster]\nsbtype=%s\n[midi]\nmpu401=none\nmididevice=none\n[autoexec]\nmount c "%s"\nc:\n%sexit\n' %
                ('pc98' if pc98 else 'svga_s3', cap, 'mcp_server=%d\ndebugger headless=true\n' % ctl.port if ctl else '',
                 'sample accurate=true\n' if 'accurate' in name else '', 'none' if pc98 else 'sb2', d, dos))
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    with open(os.path.join(d, 'dosbox.txt'), 'wb') as o:
        proc = subprocess.Popen([binary, '-conf', os.path.join(d, 'test.conf'), '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                                 '-time-limit', '30'], cwd=d, env=env, stdout=o, stderr=o)
    try:
        if ctl:
            ctl.accept(30)
            end = time.time() + 30
            while not glob.glob(os.path.join(cap, '*.wav')):
                if time.time() > end: raise IOError('no sound')
                time.sleep(0.05)
            def debugger(*commands):
                for c in commands:
                    if not ctl.req(c)[0]: raise IOError(c + ' failed')
                    if c == 'BREAK': time.sleep(0.2)
            time.sleep(1.2)
            if save: debugger('BREAK', 'EXEC SAVESTATE ' + save, 'EXEC RUN')
            time.sleep(0.7)
            if load: debugger('BREAK', 'EXEC LOADSTATE ' + load, 'EXEC RUN')
        proc.wait(60)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
    wavs = glob.glob(os.path.join(cap, '*.wav'))        # a capture goes on after a reset
    if len(wavs) != 1: raise IOError('%d WAV files' % len(wavs))
    with wave.open(wavs[0]) as w:
        s = array.array('h', w.readframes(w.getnframes()))
    if sys.byteorder != 'little': s.byteswap()
    return s[::2]

def half_periods(s):
    """in ms"""
    o = sorted(s)
    middle = (o[len(o) // 10] + o[len(o) * 9 // 10]) / 2
    e = [i + (a - middle) / (a - b) for i, (a, b) in enumerate(zip(s, s[1:])) if (a < middle) != (b < middle)]
    return [(b - a) / 44.1 for a, b in zip(e, e[1:])]

def check(name, s):
    start = next((i for i, v in enumerate(s) if abs(v - s[0]) > 1500), None)
    if start is None: return False, 'silent'
    if name.startswith('state') or name == 'reset':     # sound with one or two breaks, in parts of 0.1 s
        bad = parts = 0
        for i in range(start, len(s) - 4410, 4410):
            p = s[i:i + 4410]
            if max(p) - min(p) < 1500: continue
            h = half_periods(p)
            parts += 1
            if sum(abs(x - 0.8331) > 0.05 for x in h) > 1 or not 100 < len(h) < 130: bad += 1
        return bad <= (4 if name == 'reset' else 2) and parts - bad > 12, '%d parts with sound, %d of them wrong' % (parts, bad)
    s = s[start + 2205:start + 2205 + 39690]
    if name.startswith('pwm'):          # averages of 8 samples take away the 16 kHz
        for _ in range(3): s = [sum(s[i:i + 8]) / 8 for i in range(len(s) - 7)]
        slow = [0]                      # the mixer moves the middle to 0: take away the average of 8 periods
        for v in s: slow.append(slow[-1] + v)
        s = [s[i + 177] - (slow[i + 355] - slow[i]) / 355 for i in range(len(s) - 354)]
        amp, rest = ap.fit(s, 44100, 1193182 / 75 / 16)
        return amp > 3000 and rest < amp * 0.15, 'sine wave %.0f, everything else %.0f' % (amp, rest)
    want = (1988, 1491) if name.startswith('notes') else (1988,)
    want = [500 * 4096 / 2457600] if name.startswith('pc98') else [500 * c / 1193182 for c in want]
    h = half_periods(s)
    off = [min(abs(x - w) for w in want) for x in h]
    bad = sum(x > 0.06 for x in off)
    count = len(h) if name.startswith('notes') else abs(len(h) - 900 / want[0]) < 3
    return bad == 0 and bool(count), '%d half periods, %d wrong, at most %.3f ms' % (len(h), bad, max(off, default=0))

def test(a, work, name):
    d, state = os.path.join(work, name), os.path.join(work, 'state.sav')
    try:
        if name == 'state': s = run(a.dosbox, d, name, 'tonelong', os.path.join(work, 'same.sav'), os.path.join(work, 'same.sav'))
        elif name == 'state-new':
            run(a.old or a.dosbox, d + '-save', name, 'tonelong', state)
            s = run(a.dosbox, d, name, 'quietlong', None, state)
        else: s = run(a.dosbox, d, name, name.replace('-accurate', '').replace('reset', 'tonereset').replace('-', ''))
        good, text = check(name, s)
    except (OSError, subprocess.TimeoutExpired) as e:
        good, text = False, str(e)
    print('%s %-14s %s' % ('ok  ' if good else 'FAIL', name, text), flush=True)
    return good

def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[1])
    p.add_argument('--dosbox', default=os.path.join(ap.ROOT, 'src', 'dosbox-x'))
    p.add_argument('--old')
    p.add_argument('--only', nargs='+', choices=TESTS, default=TESTS)
    p.add_argument('--jobs', type=int, default=4)
    p.add_argument('--keep', action='store_true')
    a = p.parse_args()
    a.dosbox = os.path.abspath(a.dosbox)
    if a.old: a.old = os.path.abspath(a.old)
    ap.HERE = HERE      # build() copies the source from there
    work = tempfile.mkdtemp(prefix='spktest.')
    try:
        ap.build(work, 'spktest.c', 'spktest.exe', False)
        with ThreadPoolExecutor(a.jobs) as pool: good = all(list(pool.map(lambda n: test(a, work, n), a.only)))
    finally:
        if a.keep: print('work directory:', work)
        else: shutil.rmtree(work, ignore_errors=True)
    print('PASSED' if good else 'FAILED')
    return 0 if good else 1

if __name__ == '__main__':
    sys.exit(main())
