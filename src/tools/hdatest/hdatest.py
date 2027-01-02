#!/usr/bin/env python3
"""hdatest.py [--dosbox PATH] [--exe HDATEST.EXE] [--core CORE] [--savestate] [--keep]

Runs hdatest.c in DOSBox-X with [hdaudio] type=ich6. Passes if the program logs PASSED and the captured playback has about
991 Hz on the left and 495 Hz on the right. The helpers are those of ../audiopci/apcitest.py.

--dosbox     the DOSBox-X binary (default: src/dosbox-x of this tree)
--exe        a built HDATEST.EXE; without it hdatest.c is built with Open Watcom
--core       the CPU core (default: auto)
--savestate  save a state during the playback, run on, then load it: the program must still pass, except for the number of
             interrupts, which the time counted twice changes in the log but not in the guest. Needs the debugger.
--keep       keep the work directory and print its path (it is deleted otherwise)

Exit status 0 if the test passes."""
import argparse, glob, os, shutil, struct, subprocess, sys, tempfile, threading, time, wave

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True  # no __pycache__ in the source tree
sys.path.insert(0, os.path.join(HERE, '..', 'audiopci'))
import apcitest as ap

def build(work):
    """like ap.build(), for 32-bit code with the DOS extender in the program"""
    env = dict(os.environ)
    w = env.setdefault('WATCOM', os.path.expanduser('~/src/open-watcom-v2/rel'))
    env['PATH'] = os.pathsep.join([os.path.join(w, 'binl64'), os.path.join(w, 'binl'), os.path.join(w, 'binw'), env['PATH']])
    env.setdefault('INCLUDE', os.path.join(w, 'h'))
    if shutil.which('wcl386', path=env['PATH']) is None:
        sys.exit('wcl386 (Open Watcom) not found: set WATCOM or pass --exe')
    shutil.copy(os.path.join(HERE, 'hdatest.c'), work)
    r = subprocess.run(['wcl386', '-q', '-bt=dos', '-l=causeway', 'hdatest.c', '-fe=hdatest.exe'], cwd=work, env=env, capture_output=True, text=True)
    if r.returncode != 0 or not os.path.exists(os.path.join(work, 'hdatest.exe')):
        sys.exit('build failed:\n' + r.stdout + r.stderr)

def savestate(ctl, cap, work, result):
    try:
        ctl.accept(60)
        t0 = time.time()
        while not glob.glob(os.path.join(cap, '*.wav')):
            if time.time() - t0 > 60: raise IOError('playback did not start')
            time.sleep(0.05)
        time.sleep(0.7)
        sav = os.path.join(work, 'mid.sav')
        for what, wait in (('BREAK', 0.2), ('EXEC SAVESTATE ' + sav, 0), ('EXEC RUN', 0.7),
                           ('BREAK', 0.2), ('EXEC LOADSTATE ' + sav, 0), ('EXEC RUN', 0)):
            ok, lines = ctl.req(what)
            if not ok: raise IOError(what + ' failed: ' + ' / '.join(lines))
            time.sleep(wait)
        result.append('ok')
    except Exception as e:
        result.append('error: %s' % e)

def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[1])
    p.add_argument('--dosbox', default=os.path.join(ap.ROOT, 'src', 'dosbox-x'))
    p.add_argument('--exe')
    p.add_argument('--core', default='auto')
    p.add_argument('--savestate', action='store_true')
    p.add_argument('--keep', action='store_true')
    a = p.parse_args()
    work = tempfile.mkdtemp(prefix='hdatest.')
    good = False
    try:
        if a.exe: shutil.copy(a.exe, os.path.join(work, 'hdatest.exe'))
        else: build(work)
        cap = os.path.join(work, 'capture')
        os.mkdir(cap)
        extra, result, th = '', [], None
        if a.savestate:
            ctl = ap.Control()
            extra = 'mcp_server=%d\ndebugger headless=true\n' % ctl.port
            th = threading.Thread(target=savestate, args=(ctl, cap, work, result), daemon=True)
            th.start()
        conf = os.path.join(work, 'test.conf')
        with open(conf, 'w') as f:
            f.write('[dosbox]\nmachine=svga_s3\nmemsize=16\nenable pci bus=true\ncaptures=%s\n%s'
                    '[cpu]\ncore=%s\ncputype=pentium\ncycles=50000\nintegration device=true\n'
                    '[hdaudio]\ntype=ich6\nrecording source=1khz tone\n[sblaster]\nsbtype=none\noplmode=none\n'
                    '[midi]\nmpu401=none\nmididevice=none\n[mixer]\nrate=44100\n'
                    '[autoexec]\nmount c "%s"\nc:\nhdatest\nexit\n' % (cap, extra, a.core, work))
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        with open(os.path.join(work, 'dosbox.txt'), 'wb') as o:
            r = subprocess.run([a.dosbox, '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch'], cwd=work, env=env, stdout=o, stderr=o, timeout=90)
        logs = glob.glob(os.path.join(work, '[Hh][Dd][Aa][Tt][Ee][Ss][Tt].[Ll][Oo][Gg]'))
        log = open(logs[0], errors='replace').read() if logs else '(no log, exit status %d)' % r.returncode
        print(log)
        good = log.rstrip().endswith('PASSED')
        wavs = glob.glob(os.path.join(cap, '*.wav'))
        if not wavs:
            print('no WAV captured')
            good = False
        else:
            with wave.open(sorted(wavs)[0]) as w:
                rate, data = w.getframerate(), w.readframes(w.getnframes())
            s = struct.unpack('<%dh' % (len(data) // 2), data)
            l, r2 = ap.tone(s[0::2], rate), ap.tone(s[1::2], rate)
            peak = max(s[0::2])
            print('captured: %.2f s, left %.1f Hz, right %.1f Hz, peak %d' % (len(s) / 2.0 / rate, l, r2, peak))
            if abs(l - 990.5) > 6 or abs(r2 - 495.3) > 5: good = False
        if a.savestate:
            th.join(5)
            print('save state:', result)
            if result != ['ok']: good = False
    except subprocess.TimeoutExpired:
        print('DOSBox-X did not finish')
    finally:
        if a.keep: print('work directory:', work)
        else: shutil.rmtree(work, ignore_errors=True)
    print('PASSED' if good else 'FAILED')
    return 0 if good else 1

if __name__ == '__main__':
    sys.exit(main())
