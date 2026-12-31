#!/usr/bin/env python3
"""drivegone.py [--dosbox PATH] [--core CORE ...]

Loads a state whose drive D: cannot be mounted again because the image file is gone. Everything else has to work: a program
goes on reading a file of drive E:, which comes after D: in the state. Needs a DOSBox-X with the debugger, nasm, genisoimage
and mtools."""
import argparse, concurrent.futures, os, shutil, struct, subprocess, sys, tempfile, time

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'audiopci'))
import apcitest as ap

IMAGES = {'cd': 'iso', 'floppy': 'floppy'} # kind of image: type for IMGMOUNT
MAGIC = b'DRIVEGONERESULT:'

class Machine:
    def __init__(self, a, work, name, core, image, run):
        self.work, self.name, self.ctl = work, name, ap.Control()
        with open(os.path.join(work, name + '.conf'), 'w') as f:
            f.write('[dosbox]\nmemsize=16\nmcp_server=%d\ndebugger headless=true\nforceloadstate=true\n[midi]\nmpu401=none\n'
                    'mididevice=none\n[cpu]\ncore=%s\ncycles=20000\n[autoexec]\nmount c c\nimgmount d d.img -t %s\nmount e e\n'
                    'c:\n%s\n' % (self.ctl.port, core, image, run))
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        with open(os.path.join(work, name + '.log'), 'w') as log:
            self.proc = subprocess.Popen([a.dosbox, '-conf', name + '.conf', '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                                          '-time-limit', '60'], cwd=work, env=env, stdout=log, stderr=log)
        self.ctl.accept(20)

    def commands(self, *what):
        for w in what:
            ok, lines = self.ctl.req(w)
            if not ok: raise IOError(w + ' failed: ' + ' / '.join(lines)[:200])

    def counters(self):
        self.commands('EXEC MEMDUMPBIN 0:0 A0000 MEM.BIN')
        with open(os.path.join(self.work, 'MEM.BIN'), 'rb') as f: mem = f.read()
        found, at = [(0, 0)], mem.find(MAGIC)
        while at >= 0: # the program, not a copy of its file
            found.append(struct.unpack_from('<II', mem, at + len(MAGIC)))
            at = mem.find(MAGIC, at + 1)
        return max(found, key=sum)

    def stop(self):
        self.proc.kill()
        self.proc.wait()

def test(a, work, core, kind, gone):
    for d in ('', 'c', 'e', 'e/SUB', 'files'): os.mkdir(os.path.join(work, d))
    subprocess.run(['nasm', '-f', 'bin', '-o', work + '/c/DRIVEGON.COM', os.path.join(here, 'drivegone.asm')], check=True)
    for d in ('e/SUB', 'files'):
        with open(os.path.join(work, d, 'DATA.BIN'), 'wb') as f: f.write(b'GOOD' * 100)
    image = os.path.join(work, 'd.img')
    if kind == 'cd': subprocess.run(['genisoimage', '-quiet', '-o', image, work + '/files'], check=True)
    else: subprocess.run(['mformat', '-C', '-i', image, '-f', '1440', '::'], check=True)
    m = None
    try:
        m = Machine(a, work, 'first', core, IMAGES[kind], 'cd e:\\SUB\ndrivegon')
        time.sleep(3)
        m.commands('BREAK', 'EXEC SAVESTATE test.sav')
        saved = m.counters()
        m.stop()
        if gone: os.remove(image)
        m = Machine(a, work, 'second', core, IMAGES[kind], '')
        time.sleep(3)
        m.commands('BREAK', 'EXEC LOADSTATE test.sav')
        loaded = m.counters()
        m.commands('EXEC RUN')
        time.sleep(2)
        m.commands('BREAK')
        later = m.counters()
        with open(os.path.join(work, 'second.log'), errors='replace') as f: told = 'Cannot restore drive D:' in f.read()
        good = saved[0] > 0 and loaded == saved and later[0] > loaded[0] and later[1] == 0 and told == gone
        return 'ok' if good else 'FAIL: saved %s, loaded %s, later %s, message %s' % (saved, loaded, later, told)
    except OSError as e:
        return 'FAIL: ' + str(e)
    finally:
        if m is not None: m.stop()

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--core', nargs='+', default=['normal', 'dynamic_x86', 'dynamic_rec', 'kvm'])
    a = p.parse_args()
    a.dosbox = os.path.abspath(a.dosbox)
    work, good = tempfile.mkdtemp(prefix='drivegone.'), True
    try:
        with concurrent.futures.ThreadPoolExecutor(4) as pool:
            jobs = [((core, kind, gone), pool.submit(test, a, os.path.join(work, '%s-%s-%d' % (core, kind, gone)), core, kind, gone))
                    for core in a.core for kind in IMAGES for gone in (False, True)]
            for (core, kind, gone), job in jobs:
                result = job.result()
                print('%s, %s image %s: %s' % (core, kind, 'gone' if gone else 'there', result))
                good = good and result == 'ok'
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print('PASSED' if good else 'FAILED')
    return 0 if good else 1

if __name__ == '__main__': sys.exit(main())
