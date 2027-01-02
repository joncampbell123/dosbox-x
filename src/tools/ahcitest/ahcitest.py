#!/usr/bin/env python3
"""ahcitest.py [--dosbox PATH] [--exe AHCITEST.EXE] [--core CORE] [--savestate] [--newprocess] [--msi] [--keep]

Runs ahcitest.c in DOSBox-X with [sata] type=ich9, a hard disk image and a CD-ROM image. The program checks everything and
logs PASSED or FAILED. The helpers are those of ../audiopci/apcitest.py.

--dosbox     the DOSBox-X binary (default: src/dosbox-x of this tree)
--exe        a built AHCITEST.EXE; without it ahcitest.c is built with Open Watcom
--core       the CPU core (default: auto)
--savestate  save a state during the queued reads, run on, then load it. Needs the debugger.
--newprocess load the state in another DOSBox-X that has a copy of the hard disk image under another name
--msi        message signaled interrupts instead of the IRQ
--keep       keep the work directory and print its path (it is deleted otherwise)

Exit status 0 if the test passes."""
import argparse, array, glob, os, shutil, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True  # no __pycache__ in the source tree
sys.path.insert(0, os.path.join(HERE, '..', 'audiopci'))
import apcitest as ap

CYLINDERS, HEADS, SECTORS = 130, 16, 63

def build(work):
    env = dict(os.environ)
    w = env.setdefault('WATCOM', os.path.expanduser('~/src/open-watcom-v2/rel'))
    env['PATH'] = os.pathsep.join([os.path.join(w, 'binl64'), os.path.join(w, 'binl'), os.path.join(w, 'binw'), env['PATH']])
    env.setdefault('INCLUDE', os.path.join(w, 'h'))
    if shutil.which('wcl386', path=env['PATH']) is None:
        sys.exit('wcl386 (Open Watcom) not found: set WATCOM or pass --exe')
    shutil.copy(os.path.join(HERE, 'ahcitest.c'), work)
    r = subprocess.run(['wcl386', '-q', '-bt=dos', '-l=causeway', 'ahcitest.c', '-fe=ahcitest.exe'], cwd=work, env=env, capture_output=True, text=True)
    if r.returncode != 0 or not os.path.exists(os.path.join(work, 'ahcitest.exe')):
        sys.exit('build failed:\n' + r.stdout + r.stderr)

def image(path, count, size, volume=False):
    """sectors with their number in each dword, xor the index of the dword << 24"""
    index = [(k << 24) & 0xFFFFFFFF for k in range(size // 4)]
    with open(path, 'wb') as f:
        for s in range(count):
            if volume and 16 <= s <= 17:
                # an ISO 9660 volume descriptor and the terminator: DOSBox-X wants to see a file system
                d = bytearray(size)
                d[0:7] = bytes([1 if s == 16 else 255]) + b'CD001\x01'
                if s == 16:
                    d[8:72] = b' ' * 32 + b'AHCITEST'.ljust(32)
                    d[80:88] = count.to_bytes(4, 'little') + count.to_bytes(4, 'big')
                    d[128:132] = size.to_bytes(2, 'little') + size.to_bytes(2, 'big')
                    d[156:190] = bytes([34, 0]) + (18).to_bytes(4, 'little') + (18).to_bytes(4, 'big') + size.to_bytes(4, 'little') + \
                                 size.to_bytes(4, 'big') + bytes([100, 1, 1, 0, 0, 0, 0, 2, 0, 0, 1, 0, 0, 1, 1, 0])
                f.write(d)
            elif volume and s == 18: f.write(bytes(size))
            else:
                a = array.array('I', [s ^ k for k in index])
                if sys.byteorder != 'little': a.byteswap()
                f.write(a.tobytes())

def read_log(work):
    logs = glob.glob(os.path.join(work, '[Aa][Hh][Cc][Ii][Tt][Ee][Ss][Tt].[Ll][Oo][Gg]'))
    return open(logs[0], errors='replace').read() if logs else ''

def savestate(ctl, work, result, other=None):
    try:
        ctl.accept(60)
        t0 = time.time()
        while not glob.glob(os.path.join(work, '[Qq][Uu][Ee][Uu][Ee][Dd].[Tt][Xx][Tt]')): # it reads for 4 seconds now
            if time.time() - t0 > 60: raise IOError('the test did not start')
            time.sleep(0.02)
        time.sleep(1)
        sav = os.path.join(work, 'mid.sav')
        if other:
            for what in ('BREAK', 'EXEC SAVESTATE ' + sav):
                ok, lines = ctl.req(what)
                if not ok: raise IOError(what + ' failed: ' + ' / '.join(lines))
            shutil.copy(os.path.join(work, 'disk.img'), os.path.join(work, 'disk2.img'))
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
    p.add_argument('--savestate', action='store_true')
    p.add_argument('--newprocess', action='store_true')
    p.add_argument('--msi', action='store_true')
    p.add_argument('--keep', action='store_true')
    a = p.parse_args()
    work = tempfile.mkdtemp(prefix='ahcitest.')
    good = False
    try:
        if a.exe: shutil.copy(a.exe, os.path.join(work, 'ahcitest.exe'))
        else: build(work)
        image(os.path.join(work, 'disk.img'), CYLINDERS * HEADS * SECTORS, 512)
        image(os.path.join(work, 'cd.iso'), 1000, 2048, True)
        shutil.copy(os.path.join(work, 'cd.iso'), os.path.join(work, 'other.iso'))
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
                        '[cpu]\ncore=%s\ncputype=%s\ncycles=50000\n[sata]\ntype=ich9\n'
                        '[sblaster]\nsbtype=none\noplmode=none\n[midi]\nmpu401=none\nmididevice=none\n'
                        '[autoexec]\nmount c "%s"\nimgmount 2 "%s/%s" -fs none -size 512,%d,%d,%d -sata 0\n'
                        'imgmount d "%s/cd.iso" -t iso -sata 1\nc:\n%s\n'
                        % (extra, a.core, 'pentium_iii\nenable apic=true' if a.msi else 'pentium', work, work, disk, SECTORS, HEADS, CYLINDERS, work, program))
            with open(out, 'ab') as o:
                return subprocess.Popen([a.dosbox, '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch'], cwd=work, env=env, stdout=o, stderr=o)
        ctl = ap.Control() if a.savestate or a.newprocess else None
        r = start(ctl, 'disk.img', 'ahcitest%s\nexit' % (' msi' if a.msi else ''))
        try:
            if a.newprocess:
                savestate(ctl, work, result, True)
                r.kill()
                r.wait()
                if os.path.exists(os.path.join(work, 'mid.sav')):
                    ctl = ap.Control()
                    r = start(ctl, 'disk2.img', 'pause')
                    ctl.accept(60)
                    time.sleep(2)
                    result = ['ok' if all(ctl.req(q)[0] for q in ('BREAK', 'EXEC LOADSTATE ' + result[0], 'EXEC RUN')) else 'failed']
            elif a.savestate: savestate(ctl, work, result)
            t0 = time.time()
            # the other DOSBox-X is not in the batch file that ends with exit
            while r.poll() is None and not (a.newprocess and read_log(work).rstrip().endswith('ED')):
                if time.time() - t0 > 90: raise subprocess.TimeoutExpired('dosbox-x', 90)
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
