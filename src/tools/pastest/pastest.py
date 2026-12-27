#!/usr/bin/env python3
"""pastest.py [--dosbox PATH] [--type pas|pasplus|pas16] [--driver MVSOUND.SYS] [--core CORE] [--keep]

Runs pastest.c in DOSBox-X: the DOS driver of the Pro AudioSpectrum that is built into DOSBox-X, or Media Vision's.
The helpers are those of ../audiopci/apcitest.py.

--dosbox     the DOSBox-X binary (default: src/dosbox-x of this tree)
--type       the card, [sblaster] sbtype (default: pas16)
--driver     load this MVSOUND.SYS instead of the built-in driver
--options    options for it, such as "D:3 Q:7"
--irq, --dma [sblaster] pas irq and pas dma
--core       the CPU core (default: auto)
--exe        the built program; without it it is built with Open Watcom
--set        more lines for [sblaster], separated by ;
--keep       keep the work directory and print its path (it is deleted otherwise)

Exit status 0 if the test passes."""
import argparse, glob, os, shutil, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True  # no __pycache__ in the source tree
sys.path.insert(0, os.path.join(HERE, '..', 'audiopci'))
import apcitest as ap

def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[1])
    p.add_argument('--dosbox', default=os.path.join(ap.ROOT, 'src', 'dosbox-x'))
    p.add_argument('--type', default='pas16', choices=('pas', 'pasplus', 'pas16'))
    p.add_argument('--driver')
    p.add_argument('--options', default='')
    p.add_argument('--irq')
    p.add_argument('--dma')
    p.add_argument('--core', default='auto')
    p.add_argument('--exe')
    p.add_argument('--set', default='')
    p.add_argument('--timeout', type=int, default=60)
    p.add_argument('--keep', action='store_true')
    a = p.parse_args()
    ap.HERE = HERE      # build() copies the source from there
    work = tempfile.mkdtemp(prefix='pastest.')
    good = True
    try:
        if a.exe: shutil.copy(a.exe, os.path.join(work, 'pastest.exe'))
        else: ap.build(work, 'pastest.c', 'pastest.exe', False)
        load = ''
        if a.driver: load = 'device c:\\mvsound.sys %s\n' % a.options
        card = ''.join(l + '\n' for l in a.set.split(';') if l)
        if a.irq: card += 'pas irq=%s\n' % a.irq
        if a.dma: card += 'pas dma=%s\n' % a.dma
        runs = []
        for part in 'functions', 'device':      # both at once
            d = os.path.join(work, part)
            os.mkdir(d)
            shutil.copy(os.path.join(work, 'pastest.exe'), d)
            if a.driver: shutil.copy(a.driver, os.path.join(d, 'MVSOUND.SYS'))
            conf = os.path.join(d, 'test.conf')
            with open(conf, 'w') as f:
                f.write('[dosbox]\nmachine=svga_s3\nmemsize=16\ncaptures=%s\n'
                        '[cpu]\ncore=%s\ncputype=pentium\ncycles=20000\n'
                        '[sblaster]\nsbtype=%s\n%s'
                        '[midi]\nmpu401=none\nmididevice=none\n'
                        '[autoexec]\nmount c "%s"\nc:\n%spastest %s\nexit\n' % (d, a.core, a.type, card, d, load, part))
            env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
            o = open(os.path.join(d, 'dosbox.txt'), 'wb')
            runs.append((d, subprocess.Popen([a.dosbox, '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch'], cwd=d, env=env, stdout=o, stderr=o)))
        end = time.time() + a.timeout
        for d, proc in runs:
            try:
                proc.wait(max(1, end - time.time()))
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
                print('DOSBox-X did not finish')
            logs = glob.glob(os.path.join(d, '[Pp][Aa][Ss][Tt][Ee][Ss][Tt].[Ll][Oo][Gg]'))
            log = open(logs[0], errors='replace').read() if logs else '(no log)'
            print(log)
            if not log.rstrip().endswith('PASSED'): good = False
    finally:
        if a.keep: print('work directory:', work)
        else: shutil.rmtree(work, ignore_errors=True)
    print('PASSED' if good else 'FAILED')
    return 0 if good else 1

if __name__ == '__main__':
    sys.exit(main())
