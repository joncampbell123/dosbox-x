#!/usr/bin/env python3
"""pcistate.py [--dosbox PATH] [--from CORES] [--to CORES] [--keep]

Save state test for the PCI configuration space and the time stamp counter. PCISTATE.COM (pcistate.asm, built with
nasm) moves the S3's and the Voodoo's BAR 0, programs the PIRQ registers of the PIIX4 bridge, the edge/level
control registers of the interrupt controller (4D0h/4D1h) and the time stamp counter, and reads them back in a loop with HLT. The state is saved, then loaded in the same session and in a new
one that has not run the program. The registers must be as programmed, the time stamp counter must go on from
its value (never back, at most a few seconds of the host's counter ahead), also from one CPU core to another. "kvm-vga"
is the KVM core with a guest that draws in planar VGA memory, which it runs on an emulated core.

--dosbox  the DOSBox-X binary (default: src/dosbox-x of this tree), built with the debugger
--from    cores to save on, --to: cores to load on (default for both: normal,dynamic_x86,kvm, and kvm-vga for --from)
--keep    keep the work directory and print its path

Exit status 0 if all pass."""
import argparse, concurrent.futures, os, shutil, socket, struct, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..', '..'))
SLACK = 20000000000    # a few seconds of a host's counter

class Session:
    def __init__(self, dosbox, work, name, core, run):
        self.dir = os.path.join(work, name)
        os.mkdir(self.dir)
        shutil.copy(os.path.join(work, 'PCISTATE.COM'), self.dir)
        srv = socket.socket()
        srv.bind(('127.0.0.1', 0))
        srv.listen(1)
        with open(os.path.join(self.dir, 'test.conf'), 'w') as f:
            f.write('[dosbox]\nmcp_server=%d\ndebugger headless=true\nforceloadstate=true\nmemsize=16\n'
                    'machine=svga_s3trio64\npci isa bridge=piix4\n[cpu]\ncore=%s\ncputype=pentium_mmx\ncycles=20000\n'
                    'enable msr=true\ncallback int3 prefix=true\n[voodoo]\nvoodoo_card=software\n[midi]\nmpu401=none\nmididevice=none\n'
                    '[autoexec]\nmount c .\nc:\n%s\n' % (srv.getsockname()[1], core.split('-')[0],
                                                            ('PCISTATE V' if core == 'kvm-vga' else 'PCISTATE') if run else ''))
        self.log = os.path.join(self.dir, 'out.log')
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        self.p = subprocess.Popen([dosbox, '-conf', 'test.conf', '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                                   '-time-limit', '60'], cwd=self.dir, env=env, stdin=subprocess.DEVNULL,
                                  stdout=open(self.log, 'w'), stderr=subprocess.STDOUT)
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
        # the copy that runs, not one in a disk buffer: the one that has counted
        best, i = None, -1
        while True:
            i = m.find(b'PCISTATERESULTS:', i + 1)
            if i < 0: break
            v = struct.unpack_from('<QIII', m, i + 16) + struct.unpack_from('<4xI4xI4xII', m, i + 36)
            if best is None or v[3] > best[3]: best = v
        if best is None: raise IOError('the program is not in the memory')
        return dict(zip(('tsc', 'back', 'badadr', 'loops', 'isa', 'vga', 'sst', 'elcr'), best))

    def close(self):
        self.p.terminate()
        try: self.p.wait(10)
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.p.wait()

def check(before, after):
    bad = []
    for k, want, mask in (('isa', 0x0a0b0980, 0x8f8f8f8f), ('vga', 0xe8000000, 0xff800000), ('sst', 0xc5000000, 0xff000000),
                          ('elcr', 0x0c20, 0xffff)):
        if (after[k] & mask) != (want & mask): bad.append('%s=%08x' % (k, after[k]))
    if after['loops'] <= before['loops']: bad.append('the program does not run')
    if after['back'] != before['back']: bad.append('TSC went back')
    if after['badadr'] != before['badadr']: bad.append('address register lost')
    d = after['tsc'] - before['tsc']
    if not 0 < d < SLACK: bad.append('TSC %+d' % d)
    return ('FAIL ' + ', '.join(bad)) if bad else 'ok (TSC %+.1f million)' % (d / 1e6)

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--dosbox', default=os.path.join(ROOT, 'src', 'dosbox-x'))
    ap.add_argument('--from', dest='src', default='normal,dynamic_x86,kvm,kvm-vga')
    ap.add_argument('--to', default='normal,dynamic_x86,kvm')
    ap.add_argument('--keep', action='store_true')
    a = ap.parse_args()
    work = tempfile.mkdtemp(prefix='pcistate.')
    failed = False
    try:
        subprocess.run(['nasm', '-f', 'bin', '-o', os.path.join(work, 'PCISTATE.COM'), os.path.join(HERE, 'pcistate.asm')], check=True)

        def save(core):
            s = Session(a.dosbox, work, 'save-' + core, core, True)
            try:
                sav = os.path.join(work, core + '.sav')
                s.req('BREAK')
                before = s.results()
                s.req('EXEC SAVESTATE ' + sav)
                s.req('EXEC RUN')
                time.sleep(1)
                s.req('BREAK')
                s.req('EXEC LOADSTATE ' + sav)
                s.req('EXEC RUN')
                time.sleep(1)
                s.req('BREAK')
                return before, check(before, s.results())
            except Exception as e: return None, 'FAIL %s' % e
            finally:
                s.close()
                if core == 'kvm-vga' and ' 0 times on the emulated core' in open(s.log, errors='replace').read():
                    print('kvm-vga: never ran on the emulated core')

        def load(src, to, before):
            if before is None: return 'FAIL no state'
            s = Session(a.dosbox, work, src + '-' + to, to, False)
            try:
                s.req('BREAK')
                s.req('EXEC LOADSTATE ' + os.path.join(work, src + '.sav'))
                s.req('EXEC RUN')
                time.sleep(1)
                s.req('BREAK')
                r = check(before, s.results())
                if 'VOODOO LFB now at c5000000' not in open(s.log, errors='replace').read(): r = 'FAIL Voodoo window not moved; ' + r
                return r
            except Exception as e: return 'FAIL %s' % e
            finally: s.close()

        with concurrent.futures.ThreadPoolExecutor(6) as ex:
            saves = {c: ex.submit(save, c) for c in a.src.split(',')}
            before = {}
            for c, f in saves.items():
                before[c], r = f.result()
                failed |= r.startswith('FAIL')
                print('saved on %-12s loaded in the same session:  %s' % (c, r), flush=True)
                if before[c] is not None: failed |= before[c]['tsc'] < 0x10000000000000
            loads = {(c, t): ex.submit(load, c, t, before[c]) for c in before for t in a.to.split(',')}
            for (c, t), f in loads.items():
                r = f.result()
                failed |= r.startswith('FAIL')
                print('saved on %-12s loaded on %-12s (new): %s' % (c, t, r), flush=True)
    finally:
        if a.keep: print(work)
        else: shutil.rmtree(work, ignore_errors=True)
    print('FAILED' if failed else 'PASSED')
    return 1 if failed else 0

if __name__ == '__main__': sys.exit(main())
