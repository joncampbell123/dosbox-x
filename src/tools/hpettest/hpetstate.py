#!/usr/bin/env python3
"""hpetstate.py [--dosbox PATH] [--core CORE ...]

Saves a state while HPETTEST.EXE s has the HPET running, and loads it in a new DOSBox-X. The interrupts have to go on with
the counter in both. Needs a DOSBox-X with the debugger, and Open Watcom (WATCOM, default ~/src/open-watcom-v2/rel)."""
import argparse, os, shutil, subprocess, sys, tempfile, threading, time

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'savestatetest'))
from tscjump import Machine

def test(a, work, core, cputype):
    shutil.copy(a.exe, work)
    state, first, second, hpet = os.path.join(work, 'test.sav'), None, None, 'acpi=2.0\nhpet=true\n'
    try:
        first = Machine(a, work, 'first', core, 'ctty com1\nhpettest s', hpet, cputype)
        first.wait('READY')
        time.sleep(3)
        first.commands('BREAK', 'EXEC SAVESTATE ' + state, 'EXEC RUN')
        second = Machine(a, work, 'second', core, '', hpet, cputype)
        time.sleep(2)
        second.commands('BREAK', 'EXEC LOADSTATE ' + state, 'EXEC RUN')
        ms = {'saved': first.wait('END'), 'loaded': second.wait('END')}
        # the program prints 14 times, the loaded one only what is left
        good = len(ms['saved']) == 14 and len(ms['loaded']) >= 8 and all(-3 <= int(j) <= 3 for l in ms.values() for j in l)
        return ('ok ' if good else 'FAIL ') + str(ms)
    except (OSError, ValueError) as e:
        return 'FAIL ' + str(e)
    finally:
        for m in (first, second):
            if m is not None: m.stop()

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--core', nargs='+', default=['kvm', 'dynamic_x86'])
    a = p.parse_args()
    a.dosbox, a.memsize = os.path.abspath(a.dosbox), 64
    work, results = tempfile.mkdtemp(prefix='hpetstate.'), {}
    try:
        w = os.environ.get('WATCOM', os.path.expanduser('~/src/open-watcom-v2/rel'))
        a.exe = os.path.join(work, 'HPETTEST.EXE')
        subprocess.run([os.path.join(w, 'binl64', 'wcl'), '-q', '-bt=dos', '-l=dos', '-ms', '-3', '-fe=' + a.exe, os.path.join(here, 'hpettest.c')],
                       env=dict(os.environ, WATCOM=w, INCLUDE=os.path.join(w, 'h'), PATH=os.path.join(w, 'binl64') + ':' + os.environ['PATH']), cwd=work, check=True)
        def run(core, cputype):
            d = os.path.join(work, core + '.' + cputype)
            os.mkdir(d)
            results[core + ' ' + cputype] = test(a, d, core, cputype)
        threads = [threading.Thread(target=run, args=(c, t)) for c in a.core for t in ('opteron', 'pentium_iii')]
        for t in threads: t.start()
        for t in threads: t.join()
    finally:
        shutil.rmtree(work, ignore_errors=True)
    for c in results: print('%s: %s' % (c, results[c]))
    good = all(r.startswith('ok') for r in results.values())
    print('PASSED' if good else 'FAILED')
    return 0 if good else 1

if __name__ == '__main__': sys.exit(main())
