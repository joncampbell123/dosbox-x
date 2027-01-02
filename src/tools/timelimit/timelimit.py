#!/usr/bin/env python3
"""timelimit.py [--dosbox PATH] [--core CORE ...]

Checks that -time-limit ends DOSBox-X in time, also if the guest restarts all the time or a save state is loaded. Needs a
DOSBox-X with the debugger, and nasm. Exit status 0 if all is right."""
import argparse, concurrent.futures, os, shutil, subprocess, sys, tempfile, time

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'audiopci'))
import apcitest as ap

LIMIT = 10
# name, program, a state of this age is loaded after so many seconds
CASES = (('normal', '', None), ('restarts', 'reboot', None), ('older state', '', (14, 3)), ('younger state', '', (2, 7)))

class Machine:
    def __init__(self, a, work, name, core, run, limit):
        self.ctl = ap.Control()
        with open(os.path.join(work, name + '.conf'), 'w') as f:
            f.write('[dosbox]\nmemsize=16\nmcp_server=%d\ndebugger headless=true\nforceloadstate=true\n[midi]\nmpu401=none\n'
                    'mididevice=none\n[cpu]\ncore=%s\ncycles=20000\n[autoexec]\nmount c .\nc:\n%s\n' % (self.ctl.port, core, run))
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        self.start = time.time()
        with open(os.path.join(work, name + '.log'), 'w') as log:
            self.proc = subprocess.Popen([a.dosbox, '-conf', name + '.conf', '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                                          '-time-limit', str(limit)], cwd=work, env=env, stdout=log, stderr=log)
        self.ctl.accept(20)

    def commands(self, *what):
        for w in what:
            ok, lines = self.ctl.req(w)
            if not ok: raise IOError(w + ' failed: ' + ' / '.join(lines)[:200])

    def stop(self):
        self.proc.kill()
        self.proc.wait()

def test(a, work, core, run, state):
    os.mkdir(work)
    subprocess.run(['nasm', '-f', 'bin', '-o', work + '/REBOOT.COM', os.path.join(here, 'reboot.asm')], check=True)
    m = None
    try:
        if state:
            m = Machine(a, work, 'first', core, run, 60)
            time.sleep(state[0])
            m.commands('BREAK', 'EXEC SAVESTATE test.sav')
            m.stop()
        m = Machine(a, work, 'test', core, run, LIMIT)
        if state:
            time.sleep(state[1])
            m.commands('BREAK', 'EXEC LOADSTATE test.sav', 'EXEC RUN')
        m.proc.wait(LIMIT * 2 - (time.time() - m.start))
        t = time.time() - m.start
        return ('ok' if LIMIT - 1 < t < LIMIT + 3 else 'FAIL') + ', ended after %.1f seconds' % t
    except subprocess.TimeoutExpired:
        return 'FAIL, still running after %d seconds' % (LIMIT * 2)
    except OSError as e:
        return 'FAIL, ' + str(e)
    finally:
        if m is not None: m.stop()

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--core', nargs='+', default=['normal', 'kvm'])
    a = p.parse_args()
    a.dosbox = os.path.abspath(a.dosbox)
    work, good = tempfile.mkdtemp(prefix='timelimit.'), True
    try:
        with concurrent.futures.ThreadPoolExecutor(4) as pool:
            jobs = [(core, name, pool.submit(test, a, os.path.join(work, core + '-' + name.replace(' ', '-')), core, run, state))
                    for core in a.core for name, run, state in CASES]
            for core, name, job in jobs:
                result = job.result()
                print('%s, %s: %s' % (core, name, result))
                good = good and result.startswith('ok')
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print('PASSED' if good else 'FAILED')
    return 0 if good else 1

if __name__ == '__main__': sys.exit(main())
