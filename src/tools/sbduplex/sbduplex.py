#!/usr/bin/env python3
"""sbduplex.py [--dosbox PATH] [--exe SBDUPLEX.EXE] [--core CORE] [--only NAME...] [--keep]

Full duplex of the Sound Blaster 16: runs sbduplex.c in DOSBox-X, which plays a 2 kHz tone and records the 1 kHz tone of
"recording source" at the same time, one with the 8 bit and the other with the 16 bit DMA channel. Checked are the
interrupts, halting and ending each of the two, the recording, and that the output of DOSBox-X has the tone that is played
and not the recorded one. The helpers are those of ../audiopci/apcitest.py.

  p16-*   16 bit playback and 8 bit recording       *-rec    the recording is started first
  p8-*    8 bit playback and 16 bit recording       *-state  with a save state (needs the debugger)

--dosbox  the DOSBox-X binary (default: src/dosbox-x of this tree)
--exe     the built program; without it it is built with Open Watcom
--only    only these tests
--keep    keep the work directory and print its path (it is deleted otherwise)

Exit status 0 if all tests pass."""
import argparse, array, glob, os, shutil, subprocess, sys, tempfile, threading, time, wave

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True  # no __pycache__ in the source tree
sys.path.insert(0, os.path.join(HERE, '..', 'audiopci'))
import apcitest as ap

TESTS = {
    # name: (rate, bits and channels of the playback, of the recording, what is first, DMA channels, sbtype)
    'p16-play': (22050, 16, 2, 8, 1, 'play', (1, 5), 'sb16'),
    'p16-rec': (22050, 16, 1, 8, 2, 'rec', (3, 7), 'sb16'),
    'p8-play': (22050, 8, 1, 16, 2, 'play', (1, 5), 'sb16vibra'),
    'p8-rec': (22050, 8, 2, 16, 1, 'rec', (0, 6), 'sb16'),
    'fast': (44100, 16, 2, 8, 2, 'play', (1, 5), 'awe32'),
    'p16-state': (22050, 16, 2, 8, 1, 'state', (1, 5), 'sb16'),
    'p8-state': (22050, 8, 1, 16, 1, 'state', (1, 5), 'sb16'),
}

def find(d, name):
    return next((os.path.join(d, f) for f in os.listdir(d) if f.lower() == name), None)

def state(ctl, d, log):
    def wait_for(name):
        end = time.time() + 40
        while not find(d, name):
            if time.time() > end: raise IOError('no ' + name)
            time.sleep(0.02)
    try:
        ctl.accept(40)
        sav = os.path.join(d, 'test.sav')
        for name, command in (('save.now', 'EXEC SAVESTATE '), ('load.now', 'EXEC LOADSTATE ')):
            wait_for(name)
            time.sleep(0.3)
            for c in ('BREAK', command + sav, 'EXEC RUN'):
                if not ctl.req(c)[0]: raise IOError(c + ' failed')
                if c == 'BREAK': time.sleep(0.2)
    except Exception as e:
        log.append('error: %s' % e)

