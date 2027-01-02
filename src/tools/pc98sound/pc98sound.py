#!/usr/bin/env python3
"""pc98sound.py [--dosbox PATH] [--exe PC98SND.EXE] [--only NAME...] [--keep]

Sound recording in PC-98 mode: runs pc98snd.c in DOSBox-X with the 1 kHz tone as the recording source. The helpers are
those of ../audiopci/apcitest.py.

  86-*     the PCM part of the PC-9801-86 in different formats: pitch, level, noise, interrupts, speed
  mix      the same with FM music and a CD, and different volumes for the recording (A466h). Needs genisoimage.
  vol      the volumes of FM, CD and PCM in the output (A466h) and the mute (A66Eh). Needs genisoimage.
  play     playback with the interrupts of the FIFO: one each time it runs low, none while the handler is busy
  over     the FIFO of the PC-9801-86 is not read: full, overflow, reset
  wss-*    the Windows Sound System of the later PC-9821 models, [wss] wss=true: capture and playback by DMA, with the
           IRQs and DMA channels it can have. The playback has to be in the output of DOSBox-X.
  id       the same without the FM board: the ID at A460h is that of a PC-9821 without the PCM of the PC-9801-86
  sb-*     the Sound Blaster 16 for the PC-98 at D2h: recording and playback by DMA, sb-old with the commands of the
           Sound Blaster 2.0
  state    a save state that is loaded while the CS4231 is at another I/O address (needs the debugger)

--dosbox  the DOSBox-X binary (default: src/dosbox-x of this tree)
--exe     the built program; without it it is built with Open Watcom
--only    only these tests
--keep    keep the work directory and print its path (it is deleted otherwise)

Exit status 0 if all tests pass."""
import argparse, array, os, shutil, subprocess, sys, tempfile, threading, time, wave

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True  # no __pycache__ in the source tree
sys.path.insert(0, os.path.join(HERE, '..', 'audiopci'))
import apcitest as ap

RATES = (44100, 33075, 22050, 16537.5, 11025, 8268.75, 5512.5, 4134.375)
TESTS = {
    # name: (arguments, bits, high byte first, channels, sampling rate, [wss] lines, FM board)
    '86-16s': ('86 32 0', 16, True, 2, RATES[0], None, 'board86'),
    '86-16m': ('86 22 2', 16, True, 1, RATES[2], None, 'board86'),
    '86-8s': ('86 72 1', 8, True, 2, RATES[1], None, 'board86c'),
    '86-8m': ('86 52 4', 8, True, 1, RATES[4], None, 'auto'),
    '86-8k': ('86 32 5', 16, True, 2, RATES[5], None, 'board86'),
    'mix': ('mix', 16, True, 2, RATES[1], None, 'board86'),
    'vol': ('vol', 0, True, 2, 0, None, 'board86'),
    'play': ('play', 0, True, 0, 0, None, 'board86'),
    'over': ('over', 0, True, 0, 0, None, 'board86'),
    'wss-12-1': ('wss 12 1 50', 16, False, 2, 22050, 'irq=12\ndma=1\n', 'auto'),
    'wss-3-0': ('wss 3 0 40', 16, False, 1, 22050, 'irq=3\ndma=0\n', 'auto'),
    'wss-10-3': ('wss 10 3 10', 8, False, 2, 22050, 'irq=10\ndma=3\n', 'auto'),
    'wss-6-1': ('wss 6 1 00', 8, False, 1, 22050, 'irq=6\ndma=1\n', 'auto'),
    'id': ('wss 12 3 50', 16, False, 2, 22050, '', 'off'),
    'sb-5-3': ('sb 5 3 16 2', 16, False, 2, 22050, None, 'auto'),
    'sb-10-0': ('sb 10 0 16 1', 16, False, 1, 22050, None, 'auto'),
    'sb-3-3': ('sb 3 3 8 2', 8, False, 2, 22050, None, 'auto'),
    'sb-12-0': ('sb 12 0 8 1', 8, False, 1, 22050, None, 'off'),
    'sb-old': ('sb 5 3 8 1 old', 8, False, 1, 22222, None, 'auto'),
    'state': ('state', 0, False, 0, 0, 'irq=12\ndma=1\n', 'auto'),
}

def find(d, name):
    return next((os.path.join(d, f) for f in os.listdir(d) if f.lower() == name), None)

