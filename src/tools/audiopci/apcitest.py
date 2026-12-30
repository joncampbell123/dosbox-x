#!/usr/bin/env python3
"""apcitest.py [--dosbox PATH] [--exe APTEST.EXE] [--type TYPE] [--record 8|16] [--mixer] [--loop]
            [--driver DIR] [--savestate] [--keep]

Ensoniq AudioPCI test: runs aptest.c in DOSBox-X with [audiopci] type=es1370 (or es1371, es1373) and the
integration device on. The program finds the card through the PCI BIOS, checks the power-on registers, plays a 16 bit
stereo buffer on DAC2 at 22050 Hz with interrupts, records on the ADC, and captures the playback to a WAV
file. Passes if the program logs PASSED and the WAV has about 1001 Hz on the left and 495 Hz on the right.

With --driver, runs Ensoniq's DOS driver (APINIT.COM 2.37 with AUDIOPCI.BIN, from a copy of DIR) under
DOSBox-X's EMM386 instead, then sbtest.c, which uses the Sound Blaster the driver emulates through the
legacy event capture (NMI): DSP reset and version, AdLib timer detection, an 8 bit DMA playback that
must end with IRQ 5, auto-init DMA, and the MPU-401 reset and UART mode. Passes if SBTEST.LOG ends with PASSED and the WAV has a 440 Hz tone for about 2 s.

--dosbox  the DOSBox-X binary (default: src/dosbox-x of this tree)
--exe     a built APTEST.EXE; without it aptest.c is built with Open Watcom's wcl (WATCOM set, wcl on
          PATH, or Open Watcom in ~/src/open-watcom-v2/rel)
--driver  directory with APINIT.COM, APLOAD.EXE, AUDIOPCI.BIN, SNDSCAPE.INI and DEFAULT.ECW (the Ensoniq
          AudioPCI DOS drivers, not part of DOSBox-X); it is copied and SNDSCAPE.INI is changed to use the
          copy
--type    the [audiopci] type: es1370 (default), es1371 or es1373 (the plain test; Ensoniq's DOS driver of
          --driver is for the ES1370)
--record  record the 1 kHz tone of "recording source", in 8 bit mono or 16 bit stereo, instead of silence
--mixer   the volumes, mutes, switches and the reset of the AK4531 mixer (ES1370 only), for playback and recording
--loop    record what the card plays itself: DAC1 and DAC2 through the mixer of the ES1370, or the stereo and mono
          mix of the ES1371 and ES1373, together with the recording source
--savestate  save a state 1 s into the playback (through the debugger's control channel, mcp_server),
          let it run 1 s more, then load the state and run on: the program must still pass, with the
          interrupts after the load coming at the restored rates. Needs a DOSBox-X built with the debugger.
--keep    keep the work directory and print its path (it is deleted otherwise)

Exit status 0 if the test passes."""
import argparse, glob, math, os, shutil, socket, struct, subprocess, sys, tempfile, threading, time, wave, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..', '..'))

def build(work, src='aptest.c', exe='aptest.exe', cpu386=True):
    env = dict(os.environ)
    if 'WATCOM' not in env:
        guess = os.path.expanduser('~/src/open-watcom-v2/rel')
        if os.path.isdir(guess): env['WATCOM'] = guess
    if 'WATCOM' in env:
        w = env['WATCOM']
        env['PATH'] = os.path.join(w, 'binl64') + os.pathsep + os.path.join(w, 'binl') + os.pathsep + env['PATH']
        env.setdefault('INCLUDE', os.path.join(w, 'h'))
    if shutil.which('wcl', path=env['PATH']) is None:
        sys.exit('wcl (Open Watcom) not found: set WATCOM or pass --exe')
    shutil.copy(os.path.join(HERE, src), work)
    # Open Watcom does not accept paths with spaces: build in the work directory with relative names
    r = subprocess.run(['wcl', '-q', '-bt=dos', '-ml'] + (['-3'] if cpu386 else []) + [src, '-fe=' + exe],
                       cwd=work, env=env, capture_output=True, text=True)
    if r.returncode != 0 or not os.path.exists(os.path.join(work, exe)):
        sys.exit('build failed:\n' + r.stdout + r.stderr)

