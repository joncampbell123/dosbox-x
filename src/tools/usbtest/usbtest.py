#!/usr/bin/env python3
"""usbtest.py [--dosbox PATH] [--exe USBTEST.EXE] [--core CORE] [--ehci | --xhci] [--savestate] [--newprocess] [--keep]

Runs usbtest.c in DOSBox-X with an OHCI, EHCI or xHCI controller ([usb1]) and a UHCI controller ([usb2]), each with a hard disk
image and a CD-ROM image, and the USB tablet on the first one. The program checks everything and logs PASSED or FAILED. The helpers are those of ../audiopci/apcitest.py.

--dosbox     the DOSBox-X binary (default: src/dosbox-x of this tree)
--exe        a built USBTEST.EXE; without it usbtest.c is built with Open Watcom
--core       the CPU core (default: auto)
--ehci       [usb1] is an EHCI controller instead of an OHCI one
--xhci       or an xHCI controller
--savestate  save a state during the reads from the first controller, run on, then load it. Needs the debugger.
--newprocess load the state in another DOSBox-X that has copies of the hard disk images under other names
--keep       keep the work directory and print its path (it is deleted otherwise)

Exit status 0 if the test passes."""
import argparse, os, shutil, subprocess, sys, tempfile, time, glob

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True  # no __pycache__ in the source tree
sys.path.insert(0, os.path.join(HERE, '..', 'audiopci'))
sys.path.insert(0, os.path.join(HERE, '..', 'ahcitest'))
import apcitest as ap
from ahcitest import image, CYLINDERS, HEADS, SECTORS

def build(work):
    env = dict(os.environ)
    w = env.setdefault('WATCOM', os.path.expanduser('~/src/open-watcom-v2/rel'))
    env['PATH'] = os.pathsep.join([os.path.join(w, 'binl64'), os.path.join(w, 'binl'), os.path.join(w, 'binw'), env['PATH']])
    env.setdefault('INCLUDE', os.path.join(w, 'h'))
    if shutil.which('wcl386', path=env['PATH']) is None:
        sys.exit('wcl386 (Open Watcom) not found: set WATCOM or pass --exe')
    shutil.copy(os.path.join(HERE, 'usbtest.c'), work)
    r = subprocess.run(['wcl386', '-q', '-bt=dos', '-l=causeway', 'usbtest.c', '-fe=usbtest.exe'], cwd=work, env=env, capture_output=True, text=True)
    if r.returncode != 0 or not os.path.exists(os.path.join(work, 'usbtest.exe')):
        sys.exit('build failed:\n' + r.stdout + r.stderr)

def read_log(work):
    logs = glob.glob(os.path.join(work, '[Uu][Ss][Bb][Tt][Ee][Ss][Tt].[Ll][Oo][Gg]'))
    return open(logs[0], errors='replace').read() if logs else ''

