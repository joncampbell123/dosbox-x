#!/usr/bin/env python3
"""statedisk.py [--dosbox PATH] [--cores CORES] [--keep]

Save state test: a state is loaded in a new session, which has not set up the S3 card and has a hard disk image mounted.
STATEDSK.COM (statedisk.asm, built with nasm) reads the linear framebuffer and a sector of the disk in a loop, both
have to go on. The image has no file system, as DOSBox-X sees it for a disk with NTFS. Cases:

same       the image of the state is mounted
absolute   the same with its full path
renamed    the file of the state is gone, a copy with another name is mounted: that is used
other      another disk is mounted, the file of the state is there: that is used, the other one is not changed
unrelated  another disk is mounted, the file of the state is gone: the guest must not get the other disk

After that with an operating system booted from the disk (stateboot.asm), which writes to it when told to. DOSBox-X has
to ask before it loads a state if the disk is not as it was, here it refuses, as nobody is there to answer:

idle       same session and a new one, nothing was written: loads
written    same session, the guest has written to the disk since: refused, the guest goes on
rewritten  a new session, the guest wrote to the disk after saving: refused
missing    a new session, the image is gone and another disk is mounted: refused
flushed    the guest wrote to the disk just before saving, a new session: loads, the disk is as it was
forced     the guest has written to the disk, forceloadstate=true: loads

--dosbox   the DOSBox-X binary (default: src/dosbox-x of this tree), built with the debugger
--cores    default: normal,full,dynamic_x86,dynamic_rec,kvm
--keep     keep the work directory and print its path

Exit status 0 if all pass."""
import argparse, concurrent.futures, os, shutil, socket, struct, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..', '..'))
CYLINDERS, HEADS, SECTORS = 100, 16, 63
CASES = ('same', 'absolute', 'renamed', 'other', 'unrelated')

BOOT_CASES = ('idle', 'written', 'rewritten', 'missing', 'flushed', 'forced')

def image(path, signature, boot=b''):
    b = bytearray(CYLINDERS * HEADS * SECTORS * 512)
    b[0:len(boot)] = boot
    b[440:444] = signature
    b[446:462] = bytes((0, 1, 1, 0, 7, 15, 63, 99)) + struct.pack('<II', SECTORS, (CYLINDERS * HEADS - 1) * SECTORS)
    b[510:512] = b'\x55\xaa'
    at = ((5 * HEADS + 3) * SECTORS + 6) * 512
    if signature == b'MINE': b[at:at + 4], b[at + 508:at + 512] = b'DISK', b'KSID'
    open(path, 'wb').write(b)