# aptest.c, steps[]: the levels in dB of DAC2 (left, right) and DAC1 (left, right), None is silent
_ = None
MIXER_STEPS = (
    ('both 0 dB', 0, 0, 0, 0), ('DAC2 only', 0, 0, _, _), ('DAC1 left, DAC2 right', _, 0, 0, _),
    ('master -6, -20 dB', -6, -20, -6, -20), ('master 0, -62 dB', 0, -62, 0, -62), ('DAC2 +6, +12 dB', 6, 12, 0, 0),
    ('DAC2 -10, -50 dB, DAC1 -20, 0 dB', -10, -50, -20, 0), ('master left muted', _, 0, _, 0),
    ('DAC2 right, DAC1 left muted', 0, _, _, 0), ('powered down', _, _, _, _), ('powered up', 0, 0, 0, 0),
    ('reset', _, _, _, _), ('after the reset', _, _, _, _), ('DAC2 only, set up again', 0, 0, _, _))

def check_mixer(left, right, rate):
    step, ok, ref = rate * 4 * 65536 / 1193182, True, None      # STEP_TICKS
    n = 2048 * rate // 22050                                    # whole periods of all three tones
    if len(left) < step * (len(MIXER_STEPS) - 0.3):
        print('FAIL the WAV capture is too short')
        return False
    def level(samples, cycles, full):
        w = 2 * math.pi * cycles / n
        return math.hypot(sum(x * math.sin(w * i) for i, x in enumerate(samples)),
                          sum(x * math.cos(w * i) for i, x in enumerate(samples))) * 2 / n / full
    for i, (what, *want) in enumerate(MIXER_STEPS):
        a = int(step * (i + 0.35))
        got = [level(s[a:a + n], cycles, full) for s, cycles, full in
               ((left, 93, 6000), (right, 46, 6000), (left, 201, 6000), (right, 201, 6000))]
        if ref is None:         # the mixer of DOSBox-X interpolates, higher tones are a little quieter
            good = all(0.94 < g < 1.02 for g in got)
            ref = got if good else [1.0] * 4
        else:
            good = all(g < 0.0002 if w is None else abs(g / r - 10 ** (w / 20)) < 0.0002 + 0.01 * 10 ** (w / 20)
                       for g, r, w in zip(got, ref, want))
        ok = ok and good
        print('%s playback, %s: DAC2 %s, DAC1 %s' % ('ok  ' if good else 'FAIL', what, *(' / '.join(
            'silent' if g < 0.0002 else '%.1f dB' % (20 * math.log10(g)) for g in got[k:k + 2]) for k in (0, 2))))
    return ok

def audio_cd(work):
    """cd.cue in work: an audio track of 40 s, 2000 Hz with an amplitude of 8000 on the left and 4000 on the right. Returns
    a sector in it. Needs genisoimage for the data track."""
    import array
    src, data = os.path.join(work, 'cdfiles'), os.path.join(work, 'data.bin')
    os.mkdir(src)
    with open(os.path.join(src, 'A.TXT'), 'w') as f: f.write('A')
    subprocess.run(['genisoimage', '-quiet', '-V', 'TONE', '-o', data, src], check=True)
    a = array.array('h')
    for i in range(441):        # 20 periods
        v = math.sin(2 * math.pi * 2000 * i / 44100)
        a.extend((round(8000 * v), round(4000 * v)))
    if sys.byteorder != 'little': a.byteswap()
    with open(os.path.join(work, 'audio.bin'), 'wb') as f: f.write(a.tobytes() * 4000)
    with open(os.path.join(work, 'cd.cue'), 'w') as f:
        f.write('FILE "data.bin" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n'
                'FILE "audio.bin" BINARY\n  TRACK 02 AUDIO\n    INDEX 01 00:00:00\n')
    return os.path.getsize(data) // 2048 + 10