def savestate(ctl, work, result, other=None):
    try:
        ctl.accept(60)
        t0 = time.time()
        while not glob.glob(os.path.join(work, '[Rr][Ee][Aa][Dd][Oo].[Tt][Xx][Tt]')): # it reads for 4 seconds now
            if time.time() - t0 > 60: raise IOError('the test did not start')
            time.sleep(0.02)
        time.sleep(1)
        sav = os.path.join(work, 'mid.sav')
        if other:
            for what in ('BREAK', 'EXEC SAVESTATE ' + sav):
                ok, lines = ctl.req(what)
                if not ok: raise IOError(what + ' failed: ' + ' / '.join(lines))
            for n in '12': shutil.copy(os.path.join(work, 'disk%s.img' % n), os.path.join(work, 'copy%s.img' % n))
            result.append(sav)
            return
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
    p.add_argument('--ehci', action='store_true')
    p.add_argument('--xhci', action='store_true')
    p.add_argument('--savestate', action='store_true')
    p.add_argument('--newprocess', action='store_true')
    p.add_argument('--keep', action='store_true')
    a = p.parse_args()
    work = tempfile.mkdtemp(prefix='usbtest.')
    good = False
    try:
        if a.exe: shutil.copy(a.exe, os.path.join(work, 'usbtest.exe'))
        else: build(work)
        image(os.path.join(work, 'disk1.img'), CYLINDERS * HEADS * SECTORS, 512)
        shutil.copy(os.path.join(work, 'disk1.img'), os.path.join(work, 'disk2.img'))
        image(os.path.join(work, 'cd1.iso'), 1000, 2048, True)
        shutil.copy(os.path.join(work, 'cd1.iso'), os.path.join(work, 'cd2.iso'))
        shutil.copy(os.path.join(work, 'cd1.iso'), os.path.join(work, 'other.iso'))
        with open(os.path.join(work, 'other.iso'), 'r+b') as f: # another disc: block 300 is different
            f.seek(300 * 2048)
            f.write(b'Z' * 2048)
        result = []
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        out = os.path.join(work, 'dosbox.txt')
        def start(ctl, disk, program):
            extra = 'mcp_server=%d\ndebugger headless=true\nsaveremark=false\nforceloadstate=true\n' % ctl.port if ctl else ''
            conf = os.path.join(work, 'test.conf')
            with open(conf, 'w') as f:
                f.write('[dosbox]\nmachine=svga_s3\nmemsize=16\nenable pci bus=true\n%s'
                        '[cpu]\ncore=%s\ncputype=pentium\ncycles=50000\nintegration device=true\n[usb1]\ntype=%s\nports=4\ntablet port=4\n[usb2]\ntype=uhci\n'
                        '[dos]\nint33=false\n[sblaster]\nsbtype=none\noplmode=none\n[midi]\nmpu401=none\nmididevice=none\n'
                        '[autoexec]\nmount c "%s"\n' % (extra, a.core, # without the times of the drives the speed is that of the controller
                           ('xhci' if a.xhci else 'ehci') + '\ncd-rom instant mode=true\nhard disk instant mode=true' if a.ehci or a.xhci else 'ohci', work))
                for n in '12':
                    f.write('imgmount %d "%s/%s%s.img" -fs none -size 512,%d,%d,%d -usb %s:1\n'
                            % (int(n) + 1, work, disk, n, SECTORS, HEADS, CYLINDERS, n))
                    # when the state is saved, the test has already attached the first CD-ROM drive again without a drive letter
                    drive = ':usb:1:2' if disk == 'copy' and n == '1' else 'xde'[int(n)]
                    f.write('imgmount %s "%s/cd%s.iso" -t iso -usb %s:2\n' % (drive, work, n, n))
                f.write('c:\n%s\n' % program)
            with open(out, 'ab') as o:
                return subprocess.Popen([a.dosbox, '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch'], cwd=work, env=env, stdout=o, stderr=o)
        ctl = ap.Control() if a.savestate or a.newprocess else None
        r = start(ctl, 'disk', 'usbtest\nexit')
        try:
            if a.newprocess:
                savestate(ctl, work, result, True)
                r.kill()
                r.wait()
                if os.path.exists(os.path.join(work, 'mid.sav')):
                    ctl = ap.Control()
                    r = start(ctl, 'copy', 'pause')
                    ctl.accept(60)
                    time.sleep(2)
                    result = ['ok' if all(ctl.req(q)[0] for q in ('BREAK', 'EXEC LOADSTATE ' + result[0], 'EXEC RUN')) else 'failed']
            elif a.savestate: savestate(ctl, work, result)
            t0 = time.time()
            # the other DOSBox-X is not in the batch file that ends with exit
            while r.poll() is None and not (a.newprocess and read_log(work).rstrip().endswith('ED')):
                if time.time() - t0 > 120: raise subprocess.TimeoutExpired('dosbox-x', 120)
                time.sleep(0.1)
        finally:
            if r.poll() is None: r.kill()
        log = read_log(work) or '(no log, exit status %s)\n%s' % (r.returncode, open(out, errors='replace').read()[-3000:])
        print(log)
        good = log.rstrip().endswith('PASSED')
        if ctl:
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