class Session:
    def __init__(self, dosbox, d, core, disk, run, boot=False, force=True):
        self.dir = d
        srv = socket.socket()
        srv.bind(('127.0.0.1', 0))
        srv.listen(1)
        name = 'run.conf' if run else 'load.conf'
        with open(os.path.join(d, name), 'w') as f:
            f.write('[dosbox]\nmcp_server=%d\ndebugger headless=true\nforceloadstate=%s\nmemsize=16\nmachine=svga_s3trio64\n[video]\nvmemsize=4\n'
                    '[cpu]\ncore=%s\ncputype=pentium_mmx\ncycles=20000\ncallback int3 prefix=true\n[midi]\nmpu401=none\nmididevice=none\n'
                    '[autoexec]\nmount c .\nimgmount 2 "%s" -t hdd -fs none -size 512,%d,%d,%d -ide 1m\nc:\n%s\n'
                    % (srv.getsockname()[1], 'true' if force else 'false', core, disk, SECTORS, HEADS, CYLINDERS,
                       'boot -l c' if boot else 'STATEDSK' if run else ''))
        self.log = os.path.join(d, name + '.log')
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        self.p = subprocess.Popen([dosbox, '-conf', name, '-nopromptquit', '-nopromptfolder', '-fastlaunch', '-time-limit', '60'],
                                  cwd=d, env=env, stdin=subprocess.DEVNULL, stdout=open(self.log, 'w'), stderr=subprocess.STDOUT)
        srv.settimeout(40)
        self.c, _ = srv.accept()
        self.c.settimeout(40)
        self.buf, self.n = b'', 0
        time.sleep(4)

    def req(self, what):
        self.n += 1
        self.c.sendall(('REQ %d %s\n' % (self.n, what)).encode())
        ok = False
        while True:
            while b'\n' not in self.buf:
                d = self.c.recv(4096)
                if not d: raise IOError('DOSBox-X closed the connection')
                self.buf += d
            l, self.buf = self.buf.split(b'\n', 1)
            l = l.decode(errors='replace').rstrip('\r')
            if l == 'END %d' % self.n: break
            if l.startswith('BEGIN %d ' % self.n): ok = l.endswith(' OK')
        if not ok: raise IOError(what + ' failed')

    def results(self):
        self.req('EXEC MEMDUMPBIN 0:0 A0000 MEM.BIN')
        m = open(os.path.join(self.dir, 'MEM.BIN'), 'rb').read()
        best, i = None, -1
        while True:     # the copy that runs, not one in a disk buffer
            i = m.find(b'STATEDISKRESULT:', i + 1)
            if i < 0: break
            v = struct.unpack_from('<IIII', m, i + 16)
            if best is None or sum(v) > sum(best): best = v
        if best is None: raise IOError('the program is not in the memory')
        return best

    def count(self):
        self.req('EXEC MEMDUMPBIN 0:0 1000 MEM.BIN')
        return struct.unpack_from('<I', open(os.path.join(self.dir, 'MEM.BIN'), 'rb').read(), 0x504)[0]

    def load(self, sav):
        """true if the state was loaded, false if DOSBox-X refused because of the disk"""
        try:
            self.req('EXEC LOADSTATE ' + sav)
            return True
        except IOError:
            if 'Aborted. The guest system would damage' not in open(self.log, errors='replace').read(): raise
            return False

    def close(self):
        self.p.terminate()
        try: self.p.wait(10)
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.p.wait()

def test(dosbox, work, core, case):
    d = os.path.join(work, core + '-' + case)
    os.mkdir(d)
    shutil.copy(os.path.join(work, 'STATEDSK.COM'), d)
    mine, other, sav = (os.path.join(d, n) for n in ('mine.img', 'other.img', 'test.sav'))
    image(mine, b'MINE')
    s = None
    try:
        s = Session(dosbox, d, core, 'mine.img', True)
        s.req('BREAK')
        before = s.results()
        s.req('EXEC SAVESTATE ' + sav)
        s.close()
        if before[0] == 0 or before[1] != 0 or before[2] == 0 or before[3] != 0: return 'FAIL before saving: %s' % (before,)

        disk = 'mine.img'
        if case == 'absolute': disk = mine
        if case == 'renamed': os.rename(mine, other)
        if case in ('other', 'unrelated'): image(other, b'ELSE')
        if case == 'unrelated': os.remove(mine)
        if os.path.exists(other): disk = 'other.img'
        data = open(other, 'rb').read() if os.path.exists(other) else b''

        s = Session(dosbox, d, core, disk, False)
        s.req('BREAK')
        s.req('EXEC LOADSTATE ' + sav)
        s.req('EXEC RUN')
        time.sleep(1)
        s.req('BREAK')
        lfb, nolfb, disk, nodisk = (b - a for a, b in zip(before, s.results()))
        s.close()
        bad = []
        if lfb <= 0 or nolfb != 0: bad.append('framebuffer: %d right, %d wrong' % (lfb, nolfb))
        if case == 'unrelated':
            if 'the guest has no such disk now' not in open(s.log, errors='replace').read(): bad.append('the other disk is still there')
        elif disk <= 0 or nodisk != 0: bad.append('disk: %d right, %d wrong' % (disk, nodisk))
        if data and open(other, 'rb').read() != data: bad.append('other.img changed')
        return 'FAIL ' + ', '.join(bad) if bad else 'ok'
    except Exception as e: return 'FAIL %s' % e
    finally:
        if s is not None: s.close()

