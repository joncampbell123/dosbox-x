#!/usr/bin/env python3
"""savestatetest.py [--dosbox PATH] [--core CORE ...] [--runs N] [--keep]

Saves and loads a state at random times while a DOS program reads the DOS time all the time (see README.md). Needs a
DOSBox-X with the debugger, and Open Watcom (WATCOM). The helpers are those of ../audiopci/apcitest.py."""
import argparse, os, random, shutil, subprocess, sys, tempfile, threading, time

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'audiopci'))
import apcitest as ap

def machine(a, d, core, letter):
    ctl = ap.Control()
    conf = os.path.join(d, letter + '.conf')
    with open(conf, 'w') as f:
        f.write('[dosbox]\nmemsize=8\ncaptures=%s\nmcp_server=%d\ndebugger headless=true\n[cpu]\ncore=%s\ncputype=pentium\n'
                'cycles=20000\n[midi]\nmpu401=none\nmididevice=none\n[sblaster]\nsbtype=none\n'
                '[autoexec]\nmount c "%s"\nc:\nsavestat %s\nexit\n' % (d, ctl.port, core, d, letter))
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    with open(os.path.join(d, letter + '.log'), 'w') as log:
        proc = subprocess.Popen([a.dosbox, '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch'],
                                cwd=d, env=env, stdout=log, stderr=log)
    ctl.accept(20)
    return ctl, proc

def wait_for(d, name, proc):
    end = time.time() + 20
    while not any(f.lower() == name for f in os.listdir(d)):
        if time.time() > end or proc.poll() is not None: raise IOError('no ' + name)
        time.sleep(0.01)
    time.sleep(random.uniform(0.05, 0.4))

def commands(ctl, *what):
    for w in what:
        ok, lines = ctl.req(w)
        if not ok: raise IOError(w + ' failed: ' + ' / '.join(lines)[:200])

def ends(d, proc):
    """the program goes on where the state was saved, and DOS after it"""
    try: proc.wait(12)
    except subprocess.TimeoutExpired: raise IOError('does not come back to the DOS prompt')
    end = [f for f in os.listdir(d) if f.lower() == 'end.now']
    if not end: raise IOError('the program ended early')
    os.remove(os.path.join(d, end[0]))

def test(a, d, core, key):
    os.mkdir(d)
    shutil.copy(a.exe, os.path.join(d, 'SAVESTAT.EXE'))
    sav, proc = os.path.join(d, 'test.sav'), None
    try:
        ctl, proc = machine(a, d, core, 'k' if key else 's')
        wait_for(d, 'save.now', proc)
        if key: # the call never ends: BREAK must not wait for it, and the state must load while it waits
            t = time.time()
            commands(ctl, 'BREAK')
            t = time.time() - t
            if t > 2: raise IOError('BREAK took %.1f s' % t)
            commands(ctl, 'EXEC SAVESTATE ' + sav, 'EXEC LOADSTATE ' + sav, 'EXEC RUN')
            time.sleep(0.5)
            if proc.poll() is not None: raise IOError('ended')
            return 'ok'
        commands(ctl, 'BREAK', 'EXEC SAVESTATE ' + sav, 'EXEC RUN')
        wait_for(d, 'load.now', proc)
        commands(ctl, 'BREAK', 'EXEC LOADSTATE ' + sav, 'EXEC RUN')
        ends(d, proc)
        ctl, proc = machine(a, d, core, 'w')
        wait_for(d, 'wait.now', proc)
        commands(ctl, 'BREAK', 'EXEC LOADSTATE ' + sav, 'EXEC RUN')
        ends(d, proc)
        return 'ok'
    except OSError as e:
        return 'FAIL ' + str(e)
    finally:
        if proc is not None and proc.poll() is None:
            proc.kill()
            proc.wait()

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--core', nargs='+', default=['kvm', 'normal', 'dynamic_x86'])
    p.add_argument('--runs', type=int, default=4)
    p.add_argument('--keep', action='store_true')
    a = p.parse_args()
    a.dosbox = os.path.abspath(a.dosbox)
    work = tempfile.mkdtemp(prefix='savestatetest.')
    good = True
    try:
        watcom = os.path.expanduser(os.environ.get('WATCOM', '~/src/open-watcom-v2/rel'))
        env = dict(os.environ, WATCOM=watcom, INCLUDE=os.path.join(watcom, 'h'),
                   PATH=os.pathsep.join([os.path.join(watcom, 'binl64'), os.path.join(watcom, 'binl'), os.environ['PATH']]))
        subprocess.run(['wcl', '-bt=dos', '-ml', '-q', os.path.join(here, 'savestat.c')], cwd=work, env=env, check=True)
        a.exe = os.path.join(work, 'savestat.exe')
        jobs = [(c, i) for c in a.core for i in range(a.runs + 1)] # the last one is the key test
        for start in range(0, len(jobs), 4): # four at a time
            results = {}
            def run(job):
                results[job] = test(a, os.path.join(work, '%s%d' % job), job[0], job[1] == a.runs)
            threads = [threading.Thread(target=run, args=(j,)) for j in jobs[start:start + 4]]
            for t in threads: t.start()
            for t in threads: t.join()
            for j in jobs[start:start + 4]:
                r = results.get(j, 'FAIL')
                print('%s %s: %s' % (j[0], 'key' if j[1] == a.runs else j[1] + 1, r), flush=True)
                if r != 'ok': good = False
    finally:
        if a.keep: print('work directory:', work)
        else: shutil.rmtree(work, ignore_errors=True)
    print('PASSED' if good else 'FAILED')
    return 0 if good else 1

if __name__ == '__main__': sys.exit(main())