def amplitude(samples, freq, rate):
    """of the sine wave of about this frequency (0.5 %), other sounds do not matter"""
    n, best = len(samples), 0.0
    w = [s * (0.5 - 0.5 * math.cos(2 * math.pi * i / n)) for i, s in enumerate(samples)]
    for k in range(-2, 3):
        step = 2 * math.pi * freq * (1 + k * 0.0025) / rate
        best = max(best, math.hypot(sum(x * math.cos(step * i) for i, x in enumerate(w)),
                                    sum(x * math.sin(step * i) for i, x in enumerate(w))) * 4 / n)
    return best

def limit_memory():
    try:
        import resource
        resource.setrlimit(resource.RLIMIT_AS, (4000000 * 1024, 4000000 * 1024))
    except (ImportError, ValueError, OSError):
        pass

def tone(samples, rate, seconds=None):
    """frequency from the zero crossings of the loud part of a channel (or of the given number of seconds
    from its start)"""
    loud = [i for i, s in enumerate(samples) if abs(s) > 4000]
    if len(loud) < rate // 2: return 0.0
    seg = samples[loud[0]:loud[-1]] if seconds is None else samples[loud[0]:loud[0] + int(seconds * rate)]
    zc = sum(1 for a, b in zip(seg, seg[1:]) if (a < 0) != (b < 0))
    return zc / 2.0 / (len(seg) / rate)

def fit(samples, rate, freq=1000.0):
    """(amplitude of the sine wave of freq, effective value of everything else) in the samples"""
    n = int(int(len(samples) * freq / rate) * rate / freq)          # whole periods
    if n < rate / 20: return 0.0, 0.0
    w = 2 * math.pi * freq / rate
    mean = sum(samples[:n]) / n
    s = sum((x - mean) * math.sin(w * i) for i, x in enumerate(samples[:n])) * 2 / n
    c = sum((x - mean) * math.cos(w * i) for i, x in enumerate(samples[:n])) * 2 / n
    rest = sum((x - s * math.sin(w * i) - c * math.cos(w * i)) ** 2 for i, x in enumerate(samples[:n])) / n
    return math.hypot(s, c), rest ** 0.5

class Control:
    """the debugger control channel: DOSBox-X connects to us; requests are "REQ <id> BREAK|EXEC <command>",
    answers "BEGIN <id> OK|ERR", lines, then "END <id>"."""
    def __init__(self):
        self.srv = socket.socket()
        self.srv.bind(('127.0.0.1', 0))
        self.srv.listen(1)
        self.port = self.srv.getsockname()[1]
        self.conn, self.buf, self.n = None, b'', 0

    def accept(self, timeout):
        self.srv.settimeout(timeout)
        self.conn, _ = self.srv.accept()
        self.conn.settimeout(30)

    def req(self, what):
        self.n += 1
        self.conn.sendall(('REQ %d %s\n' % (self.n, what)).encode())
        lines = []
        while True:
            while b'\n' not in self.buf:
                d = self.conn.recv(4096)
                if not d: raise IOError('control connection closed')
                self.buf += d
            l, self.buf = self.buf.split(b'\n', 1)
            l = l.decode(errors='replace').rstrip('\r')
            if l == 'END %d' % self.n: break
            if not l.startswith('BEGIN ') and not l.startswith('EVENT'): lines.append(l)
            elif l.startswith('BEGIN %d ' % self.n): ok = l.endswith(' OK')
        return ok, lines

