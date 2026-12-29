#!/usr/bin/env python3
"""tscjump.py [--dosbox PATH] [--core CORE ...] [--memsize MB]

The guest must not see the time that saving and loading a state take: TSCJUMP.COM compares the time stamp counter with the
BIOS timer, in the session that saves the state and in a new one that loads it. Its output goes to COM1 (CTTY), a handle
that has to work after loading, too. Needs a DOSBox-X with the debugger, and nasm."""
import argparse, os, shutil, subprocess, sys, tempfile, threading, time

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'audiopci'))
import apcitest as ap

class Machine:
    def __init__(self, a, work, name, core, autoexec, dosbox='', cputype='pentium_iii'):
        self.out, self.ctl = os.path.join(work, name + '.txt'), ap.Control()
        conf = os.path.join(work, name + '.conf')
        with open(conf, 'w') as f:
            f.write('[dosbox]\n%smemsize=%d\nmcp_server=%d\ndebugger headless=true\nforceloadstate=true\n[midi]\nmpu401=none\n'
                    'mididevice=none\n[serial]\nserial1=file file:%s\n[cpu]\ncore=%s\ncputype=%s\ncycles=max\n'
                    '[autoexec]\nmount c "%s"\nc:\n%s\n' % (dosbox, a.memsize, self.ctl.port, self.out, core, cputype, work, autoexec))
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        with open(os.path.join(work, name + '.log'), 'w') as log:
            self.proc = subprocess.Popen([a.dosbox, '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch'],
                                         cwd=work, env=env, stdout=log, stderr=log)
        self.ctl.accept(20)

    def commands(self, *what):
        for w in what:
            ok, lines = self.ctl.req(w)
            if not ok: raise IOError(w + ' failed: ' + ' / '.join(lines)[:200])

    def wait(self, word):
        end, text = time.time() + 30, ''
        while word not in text:
            if time.time() > end: raise IOError('no %s, only %r' % (word, text[:200]))
            time.sleep(0.05)
            if os.path.exists(self.out):
                with open(self.out, errors='replace') as f: text = f.read()
        return text.split('READY')[-1].split('END')[0].split()

    def stop(self):
        self.proc.kill()
        self.proc.wait()

def test(a, work, core):
    os.mkdir(work)
    subprocess.run(['nasm', '-f', 'bin', '-o', os.path.join(work, 'TSCJUMP.COM'), os.path.join(here, 'tscjump.asm')], check=True)
    state, first, second = os.path.join(work, 'test.sav'), None, None
    try:
        first = Machine(a, work, 'first', core, 'ctty com1\ntscjump')
        first.wait('READY')
        time.sleep(3)
        first.commands('BREAK', 'EXEC SAVESTATE ' + state, 'EXEC RUN')
        second = Machine(a, work, 'second', core, '')
        time.sleep(2)
        second.commands('BREAK', 'EXEC LOADSTATE ' + state, 'EXEC RUN')
        jumps = {'saved': first.wait('END'), 'loaded': second.wait('END')}
        # the stop in the debugger before the command counts
        good = all(j != 'BACK' and int(j) < 250 for l in jumps.values() for j in l)
        return ('ok ' if good else 'FAIL ') + str(jumps)
    except OSError as e:
        return 'FAIL ' + str(e)
    finally:
        for m in (first, second):
            if m is not None: m.stop()

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--core', nargs='+', default=['kvm', 'dynamic_x86'])
    p.add_argument('--memsize', type=int, default=1000)
    a = p.parse_args()
    a.dosbox = os.path.abspath(a.dosbox)
    work, results = tempfile.mkdtemp(prefix='tscjump.'), {}
    try:
        def run(core): results[core] = test(a, os.path.join(work, core), core)
        threads = [threading.Thread(target=run, args=(c,)) for c in a.core]
        for t in threads: t.start()
        for t in threads: t.join()
    finally:
        shutil.rmtree(work, ignore_errors=True)
    for c in a.core: print('%s: %s' % (c, results.get(c, 'FAIL')))
    good = all(results.get(c, '').startswith('ok') for c in a.core)
    print('PASSED' if good else 'FAILED')
    return 0 if good else 1

if __name__ == '__main__': sys.exit(main())