def run(a, work, name, result):
    rate, pbits, pch, rbits, rch, order, dma, sbtype = TESTS[name]
    d = os.path.join(work, name)
    os.mkdir(d)
    shutil.copy(os.path.join(work, 'sbduplex.exe'), d)
    log, conf, cap = [], os.path.join(d, 'test.conf'), os.path.join(d, 'capture')
    ctl = ap.Control() if order == 'state' else None
    with open(conf, 'w') as f:
        f.write('[dosbox]\nmachine=svga_s3\nmemsize=8\ncaptures=%s\n%s[cpu]\ncore=%s\ncputype=pentium\nintegration device=true\ncycles=fixed 40000\n[mixer]\nrate=44100\n'
                '[midi]\nmpu401=none\nmididevice=none\n[sblaster]\nsbtype=%s\nsbbase=220\nirq=%d\ndma=%d\nhdma=%d\n'
                'recording source=1khz tone\n[autoexec]\nmount c "%s"\nc:\nsbduplex %d %d %d %d %d %s\nexit\n' %
                ((cap, 'mcp_server=%d\ndebugger headless=true\n' % ctl.port if ctl else '', a.core, sbtype,
                  10 if order == 'rec' else 5) + dma + (d, rate, pbits, pch, rbits, rch, order)))
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    with open(os.path.join(d, 'dosbox.txt'), 'wb') as o:
        proc = subprocess.Popen([a.dosbox, '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch', '-time-limit', '90'],
                                cwd=d, env=env, stdout=o, stderr=o)
        t = threading.Thread(target=state, args=(ctl, d, log), daemon=True) if ctl else None
        if t: t.start()
        try:
            proc.wait(a.timeout)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            log.append('DOSBox-X did not finish')
    text = find(d, 'sbduplex.log')
    text = open(text, errors='replace').read().rstrip() if text else '(no log)'
    good = text.endswith('PASSED') and not log
    log.insert(0, text)

    rec = find(d, 'rec.raw')
    if rec:
        with open(rec, 'rb') as f: b = f.read()
        s = array.array('h', b) if rbits == 16 else [(x - 128) * 256 for x in b]
        if rbits == 16 and sys.byteorder == 'big': s.byteswap()
        for c in range(rch):
            level, rest = ap.fit(s[c::rch], rate)
            ok = abs(level - 16384) < 330 and rest < (160 if rbits == 8 else 5)
            log.append('%s recording, channel %d of %d: 1 kHz tone %.0f, the rest %.0f' % ('ok  ' if ok else 'FAIL', c + 1, rch, level, rest))
            good = good and ok
    else: good = False

    # the output, in parts of 100 ms: the tone of the playback, everything else, and 1 kHz
    frames = 16384 // (pbits // 8 * pch)
    freq = int((2000 * frames + rate // 2) // rate) * rate / frames
    s = array.array('h')
    wav = glob.glob(os.path.join(cap, '*.wav'))
    if not wav:
        result[name] = (False, log + ['FAIL no WAV capture'])
        return
    with wave.open(wav[0]) as w: b = w.readframes(w.getnframes())
    s.frombytes(b[:len(b) // 4 * 4])
    if sys.byteorder == 'big': s.byteswap()
    s, n = s[::2], 4410
    parts = [ap.fit(s[i:i + n], 44100, freq) + (ap.fit(s[i:i + n], 44100)[0],) for i in range(0, len(s) - n, n)]
    top = max(p[0] for p in parts)
    full = [p for p in parts if p[0] > top * 0.95]
    clean = [p for p in full if p[1] < top * 0.05 and p[2] < top * 0.02]
    leak = [p for p in parts if p[0] < top * 0.01 and p[2] > top * 0.01]
    ok = top > 4000 and len(full) > 80 and len(clean) > len(full) * 0.95 and not leak
    log.append('%s output: %.1f s of the %.1f Hz tone, level %.0f, %.1f s of it clean, %.1f s with only the recorded tone' %
               ('ok  ' if ok else 'FAIL', len(full) / 10, freq, top, len(clean) / 10, len(leak) / 10))
    result[name] = (good and ok, log)

def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[1])
    p.add_argument('--dosbox', default=os.path.join(ap.ROOT, 'src', 'dosbox-x'))
    p.add_argument('--exe')
    p.add_argument('--core', default='auto')
    p.add_argument('--only', nargs='*', choices=list(TESTS), default=list(TESTS))
    p.add_argument('--jobs', type=int, default=7)
    p.add_argument('--timeout', type=int, default=100)
    p.add_argument('--keep', action='store_true')
    a = p.parse_args()
    ap.HERE = HERE      # build() copies the source from there
    work = tempfile.mkdtemp(prefix='sbduplex.')
    result = {}
    try:
        if a.exe: shutil.copy(a.exe, os.path.join(work, 'sbduplex.exe'))
        else: ap.build(work, 'sbduplex.c', 'sbduplex.exe')
        names = list(a.only)
        lock = threading.Lock()
        def worker():
            while True:
                with lock:
                    if not names: return
                    name = names.pop(0)
                try:
                    run(a, work, name, result)
                except Exception as e:
                    result[name] = (False, ['error: %s' % e])
        threads = [threading.Thread(target=worker) for _ in range(a.jobs)]
        for t in threads: t.start()
        for t in threads: t.join()
    finally:
        if a.keep: print('work directory:', work)
        else: shutil.rmtree(work, ignore_errors=True)
    for name in a.only: print('== %s: %s\n%s\n' % (name, 'passed' if result[name][0] else 'FAILED', '\n'.join(result[name][1])))
    good = all(result[n][0] for n in a.only)
    print('PASSED' if good else 'FAILED')
    return 0 if good else 1

if __name__ == '__main__':
    sys.exit(main())
