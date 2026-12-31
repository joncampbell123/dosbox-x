#!/usr/bin/env python3
"""savestatetest.py [--dosbox PATH] [--core CORE ...] [--what XY ...] [--extra LINES] [--pc98] [--keep]

Saves and loads a state at random times while a DOS program reads the DOS time or waits for
a key (see README.md). Needs a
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
        f.write('[dosbox]\nmachine=%s\nmemsize=8\ncaptures=%s\nmcp_server=%d\ndebugger headless=true\n[cpu]\ncore=%s\ncputype=pentium\n'
                'cycles=20000\n[midi]\nmpu401=none\nmididevice=none\n[sblaster]\nsbtype=none\n'
                '%s\n[dosbox]\nforceloadstate=%s\n[autoexec]\nmount c "%s"\nc:\n%s\n' %
                ('pc98' if a.pc98 else 'svga_s3', d, ctl.port, core, a.extra.replace('\\n', '\n'), 'true' if letter in ('wP', 'wB') else 'false', d, '' if letter == 'wP' else 'boot boot.img' if letter == 'wB' else
                 'savestat ' + letter.replace('P', 'd').replace('B', 'd') + (' 9' if a.pc98 else '') + '\nexit'))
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

def test(a, d, core, what):
    os.mkdir(d)
    shutil.copy(a.exe, os.path.join(d, 'SAVESTAT.EXE'))
    with open(os.path.join(d, 'boot.img'), 'wb') as f: # another "system": STI, HLT, JMP to the HLT
        f.write((b'\xFB\xF4\xEB\xFD' + bytes(506) + b'\x55\xAA').ljust(1474560, b'\0'))
    sav, proc = os.path.join(d, 'test.sav'), None
    try:
        ctl, proc = machine(a, d, core, what)
        wait_for(d, 'save.now', proc)
        if what[2:] == 'i': # stop at the breakpoint, in the middle of the call
            with open([os.path.join(d, f) for f in os.listdir(d) if f.lower() == 'addr.txt'][0]) as f: addr = f.read().strip()
            commands(ctl, 'BREAK', 'EXEC BP ' + addr, 'EXEC RUN')
            end = time.time() + 5
            while True:
                ok, lines = ctl.req('EXEC SAVESTATE ' + sav)
                if ok: break
                if time.time() > end: raise IOError('no stop at the breakpoint')
                time.sleep(0.01)
            if what[0] == 'o':
                if 'only in the same call' not in ' '.join(lines): raise IOError('SAVESTATE says nothing about the call')
                commands(ctl, 'EXEC LOADSTATE ' + sav) # here it fits
            commands(ctl, 'EXEC BPDEL *', 'EXEC RUN')
        else:
            commands(ctl, 'BREAK', 'EXEC SAVESTATE ' + sav, 'EXEC RUN')
        wait_for(d, 'load.now', proc)
        if what[0] == 'o':
            commands(ctl, 'BREAK')
            if ctl.req('EXEC LOADSTATE ' + sav)[0]: raise IOError('the state was loaded where it does not fit')
            commands(ctl, 'EXEC RUN')
            time.sleep(0.5)
            if proc.poll() is not None: raise IOError('ended')
            return 'ok'
        commands(ctl, 'BREAK', 'EXEC LOADSTATE ' + sav, 'EXEC RUN')
        ends(d, proc)
        ctl, proc = machine(a, d, core, 'w' + what[1:2])
        if what[1] in 'PB': # at the DOS prompt, which has to stay after the program. Or in another system
            time.sleep(2)
            commands(ctl, 'BREAK')
            ok, lines = ctl.req('EXEC LOADSTATE ' + sav)
            if not ok: raise IOError('LOADSTATE failed: ' + ' / '.join(lines)[:200])
            if ('resets the machine' in ' '.join(lines)) != (what[1] == 'B'): raise IOError('LOADSTATE: ' + ' / '.join(lines)[:200])
            commands(ctl, 'EXEC RUN')
            wait_for(d, 'end.now', proc)
            time.sleep(0.5)
            if proc.poll() is not None: raise IOError('the DOS prompt is gone')
            with open(os.path.join(d, 'w' + what[1] + '.log'), errors='replace') as f:
                if 'may not continue correctly' in f.read(): raise IOError('the log warns, but all is well')
            return 'ok'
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
    p.add_argument('--what', nargs='+', help='default: a dozen that cover all')
    p.add_argument('--pc98', action='store_true')
    p.add_argument('--extra', default='', help='more lines for the configuration, \\n between them')
    p.add_argument('--keep', action='store_true')
    a = p.parse_args()
    a.dosbox = os.path.abspath(a.dosbox)
    if not a.what: a.what = ['dd', 'dd', 'd8', '8d', '3a', 'a3', '1c', 'c1', 'pd', '8p', 'bp', 'pb', '8di', 'd8i', 'pbi', 'dP', 'dB', '8B', 'ss', 's8', 'ds'] + (['ed', '8e', 'fd', 'gdi'] if a.pc98 else ['odi', 'kk'])
    work = tempfile.mkdtemp(prefix='savestatetest.')
    good = True
    try:
        watcom = os.path.expanduser(os.environ.get('WATCOM', '~/src/open-watcom-v2/rel'))
        env = dict(os.environ, WATCOM=watcom, INCLUDE=os.path.join(watcom, 'h'),
                   PATH=os.pathsep.join([os.path.join(watcom, 'binl64'), os.path.join(watcom, 'binl'), os.environ['PATH']]))
        subprocess.run(['wcl', '-bt=dos', '-ml', '-q', os.path.join(here, 'savestat.c')], cwd=work, env=env, check=True)
        a.exe = os.path.join(work, 'savestat.exe')
        jobs = [(c, i) for c in a.core for i in range(len(a.what))]
        for start in range(0, len(jobs), 4): # four at a time
            results = {}
            def run(job):
                results[job] = test(a, os.path.join(work, '%s%d' % job), job[0], a.what[job[1]])
            threads = [threading.Thread(target=run, args=(j,)) for j in jobs[start:start + 4]]
            for t in threads: t.start()
            for t in threads: t.join()
            for j in jobs[start:start + 4]:
                r = results.get(j, 'FAIL')
                print('%s %s: %s' % (j[0], a.what[j[1]], r), flush=True)
                if r != 'ok': good = False
    finally:
        if a.keep: print('work directory:', work)
        else: shutil.rmtree(work, ignore_errors=True)
    print('PASSED' if good else 'FAILED')
    return 0 if good else 1

if __name__ == '__main__': sys.exit(main())
