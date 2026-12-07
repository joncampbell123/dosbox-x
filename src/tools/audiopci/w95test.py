#!/usr/bin/env python3
"""w95test.py --image HDD --package PCI_1370.EXE [--dosbox PATH] [--keep]

Ensoniq AudioPCI (ES1370) test under Windows 95: installs Ensoniq's Windows 95 driver (eapci95.inf,
eapci.vxd, eapci95.drv) in a copy of a Windows 95 hard disk image, boots it twice in DOSBox-X with
[audiopci] type=es1370 and runs apwin.c through WIN.INI run=. A first boot finds the card and installs
the driver without asking (the INF sets NoSetupUI); a later one runs the test (Windows restarts once for
each kind of new hardware it finds, so it is booted until the test has run, at most 6 times). Passes if APWIN.LOG lists
the AudioPCI devices and ends with END, the wave capture has 440 Hz on the left and 880 Hz on the right
for about 2 s, and the MIDI synthesizer capture is not silent.

--image    a Windows 95 hard disk image (MBR, FAT partition), which is copied and not changed; it must
           boot to the desktop without questions other than the logon dialog (answered with Enter)
--package  the driver package pci_1370.exe (Vogons driver library, an InstallShield package that 7z
           extracts)
--dosbox   the DOSBox-X binary (default: src/dosbox-x of this tree)
--keep     keep the work directory and print its path (it is deleted otherwise)

The guest's screen is not shown unless SDL_VIDEODRIVER is set (for example to x11 with DISPLAY).

Needs 7z, msexpand (mscompress), mtools and Open Watcom (WATCOM set, wcl386 on PATH, or Open Watcom in
~/src/open-watcom-v2/rel). Takes 5 minutes for each boot (10 to 30 minutes).

Exit status 0 if the test passes."""
import argparse, array, glob, os, shutil, struct, subprocess, sys, tempfile, wave

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..', '..'))

# files the INF copies, as they are in the package (SZDD compressed with a _ at the end, or not)
FILES = {'eapci.vx_': 'eapci.vxd', 'eapci95.dr_': 'eapci95.drv', 'ensmix32.ex_': 'ensmix32.exe',
         'starter.ex_': 'starter.exe', 'mixres32.dl_': 'mixres32.dll', 'eapci95.hl_': 'eapci95.hlp',
         'eapci_ss.in_': 'eapci_ss.ini', 'eapci95.inf': 'eapci95.inf', 'eapci2m.ecw': 'eapci2m.ecw',
         'eapci4m.ecw': 'eapci4m.ecw'}

def run(cmd, **kw):
    r = subprocess.run(cmd, capture_output=True, **kw)
    if r.returncode != 0:
        sys.exit('%s failed:\n%s%s' % (cmd[0], r.stdout.decode(errors='replace'), r.stderr.decode(errors='replace')))
    return r.stdout

def build(work):
    env = dict(os.environ)
    if 'WATCOM' not in env:
        guess = os.path.expanduser('~/src/open-watcom-v2/rel')
        if os.path.isdir(guess): env['WATCOM'] = guess
    if 'WATCOM' in env:
        w = env['WATCOM']
        env['PATH'] = os.path.join(w, 'binl64') + os.pathsep + os.path.join(w, 'binl') + os.pathsep + env['PATH']
        env.setdefault('INCLUDE', os.path.join(w, 'h') + os.pathsep + os.path.join(w, 'h', 'nt'))
    if shutil.which('wcl386', path=env['PATH']) is None:
        sys.exit('wcl386 (Open Watcom) not found: set WATCOM')
    shutil.copy(os.path.join(HERE, 'apwin.c'), work)
    # Open Watcom does not accept paths with spaces: build in the work directory with relative names
    run(['wcl386', '-q', '-bt=nt', '-l=nt_win', 'apwin.c', 'winmm.lib', '-fe=apwin.exe'], cwd=work, env=env)

def partition_offset(image):
    """byte offset of the first partition of an MBR disk image"""
    with open(image, 'rb') as f:
        mbr = f.read(512)
    if mbr[510:512] != b'\x55\xaa': sys.exit('%s: no MBR' % image)
    lba = struct.unpack_from('<I', mbr, 446 + 8)[0]
    return lba * 512

def limit_memory():
    try:
        import resource
        resource.setrlimit(resource.RLIMIT_AS, (4000000 * 1024, 4000000 * 1024))
    except (ImportError, ValueError, OSError):
        pass

def tone(samples, rate, seconds):
    """frequency from the zero crossings of the given number of seconds from the start of the loud part"""
    loud = [i for i, s in enumerate(samples) if abs(s) > 4000]
    if len(loud) < rate // 2: return 0.0
    seg = samples[loud[0]:loud[0] + int(seconds * rate)]
    zc = sum(1 for a, b in zip(seg, seg[1:]) if (a < 0) != (b < 0))
    return zc / 2.0 / (len(seg) / rate)

