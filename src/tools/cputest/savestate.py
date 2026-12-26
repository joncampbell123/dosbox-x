#!/usr/bin/env python3
"""savestate.py [--dosbox PATH] [--com FPUSTATE.COM] [--cputype TYPE] [CORE:CORE ...]

Saves a state of FPUSTATE.COM on one CPU core and loads it in another DOSBox-X that runs the other core.
Without arguments it does a list of core pairs, all at the same time. Prints a line for each, and exits with 0
if the x87 and SSE registers were right in all. Needs a DOSBox-X with the debugger. The helpers are
those of ../audiopci/apcitest.py. The work directory is deleted."""
import argparse, os, shutil, subprocess, sys, tempfile, threading, time

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'audiopci'))
import apcitest as ap

PAIRS = 'normal:normal normal:dynamic_x86 normal:dynamic_rec dynamic_x86:normal dynamic_x86:dynamic_x86 ' \
        'dynamic_rec:normal full:kvm normal:kvm kvm:normal kvm:kvm kvm:dynamic_x86 dynamic_x86:kvm'

def start(a, work, name, core, ctl, cmd):
    d = os.path.join(work, name)
    os.mkdir(d)
    conf = os.path.join(d, 'run.conf')
    with open(conf, 'w') as f:
        # the callback instructions in guest memory must be the same on all cores (KVM needs the INT3)
        f.write('[dosbox]\nmemsize=16\nmcp_server=%d\ndebugger headless=true\nsaveremark=false\nforceloadstate=true\n'
                '[midi]\nmpu401=none\nmididevice=none\n[dos]\nems=false\n'
                '[cpu]\ncore=%s\ncputype=%s\ncallback int3 prefix=true\ncycles=20000\n'
                '[autoexec]\nmount c "%s"\nc:\n%s\n' % (ctl.port, core, a.cputype, work, cmd))
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    with open(os.path.join(d, 'log'), 'w') as log:
        return subprocess.Popen([a.dosbox, '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch'],
                                cwd=d, env=env, stdout=log, stderr=subprocess.STDOUT)

def req(ctl, *what):
    for w in what:
        ok, lines = ctl.req(w)
        if not ok: raise IOError(w.split(' /')[0] + ' failed: ' + ' / '.join(lines)[:300])

def wait(what, seconds, message):
    t0 = time.time()
    while not what():
        if time.time() - t0 > seconds: raise IOError(message)
        time.sleep(0.05)

def test(a, work, first, second):
    shutil.copy(a.com, os.path.join(work, 'FPUSTATE.COM'))
    sav, out = os.path.join(work, 'x.sav'), os.path.join(work, 'OUT.TXT')
    procs = []
    try:
        ctl = ap.Control()
        procs.append(start(a, work, 'save', first, ctl, 'fpustate s > OUT.TXT'))
        ctl.accept(30)
        wait(lambda: os.path.exists(os.path.join(work, 'READY.TXT')), 20, 'the program did not start')
        time.sleep(0.7)
        req(ctl, 'BREAK', 'EXEC SAVESTATE ' + sav)
        procs[0].kill()
        procs[0].wait()
        if os.path.exists(out) and os.path.getsize(out): raise IOError('the program was done before the state was saved')
        ctl = ap.Control()
        procs.append(start(a, work, 'load', second, ctl, 'pause'))
        ctl.accept(30)
        time.sleep(1.5)
        req(ctl, 'BREAK', 'EXEC LOADSTATE ' + sav, 'EXEC RUN')
        read = lambda: open(out, 'rb').read().decode('latin-1') if os.path.exists(out) else ''
        wait(lambda: read().endswith('\n'), 20, 'no result after loading')
        return ' '.join(read().split())
    except Exception as e:
        return 'failed: %s' % e
    finally:
        for p in procs:
            if p.poll() is None:
                p.kill()
                p.wait()

def main():
    p = argparse.ArgumentParser()
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--com', default='FPUSTATE.COM')
    p.add_argument('--cputype', default='pentium_iii')
    p.add_argument('pairs', nargs='*')
    a = p.parse_args()
    a.dosbox = os.path.abspath(a.dosbox)
    results = {}
    with tempfile.TemporaryDirectory(prefix='cpustate.') as top:
        def run(n, pair):
            work = os.path.join(top, str(n))
            os.mkdir(work)
            results[pair] = test(a, work, *pair.split(':'))
        threads = [threading.Thread(target=run, args=x) for x in enumerate(a.pairs or PAIRS.split())]
        for t in threads: t.start()
        for t in threads: t.join()
    for pair, r in results.items(): print('%-24s %s' % (pair, r))
    return 0 if all(r.startswith('STATE ok') for r in results.values()) else 1

if __name__ == '__main__': sys.exit(main())