def boot_test(dosbox, work, core, case):
    d = os.path.join(work, core + '-boot-' + case)
    os.mkdir(d)
    mine, other, sav = (os.path.join(d, n) for n in ('mine.img', 'other.img', 'test.sav'))
    image(mine, b'MINE', open(os.path.join(work, 'stateboot.bin'), 'rb').read())
    s = None
    try:
        s = Session(dosbox, d, core, 'mine.img', True, True, case == 'forced')
        s.req('BREAK')
        if case == 'flushed':
            s.req('EXEC SM 0:500 1')
            s.req('EXEC RUN')
            time.sleep(.5)
            s.req('BREAK')
            s.req('EXEC SM 0:500 0')
        saved = s.count()
        if saved == 0: return 'FAIL the guest does not run'
        s.req('EXEC SAVESTATE ' + sav)
        if case not in ('idle', 'missing', 'flushed'): s.req('EXEC SM 0:500 1')
        s.req('EXEC RUN')
        time.sleep(1)
        s.req('BREAK')
        now = s.count()
        want = case in ('idle', 'flushed', 'forced')
        if case != 'rewritten':
            if s.load(sav) != (want or case == 'missing'): return 'FAIL %s in the same session' % ('refused' if want else 'loaded')
            if case == 'written': # nothing must have changed
                s.req('EXEC RUN')
                time.sleep(.5)
                s.req('BREAK')
                return 'ok' if s.count() > now else 'FAIL the guest does not go on after the refusal'
            if s.count() != saved: return 'FAIL the state is not the saved one'
        s.close()
        if case == 'missing':
            os.remove(mine)
            image(other, b'ELSE', open(os.path.join(work, 'stateboot.bin'), 'rb').read())
        s = Session(dosbox, d, core, 'other.img' if case == 'missing' else 'mine.img', True, True, case == 'forced')
        s.req('BREAK')
        if s.load(sav) != want: return 'FAIL %s in a new session' % ('refused' if want else 'loaded')
        return 'ok'
    except Exception as e: return 'FAIL %s' % e
    finally:
        if s is not None: s.close()

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--dosbox', default=os.path.join(ROOT, 'src', 'dosbox-x'))
    ap.add_argument('--cores', default='normal,full,dynamic_x86,dynamic_rec,kvm')
    ap.add_argument('--keep', action='store_true')
    a = ap.parse_args()
    work = tempfile.mkdtemp(prefix='statedisk.')
    failed = False
    try:
        subprocess.run(['nasm', '-f', 'bin', '-o', os.path.join(work, 'STATEDSK.COM'), os.path.join(HERE, 'statedisk.asm')], check=True)
        subprocess.run(['nasm', '-f', 'bin', '-o', os.path.join(work, 'stateboot.bin'), os.path.join(HERE, 'stateboot.asm')], check=True)
        with concurrent.futures.ThreadPoolExecutor(8) as ex:
            runs = [(core, case, ex.submit(test, os.path.abspath(a.dosbox), work, core, case)) for core in a.cores.split(',') for case in CASES]
            runs += [(core, case, ex.submit(boot_test, os.path.abspath(a.dosbox), work, core, case)) for core in a.cores.split(',') for case in BOOT_CASES]
            for core, case, f in runs:
                r = f.result()
                failed |= r != 'ok'
                print('%-12s %-10s %s' % (core, case, r), flush=True)
        print('FAILED' if failed else 'PASSED')
    finally:
        if a.keep: print(work)
        else: shutil.rmtree(work)
    return 1 if failed else 0

if __name__ == '__main__': sys.exit(main())