def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[1])
    ap.add_argument('--image', required=True)
    ap.add_argument('--package', required=True)
    ap.add_argument('--dosbox', default=os.path.join(ROOT, 'src', 'dosbox-x'))
    ap.add_argument('--keep', action='store_true')
    args = ap.parse_args()
    for f, what in ((args.dosbox, '--dosbox'), (args.image, '--image'), (args.package, '--package')):
        if not os.path.exists(f): sys.exit('%s not found (%s)' % (f, what))
    for tool in ('7z', 'msexpand', 'mcopy', 'mtype', 'mmd', 'mdir'):
        if shutil.which(tool) is None: sys.exit('%s not found' % tool)

    work = tempfile.mkdtemp(prefix='w95test.')
    try:
        build(work)
        # the driver files, expanded
        pkg = os.path.join(work, 'package')
        run(['7z', 'x', '-o' + pkg, args.package])
        drv = os.path.join(work, 'EAPCI')
        os.mkdir(drv)
        found = {f.lower(): os.path.join(pkg, f) for f in os.listdir(pkg)}
        for src, dst in FILES.items():
            if src not in found: sys.exit('%s not in %s' % (src, args.package))
            with open(found[src], 'rb') as fi:
                head = fi.read(4)
            if head == b'SZDD':
                with open(found[src], 'rb') as fi, open(os.path.join(drv, dst), 'wb') as fo:
                    subprocess.run(['msexpand'], stdin=fi, stdout=fo, check=True)
            else:
                shutil.copy(found[src], os.path.join(drv, dst))

        # the disk: the driver in C:\EAPCI, the INF in C:\WINDOWS\INF, the setup source path set to
        # C:\EAPCI by REGEDIT in AUTOEXEC.BAT (for files the INF asks for), and the test in WIN.INI run=
        hdd = os.path.join(work, 'hdd')
        shutil.copy(args.image, hdd)
        img = '%s@@%d' % (hdd, partition_offset(hdd))
        menv = dict(os.environ, MTOOLS_SKIP_CHECK='1')
        def mt(*cmd): return run(list(cmd), env=menv)
        with open(os.path.join(drv, 'SRC.REG'), 'wb') as f:
            f.write(b'REGEDIT4\r\n\r\n[HKEY_LOCAL_MACHINE\\Software\\Microsoft\\Windows\\CurrentVersion\\Setup]\r\n'
                    b'"SourcePath"="C:\\\\EAPCI\\\\"\r\n\r\n')
        mt('mmd', '-i', img, '::/EAPCI')
        mt('mcopy', '-i', img, *[os.path.join(drv, f) for f in sorted(os.listdir(drv))], '::/EAPCI/')
        # the INF as the next OEMn.INF, the name Windows gives the INF files it is handed
        infdir = mt('mdir', '-b', '-i', img, '::/WINDOWS/INF').decode('latin-1').upper()
        n = 0
        while ('OEM%d.INF' % n) in infdir: n += 1
        mt('mcopy', '-o', '-i', img, os.path.join(drv, 'eapci95.inf'), '::/WINDOWS/INF/OEM%d.INF' % n)
        mt('mcopy', '-o', '-i', img, os.path.join(work, 'apwin.exe'), '::/APWIN.EXE')
        auto = b''
        try:
            auto = subprocess.run(['mtype', '-i', img, '::/AUTOEXEC.BAT'], env=menv, capture_output=True,
                                  check=True).stdout
        except subprocess.CalledProcessError:
            pass
        auto = auto.rstrip(b'\x1a') + (b'' if auto.endswith(b'\n') or not auto else b'\r\n') + \
            b'C:\\WINDOWS\\REGEDIT.EXE C:\\EAPCI\\SRC.REG\r\n'
        with open(os.path.join(work, 'AUTOEXEC.BAT'), 'wb') as f: f.write(auto)
        mt('mcopy', '-o', '-i', img, os.path.join(work, 'AUTOEXEC.BAT'), '::/AUTOEXEC.BAT')
        winini = mt('mtype', '-i', img, '::/WINDOWS/WIN.INI').decode('latin-1')
        lines, done = [], False
        for l in winini.splitlines():
            if l.lower().startswith('run=') and not done:
                l, done = 'run=C:\\APWIN.EXE', True
            lines.append(l)
        if not done: sys.exit('WIN.INI has no run= line')
        with open(os.path.join(work, 'WIN.INI'), 'w', newline='') as f: f.write('\r\n'.join(lines) + '\r\n')
        mt('mcopy', '-o', '-i', img, os.path.join(work, 'WIN.INI'), '::/WINDOWS/WIN.INI')

        cap = os.path.join(work, 'capture')
        os.mkdir(cap)
        conf = os.path.join(work, 'test.conf')
        with open(conf, 'w') as f:
            f.write('[log]\nlogfile=%s\n[dosbox]\nmachine=svga_s3\nmemsize=32\nenable pci bus=true\ncaptures=%s\n'
                    '[cpu]\ncputype=pentium\ncycles=max\nintegration device=true\n[mixer]\nrate=44100\n'
                    '[sblaster]\nsbtype=none\noplmode=none\n[gus]\ngus=false\n[midi]\nmpu401=none\n'
                    '[audiopci]\ntype=es1370\n[ide, primary]\nenable=true\n[autoexec]\n'
                    'autotype -w 30 -p 10 %s\nimgmount 2 "%s" -t hdd -fs none -ide 1m\nboot -l c\n'
                    % (os.path.join(work, 'dosbox.log'), cap, ' '.join(['enter'] * 30), hdd))
        # SDL_VIDEODRIVER from the environment is kept (to watch the guest on a display)
        env = dict(os.environ, SDL_AUDIODRIVER='dummy')
        env.setdefault('SDL_VIDEODRIVER', 'dummy')
        # Windows finds new hardware at boot (the card, the "ENSONIQ AudioPCI Legacy Device" and a joystick
        # port, and whatever else of DOSBox-X's machine the image has not seen yet: a communications port,
        # ...), installs it, asks to restart (an Enter says yes) and stops at "Please wait while your
        # computer shuts down" (also with -time-limit, so the run is ended by the timeout); the new
        # configuration is on the disk by then. So it is booted again until the test has run (APWIN.LOG
        # is there), up to 6 times.
        def have_log():
            return subprocess.run(['mdir', '-i', img, '::/APWIN.LOG'], env=menv, capture_output=True).returncode == 0
        for boot in range(1, 7):
            limit = 300
            for w in glob.glob(os.path.join(cap, '*.wav')): os.remove(w)
            print('boot %d (up to %d s)' % (boot, limit), flush=True)
            with open(os.path.join(work, 'dosbox%d.out' % boot), 'w') as out:
                try:
                    subprocess.run([args.dosbox, '-nopromptquit', '-nopromptfolder', '-fastlaunch', '-time-limit',
                                    str(limit), '-conf', conf], env=env, stdout=out, stderr=subprocess.STDOUT,
                                   timeout=limit + 100, preexec_fn=limit_memory if os.name == 'posix' else None)
                except subprocess.TimeoutExpired:
                    pass
            if have_log(): break

        r = subprocess.run(['mtype', '-i', img, '::/APWIN.LOG'], env=menv, capture_output=True)
        log = r.stdout.decode('latin-1') if r.returncode == 0 else ''
        print('Windows 95 side (APWIN.LOG):')
        print(''.join('  ' + l + '\n' for l in log.splitlines()) or '  (no log)')
        ok = log.rstrip().endswith('END') and 'AudioPCI Wave Out' in log and 'AudioPCI MIDI Synth' in log and \
            'waveOutOpen: 0' in log and 'done flag 1' in log and 'midiOutOpen synth: 0' in log

        wavs = sorted(glob.glob(os.path.join(cap, '*.wav')))
        if len(wavs) != 2:
            print('%d WAV captures, 2 expected' % len(wavs))
            ok = False
        else:
            for i, wf in enumerate(wavs):
                w = wave.open(wf)
                rate, n = w.getframerate(), w.getnframes()
                a = array.array('h', w.readframes(n))
                if sys.byteorder != 'little': a.byteswap()
                left, right = a[0::2], a[1::2]
                if i == 0:
                    fl, fr = tone(left, rate, 1.5), tone(right, rate, 1.5)
                    loud = sum(1 for s in left if abs(s) > 4000) / float(rate)
                    print('wave capture: %d frames at %d Hz, left %.1f Hz, right %.1f Hz, tone for about %.2f s'
                          % (n, rate, fl, fr, loud))
                    if abs(fl - 440.0) > 8 or abs(fr - 880.0) > 12 or loud < 1.5: ok = False
                else:
                    peak = max(max(abs(s) for s in left), max(abs(s) for s in right)) if n else 0
                    print('MIDI synthesizer capture: %d frames at %d Hz, peak %d' % (n, rate, peak))
                    if peak < 1000: ok = False
        print('PASSED' if ok else 'FAILED')
        return 0 if ok else 1
    finally:
        if args.keep: print('work directory: %s' % work)
        else: shutil.rmtree(work, ignore_errors=True)

if __name__ == '__main__':
    sys.exit(main())