def savestate_test(ctl, cap, work, result):
    """save 1 s into the playback (the WAV capture starts with it), run 1 s, load, run on"""
    try:
        ctl.accept(60)
        t0 = time.time()
        while not glob.glob(os.path.join(cap, '*.wav')):
            if time.time() - t0 > 60: raise IOError('playback did not start')
            time.sleep(0.05)
        time.sleep(1.0)
        sav = os.path.join(work, 'mid.sav')
        steps = [('BREAK', 0), ('EXEC SAVESTATE ' + sav, 0), ('EXEC RUN', 1.0),
                 ('BREAK', 0), ('EXEC LOADSTATE ' + sav, 0), ('EXEC RUN', 0)]
        for what, wait in steps:
            ok, lines = ctl.req(what)
            result.append('%s: %s %s' % (what.replace(work + os.sep, ''), 'OK' if ok else 'ERR', ' / '.join(lines)))
            if not ok: raise IOError(what + ' failed')
            if what == 'BREAK': time.sleep(0.2)
            time.sleep(wait)
        # the card as saved: version, present, PCI command, BAR0, line, control
        with zipfile.ZipFile(sav) as z:
            b = z.read('AudioPCI')
        v, present, cmd, bar0, line, ctrl = struct.unpack_from('<BBHIBI', b)
        result.append('saved state: version %d, PCI command %04xh, BAR0 %08xh, control %08xh' % (v, cmd, bar0, ctrl))
        result.append('ok' if present and (ctrl & 0x30) == 0x30 else 'not saved during the playback')
    except Exception as e:
        result.append('error: %s' % e)

