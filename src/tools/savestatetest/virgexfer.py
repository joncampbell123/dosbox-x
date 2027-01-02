#!/usr/bin/env python3
"""virgexfer.py [--dosbox PATH] [--core CORE ...]

Saves a state while a program sends an image to the S3 ViRGE, and loads it in the same DOSBox-X and in a new one. The rest of
the image has to arrive in the video memory. Needs a DOSBox-X with the debugger, and nasm."""
import argparse, concurrent.futures, os, shutil, struct, subprocess, sys, tempfile, time

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'audiopci'))
import apcitest as ap

MAGIC, VALUES = b'VIRGEXFERRESULT:', 1024

class Machine:
    def __init__(self, a, work, name, core, run):
        self.work, self.ctl = work, ap.Control()
        with open(os.path.join(work, name + '.conf'), 'w') as f:
            f.write('[dosbox]\nmemsize=16\nmachine=svga_s3virge\nmcp_server=%d\ndebugger headless=true\nforceloadstate=true\n'
                    '[midi]\nmpu401=none\nmididevice=none\n[cpu]\ncore=%s\ncputype=pentium\ncycles=20000\n'
                    '[autoexec]\nmount c .\nc:\n%s\n' % (self.ctl.port, core, run))
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        with open(os.path.join(work, name + '.log'), 'w') as log:
            self.proc = subprocess.Popen([a.dosbox, '-conf', name + '.conf', '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                                          '-time-limit', '60'], cwd=work, env=env, stdout=log, stderr=log)
        self.ctl.accept(20)

    def commands(self, *what):
        for w in what:
            ok, lines = self.ctl.req(w)
            if not ok: raise IOError(w + ' failed: ' + ' / '.join(lines)[:200])

    def results(self):
        """images sent, wrong values in all of them, position in the present one"""
        self.commands('EXEC MEMDUMPBIN 0:0 A0000 MEM.BIN')
        with open(os.path.join(self.work, 'MEM.BIN'), 'rb') as f: mem = f.read()
        best, at = (0, 0, 0), mem.find(MAGIC)
        while at >= 0: # the program, not a copy of its file
            best = max(best, struct.unpack_from('<III', mem, at + len(MAGIC)))
            at = mem.find(MAGIC, at + 1)
        return best

    def stop(self):
        self.proc.kill()
        self.proc.wait()

def test(a, work, core, new):
    os.mkdir(work)
    subprocess.run(['nasm', '-f', 'bin', '-o', work + '/VIRGEXFR.COM', os.path.join(here, 'virgexfer.asm')], check=True)
    first = second = None
    try:
        first = m = Machine(a, work, 'first', core, 'virgexfr')
        time.sleep(4)
        for _ in range(20): # until it is in the middle of an image
            m.commands('BREAK')
            saved = m.results()
            if saved[0] > 0 and 0 < saved[2] < VALUES: break
            m.commands('EXEC RUN')
            time.sleep(0.3)
        else: return 'FAIL: no image transfer, %s' % (saved,)
        m.commands('EXEC SAVESTATE test.sav')
        if new:
            second = m = Machine(a, work, 'second', core, '')
            time.sleep(3)
            m.commands('BREAK')
        else:
            m.commands('EXEC RUN')
            time.sleep(0.45)
            m.commands('BREAK')
        m.commands('EXEC LOADSTATE test.sav')
        loaded = m.results()
        m.commands('EXEC RUN')
        time.sleep(3)
        m.commands('BREAK')
        later = m.results()
        good = saved[1] == 0 and loaded == saved and later[0] > saved[0] and later[1] == 0
        return 'ok' if good else 'FAIL: saved %s, loaded %s, later %s (images, wrong values, position)' % (saved, loaded, later)
    except OSError as e:
        return 'FAIL: ' + str(e)
    finally:
        for m in (first, second):
            if m is not None: m.stop()

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--core', nargs='+', default=['normal', 'dynamic_x86', 'dynamic_rec', 'kvm'])
    a = p.parse_args()
    a.dosbox = os.path.abspath(a.dosbox)
    work, good = tempfile.mkdtemp(prefix='virgexfer.'), True
    try:
        with concurrent.futures.ThreadPoolExecutor(4) as pool:
            jobs = [((core, new), pool.submit(test, a, os.path.join(work, '%s-%d' % (core, new)), core, new))
                    for core in a.core for new in (False, True)]
            for (core, new), job in jobs:
                result = job.result()
                print('%s, %s session: %s' % (core, 'new' if new else 'same', result))
                good = good and result == 'ok'
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print('PASSED' if good else 'FAILED')
    return 0 if good else 1

if __name__ == '__main__': sys.exit(main())
