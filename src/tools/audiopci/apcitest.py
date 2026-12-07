#!/usr/bin/env python3
"""apcitest.py [--dosbox PATH] [--exe APTEST.EXE] [--keep]

Ensoniq AudioPCI (ES1370) test: runs aptest.c in DOSBox-X with [audiopci] type=es1370 and the integration
device on. The program finds the card through the PCI BIOS, checks the power-on registers, plays a 16 bit
stereo buffer on DAC2 at 22050 Hz with interrupts, records on the ADC, and captures the playback to a WAV
file. Passes if the program logs PASSED and the WAV has about 1001 Hz on the left and 495 Hz on the right.

--dosbox  the DOSBox-X binary (default: src/dosbox-x of this tree)
--exe     a built APTEST.EXE; without it aptest.c is built with Open Watcom's wcl (WATCOM set, wcl on
          PATH, or Open Watcom in ~/src/open-watcom-v2/rel)
--keep    keep the work directory and print its path (it is deleted otherwise)

Exit status 0 if the test passes."""
import argparse, glob, os, shutil, subprocess, sys, tempfile, wave

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..', '..'))

def build(work):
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
    shutil.copy(os.path.join(HERE, 'aptest.c'), work)
    # Open Watcom does not accept paths with spaces: build in the work directory with relative names
    r = subprocess.run(['wcl', '-q', '-bt=dos', '-ml', '-3', 'aptest.c', '-fe=aptest.exe'], cwd=work, env=env,
                       capture_output=True, text=True)
    if r.returncode != 0 or not os.path.exists(os.path.join(work, 'aptest.exe')):
        sys.exit('build failed:\n' + r.stdout + r.stderr)

def limit_memory():
    try:
        import resource
        resource.setrlimit(resource.RLIMIT_AS, (4000000 * 1024, 4000000 * 1024))
    except (ImportError, ValueError, OSError):
        pass

def tone(samples, rate):
    """frequency from the zero crossings of the loud part of a channel"""
    loud = [i for i, s in enumerate(samples) if abs(s) > 4000]
    if len(loud) < rate // 2: return 0.0
    seg = samples[loud[0]:loud[-1]]
    zc = sum(1 for a, b in zip(seg, seg[1:]) if (a < 0) != (b < 0))
    return zc / 2.0 / (len(seg) / rate)

def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[1])
    ap.add_argument('--dosbox', default=os.path.join(ROOT, 'src', 'dosbox-x'))
    ap.add_argument('--exe')
    ap.add_argument('--keep', action='store_true')
    args = ap.parse_args()
    if not os.path.exists(args.dosbox):
        sys.exit('no DOSBox-X binary at %s (--dosbox)' % args.dosbox)

    work = tempfile.mkdtemp(prefix='apcitest.')
    try:
        if args.exe: shutil.copy(args.exe, os.path.join(work, 'aptest.exe'))
        else: build(work)
        cap = os.path.join(work, 'capture')
        os.mkdir(cap)
        conf = os.path.join(work, 'test.conf')
        with open(conf, 'w') as f:
            f.write('[log]\nlogfile=%s\n[dosbox]\nmachine=svga_s3\nmemsize=16\nenable pci bus=true\n'
                    'captures=%s\n[cpu]\ncycles=max\nintegration device=true\n[mixer]\nrate=44100\n'
                    '[audiopci]\ntype=es1370\n[autoexec]\nmount c "%s"\nc:\naptest\nexit\n'
                    % (os.path.join(work, 'dosbox.log'), cap, work))
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        with open(os.path.join(work, 'dosbox.out'), 'w') as out:
            subprocess.run([args.dosbox, '-nopromptquit', '-nopromptfolder', '-fastlaunch', '-time-limit', '60',
                            '-conf', conf], env=env, stdout=out, stderr=subprocess.STDOUT, timeout=120,
                           preexec_fn=limit_memory if os.name == 'posix' else None)

        logf = os.path.join(work, 'APTEST.LOG')
        log = open(logf, errors='replace').read() if os.path.exists(logf) else ''
        print('DOS side (APTEST.LOG):')
        print(''.join('  ' + l + '\n' for l in log.splitlines()) or '  (no log)')
        ok = log.rstrip().endswith('PASSED')

        wavs = glob.glob(os.path.join(cap, '*.wav'))
        if not wavs:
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
            fl, fr = tone(left, rate), tone(right, rate)
            print('WAV capture: %d frames at %d Hz, left %.1f Hz, right %.1f Hz' % (n, rate, fl, fr))
            if abs(fl - 1001.3) > 15 or abs(fr - 495.3) > 10: ok = False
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