def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[1])
    ap.add_argument('--dosbox', default=os.path.join(ROOT, 'src', 'dosbox-x'))
    ap.add_argument('--exe')
    ap.add_argument('--driver')
    ap.add_argument('--type', default='es1370', choices=['es1370', 'es1371', 'es1373'])
    ap.add_argument('--record', type=int, choices=[8, 16])
    ap.add_argument('--mixer', action='store_true')
    ap.add_argument('--loop', action='store_true')
    ap.add_argument('--savestate', action='store_true')
    ap.add_argument('--keep', action='store_true')
    args = ap.parse_args()
    if args.savestate and args.driver: sys.exit('--savestate is for the plain test, not --driver')
    if args.mixer and (args.type != 'es1370' or args.driver or args.record or args.savestate):
        sys.exit('--mixer is a test of its own, for the ES1370')
    if args.loop and (args.mixer or args.driver or args.record or args.savestate):
        sys.exit('--loop is a test of its own')
    if not os.path.exists(args.dosbox):
        sys.exit('no DOSBox-X binary at %s (--dosbox)' % args.dosbox)
    if args.driver:
        for f in ('APINIT.COM', 'APLOAD.EXE', 'AUDIOPCI.BIN', 'SNDSCAPE.INI', 'DEFAULT.ECW'):
            if not os.path.exists(os.path.join(args.driver, f)):
                sys.exit('%s not found in %s (--driver)' % (f, args.driver))

    work = tempfile.mkdtemp(prefix='apcitest.')
    try:
        if args.driver:
            build(work, 'sbtest.c', 'sbtest.exe', False)
            drv = os.path.join(work, 'ES1370')
            shutil.copytree(args.driver, drv)
            ini = os.path.join(drv, 'SNDSCAPE.INI')
            lines = open(ini, newline='').read().splitlines(keepends=True)
            with open(ini, 'w', newline='') as f:
                for l in lines:
                    if l.lower().startswith('synthfile='): l = 'SynthFile=C:\\ES1370\\DEFAULT.ECW\r\n'
                    f.write(l)
            dos = '[dos]\nems=emm386\nemm386 startup active=true\n[sblaster]\nsbtype=none\noplmode=none\n'
            run = ('SET SNDSCAPE=C:\\ES1370\nSET BLASTER=A220 I5 D1 T2\nC:\\ES1370\\APINIT.COM > APINIT.TXT\n'
                   'sbtest\n')
        else:
            if args.exe: shutil.copy(args.exe, os.path.join(work, 'aptest.exe'))
            else: build(work)
            dos = ''
            run = 'aptest%s\n' % (' mixer' if args.mixer else ' loop' if args.loop else {None: '', 8: ' tone', 16: ' tone16'}[args.record])
        cap = os.path.join(work, 'capture')
        os.mkdir(cap)
        conf = os.path.join(work, 'test.conf')
        ctl, ss_result, ss_thread, extra = None, [], None, ''
        if args.savestate:
            ctl = Control()
            extra = 'mcp_server=%d\ndebugger headless=true\n' % ctl.port
            ss_thread = threading.Thread(target=savestate_test, args=(ctl, cap, work, ss_result), daemon=True)
            ss_thread.start()
        with open(conf, 'w') as f:
            f.write('[log]\nlogfile=%s\n[dosbox]\nmachine=svga_s3\nmemsize=16\nenable pci bus=true\n'
                    '%scaptures=%s\n[cpu]\ncycles=%s\nintegration device=true\n[mixer]\nrate=44100\n%s'
                    '[audiopci]\ntype=%s\nrecording source=%s\n[autoexec]\nmount c "%s"\nc:\n%sexit\n'
                    % (os.path.join(work, 'dosbox.log'), extra, cap,
                       'fixed 200000' if args.loop else 'max', dos, args.type,
                       '1khz tone' if args.record or args.mixer or args.loop else 'silence', work, run))
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        with open(os.path.join(work, 'dosbox.out'), 'w') as out:
            subprocess.run([args.dosbox, '-nopromptquit', '-nopromptfolder', '-fastlaunch', '-time-limit', '100' if args.loop else '60',
                            '-conf', conf], env=env, stdout=out, stderr=subprocess.STDOUT, timeout=120,
                           preexec_fn=limit_memory if os.name == 'posix' else None)

        if ss_thread is not None:
            ss_thread.join(5)
            print('Save state:')
            print(''.join('  ' + l + '\n' for l in ss_result) or '  (nothing done)')
        if args.driver:
            t = os.path.join(work, 'APINIT.TXT')
            print('APINIT:')
            print(''.join('  ' + l + '\n' for l in (open(t, errors='replace').read() if os.path.exists(t) else
                  '(no output)').splitlines() if l.strip()))
        name = 'SBTEST.LOG' if args.driver else 'APTEST.LOG'
        logf = os.path.join(work, name)
        log = open(logf, errors='replace').read() if os.path.exists(logf) else ''
        print('DOS side (%s):' % name)
        print(''.join('  ' + l + '\n' for l in log.splitlines()) or '  (no log)')
        ok = log.rstrip().endswith('PASSED')
        if args.savestate and (not ss_result or ss_result[-1] != 'ok'): ok = False

        wavs = glob.glob(os.path.join(cap, '*.wav'))
        if args.loop: pass      # the program checks the recording, there is no capture
        elif not wavs:
            print('no WAV capture')
            ok = False
        else:
            w = wave.open(wavs[0])
            rate, n = w.getframerate(), w.getnframes()
            data = w.readframes(n)
            import array
            a = array.array('h', data)
            if sys.byteorder != 'little': a.byteswap()
            left, right = a[0::2], a[1::2]
            # with --driver: the first 1.5 s, as DAC2 keeps its last sample after the transfer (P2_DAC_SEN)
            secs = 1.5 if args.driver else None
            if args.mixer:
                ok = check_mixer(left, right, rate) and ok
                left = right = ()
            fl, fr = tone(left, rate, secs), tone(right, rate, secs)
            if not args.mixer: print('WAV capture: %d frames at %d Hz, left %.1f Hz, right %.1f Hz' % (n, rate, fl, fr))
            if args.driver:
                # 25 samples a cycle at the rate the driver gives DAC2 (11025 Hz for 10989 Hz): 441 Hz
                loud = sum(1 for s in left if abs(s) > 4000) / float(rate)
                print('  tone for about %.2f s' % loud)
                if abs(fl - 441.0) > 8 or abs(fr - 441.0) > 8 or loud < 1.5: ok = False
            elif not args.mixer and (abs(fl - 1001.3) > 15 or abs(fr - 495.3) > 10): ok = False
        print('PASSED' if ok else 'FAILED')
        if not ok and not args.keep:
            out = open(os.path.join(work, 'dosbox.log'), errors='replace').read() if \
                os.path.exists(os.path.join(work, 'dosbox.log')) else ''
            print('DOSBox-X log, AudioPCI lines:')
            for l in out.splitlines():
                if 'AudioPCI' in l or 'PCI' in l: print('  ' + l)
        return 0 if ok else 1
    finally:
        if args.keep: print('work directory: %s' % work)
        else: shutil.rmtree(work, ignore_errors=True)

if __name__ == '__main__':
    sys.exit(main())