def samples(b, bits, big, signed):
    if bits == 8: return [(x - 256 if x > 127 else x) * 256 if signed else (x - 128) * 256 for x in b]
    s = array.array('h', b)
    if big == (sys.byteorder == 'little'): s.byteswap()
    return s

def playback(name):
    """the tone in the output: length, level, start"""
    s = array.array('h')
    with open(name, 'rb') as f: b = f.read()
    s.frombytes(b[:len(b) // 4 * 4])
    n = 4410                                    # 100 ms
    found = [ap.fit(s[i:i + 2 * n:2], 44100) for i in range(0, len(s) - 2 * n, 2 * n)]
    loud = [level for level, rest in found if level > 3000]
    start = next((i for i, x in enumerate(found) if x[0] > 3000), 0)
    return len(loud) / 10.0, sorted(loud)[len(loud) // 2] if loud else 0, start / 10.0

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

# mixer_86() in pc98snd.c: how loud FM, the recording source and the CD are
MIXES = (('all', 1, 1, 1), ('FM only', 1, 0, 0), ('line input and CD', 0, 1, 1), ('FM 10/15, line and CD 5/15', 2 / 3, 1 / 3, 1 / 3),
         ('nothing', 0, 0, 0), ('the same as the 4th, no output', 2 / 3, 1 / 3, 1 / 3))

def mixes(d, log):
    good = True
    for i, (what, fm, source, cd) in reversed(list(enumerate(MIXES))):  # the first one is so loud that it is clipped
        name = find(d, 'mix%d.raw' % i)
        if not name: log.append('FAIL no recording, ' + what); good = False; continue
        with open(name, 'rb') as f: s = samples(f.read(), 16, True, True)
        ok, text = True, []
        for c, side in enumerate(('left', 'right')):
            got = [ap.amplitude(s[c::2][:4096], f, RATES[1]) for f in (300.04, 1000, 2000)]
            for g, want in zip(got, (18765 * fm, 16384 * source, (8000, 4000)[c] * cd)):
                if abs(g - want) > (want * (0.1 if i == 0 else 0.03) if want else 60): ok = False
            text.append('%s: FM %.0f, source %.0f, CD %.0f' % (side, *got))
        log.append('%s %s: %s' % ('ok  ' if ok else 'FAIL', what, '; '.join(text)))
        good = good and ok
    return good

# volume_86() in pc98snd.c: FM, the CD and the PCM in the output
VOLUMES = (('all', 1, 1, 1), ('FM only', 1, 0, 0), ('CD only', 0, 1, 0), ('PCM only', 0, 0, 1), ('FM 10/15, CD and PCM 5/15', 2 / 3, 1 / 3, 1 / 3),
           ('mute', 0, 0, 0), ('all again', 1, 1, 1), ('nothing', 0, 0, 0))

def volumes(d, log):
    wavs = [f for f in os.listdir(d) if f.endswith('.wav')]
    if len(wavs) != 1: log.append('FAIL %d WAV files' % len(wavs)); return False
    with wave.open(os.path.join(d, wavs[0])) as w: s = samples(w.readframes(w.getnframes()), 16, False, True)
    start = next((i for i in range(0, len(s), 2) if abs(s[i]) > 1000), 0) // 2
    good, full = True, None
    for i, (what, *want) in enumerate(VOLUMES):
        at = start + int(44100 * (0.3 * i + 0.13))
        got = [[ap.amplitude(s[at * 2 + c:at * 2 + 8192 + c:2], f, 44100) for f in (300.04, 2000, 1002.3)] for c in (0, 1)]
        if full is None: full = got
        ok = min(map(min, full)) > 2000 and all(abs(g - f * w) < (f * 0.04 if w else 80)
                                                for x, y in zip(got, full) for g, f, w in zip(x, y, want))
        log.append('%s output, %s: %s' % ('ok  ' if ok else 'FAIL', what, '; '.join(
            '%s: FM %.0f, CD %.0f, PCM %.0f' % (side, *x) for side, x in zip(('left', 'right'), got))))
        good = good and ok
    return good

def run(a, work, name, result):
    args, bits, big, channels, rate, wss, board = TESTS[name]
    d = os.path.join(work, name)
    os.mkdir(d)
    shutil.copy(os.path.join(work, 'pc98snd.exe'), d)
    log, good, conf, raw = [], True, os.path.join(d, 'test.conf'), os.path.join(d, 'sound.raw')
    sb, cd = 'sbtype=none', ''
    if name in ('mix', 'vol'):
        args += ' %d' % ap.audio_cd(d)
        cd = 'imgmount d "%s" -t cdrom\n' % os.path.join(d, 'cd.cue')
    if name.startswith('sb'):
        sb = 'sbtype=sb16\nsbbase=220\nirq=%s\ndma=%s\nhdma=%s\nrecording source=1khz tone' % ((args.split()[1],) + (args.split()[2],) * 2)
    ctl = ap.Control() if name == 'state' else None
    with open(conf, 'w') as f:
        f.write('[dosbox]\nmachine=pc98\nmemsize=8\ncaptures=%s\n%s[cpu]\ncore=%s\ncycles=fixed 40000\n[mixer]\nrate=44100\n'
                '[midi]\nmpu401=none\nmididevice=none\n[sblaster]\n%s\n'
                '[pc98]\npc-98 fm board=%s\nrecording source=1khz tone\n%s[autoexec]\n%smount c "%s"\nc:\n%spc98snd %s\nexit\n' %
                (d, 'mcp_server=%d\ndebugger headless=true\n' % ctl.port if ctl else '', a.core, sb, board,
                 '' if wss is None else '[wss]\nwss=true\nrecording source=1khz tone\n' + wss, cd, d, 'dx-capture /A ' if name == 'vol' else '', args))
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='disk', SDL_DISKAUDIOFILE=raw, SDL_DISKAUDIODELAY='22')
    with open(os.path.join(d, 'dosbox.txt'), 'wb') as o:
        proc = subprocess.Popen([a.dosbox, '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch', '-time-limit', '60'],
                                cwd=d, env=env, stdout=o, stderr=o)
        t = threading.Thread(target=state, args=(ctl, d, log), daemon=True) if ctl else None
        if t: t.start()
        try:
            proc.wait(a.timeout)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            log.append('DOSBox-X did not finish')
    text = find(d, 'pc98snd.log')
    text = open(text, errors='replace').read().rstrip() if text else '(no log)'
    if not text.endswith('PASSED') or log: good = False
    log.insert(0, text)
    if name == 'mix': good = mixes(d, log) and good
    elif name == 'vol': good = volumes(d, log) and good
    elif bits:
        rec = find(d, 'rec.raw')
        if rec:
            with open(rec, 'rb') as f: s = samples(f.read(), bits, big, signed=big)
            full = 8192 if wss is not None else 16384           # the CS4231 has a tone of half the level
            for c in range(channels):
                level, rest = ap.fit(s[c::channels], rate)
                ok = abs(level - full) < full / 50 and rest < (160 if bits == 8 else 33)
                log.append('%s channel %d of %d: 1 kHz tone %.0f, the rest %.0f' % ('ok  ' if ok else 'FAIL', c + 1, channels, level, rest))
                good = good and ok
        else: good = False
    if name[:2] in ('ws', 'id', 'sb'):
        want = 32768 / (bits // 8 * channels) / rate * 4
        seconds, level, start = playback(raw)
        ok = abs(seconds - want) < 0.35 and start > want / 4 - 0.15       # silent during the recording
        log.append('%s played: %.1f s of the tone, level %.0f, from %.1f s (%.1f s expected, after a recording of %.1f s)' %
                   ('ok  ' if ok else 'FAIL', seconds, level, start, want, want / 4))
        good = good and ok
    want = 'A460h 7' if name == 'id' else 'A460h 4' if name.startswith('wss') else ''
    if want not in text:
        log.append('FAIL ID at A460h')
        good = False
    result[name] = (good, log)

def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[1])
    p.add_argument('--dosbox', default=os.path.join(ap.ROOT, 'src', 'dosbox-x'))
    p.add_argument('--exe')
    p.add_argument('--core', default='auto')
    p.add_argument('--only', nargs='*', choices=list(TESTS), default=list(TESTS))
    p.add_argument('--jobs', type=int, default=6)
    p.add_argument('--timeout', type=int, default=70)
    p.add_argument('--keep', action='store_true')
    a = p.parse_args()
    ap.HERE = HERE      # build() copies the source from there
    work = tempfile.mkdtemp(prefix='pc98sound.')
    result = {}
    try:
        if a.exe: shutil.copy(a.exe, os.path.join(work, 'pc98snd.exe'))
        else: ap.build(work, 'pc98snd.c', 'pc98snd.exe')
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
