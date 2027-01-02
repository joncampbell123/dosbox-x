#!/usr/bin/env python3
"""irqshare.py [--dosbox PATH] [--core CORE] [--irq N] [--savestate]

Builds irqshare.c with Open Watcom and runs it in DOSBox-X without a window, with an AC'97 and an HD Audio controller on
the same IRQ. Exit status 0 if the test passes. The helpers are those of ../audiopci/apcitest.py.

--savestate  save a state while both devices request the interrupt and load it when none does (needs the debugger)"""
import argparse, glob, os, shutil, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(HERE, '..', 'audiopci'))
import apcitest as ap

def build(work):
    env = dict(os.environ)
    w = env.setdefault('WATCOM', os.path.expanduser('~/src/open-watcom-v2/rel'))
    env['PATH'] = os.pathsep.join([os.path.join(w, d) for d in ('binl64', 'binl', 'binw')] + [env['PATH']])
    env.setdefault('INCLUDE', os.path.join(w, 'h'))
    shutil.copy(os.path.join(HERE, 'irqshare.c'), work)
    r = subprocess.run(['wcl386', '-q', '-bt=dos', '-l=causeway', 'irqshare.c', '-fe=irqshare.exe'], cwd=work, env=env, capture_output=True, text=True)
    if r.returncode != 0: sys.exit('build failed:\n' + r.stdout + r.stderr)

def find(work, name):
    return [f for f in os.listdir(work) if f.lower() == name]

def savestate(ctl, work, result):
    try:
        ctl.accept(60)
        sav = os.path.join(work, 'mid.sav')
        for marker, cmd in (('wait1.txt', 'SAVESTATE '), ('wait2.txt', 'LOADSTATE ')):
            t0 = time.time()
            while not find(work, marker):
                if time.time() - t0 > 40: raise IOError('no ' + marker)
                time.sleep(0.05)
            time.sleep(0.3)
            for c in ('BREAK', 'EXEC ' + cmd + sav, 'EXEC RUN'):
                good, lines = ctl.req(c)
                if not good: raise IOError(c + ' failed: ' + ' / '.join(lines))
                time.sleep(0.1)
        result.append('ok')
    except Exception as e:
        result.append('error: %s' % e)

def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[1])
    p.add_argument('--dosbox', default=os.path.join(ap.ROOT, 'src', 'dosbox-x'))
    p.add_argument('--core', default='auto')
    p.add_argument('--irq', type=int, default=11)
    p.add_argument('--savestate', action='store_true')
    a = p.parse_args()
    good = False
    with tempfile.TemporaryDirectory(prefix='irqshare.') as work:
        build(work)
        extra, result, th = '', [], None
        if a.savestate:
            ctl = ap.Control()
            extra = 'mcp_server=%d\ndebugger headless=true\n' % ctl.port
            th = threading.Thread(target=savestate, args=(ctl, work, result), daemon=True)
            th.start()
        conf = os.path.join(work, 'test.conf')
        with open(conf, 'w') as f:
            f.write('[dosbox]\nmachine=svga_s3\nmemsize=16\nenable pci bus=true\n%s[cpu]\ncore=%s\ncputype=pentium\ncycles=50000\n'
                    '[ac97]\ntype=ich\nirq=%d\n[hdaudio]\ntype=ich6\nirq=%d\n[sblaster]\nsbtype=none\noplmode=none\n'
                    '[midi]\nmpu401=none\nmididevice=none\n[autoexec]\nmount c "%s"\nc:\nirqshare\nexit\n' % (extra, a.core, a.irq, a.irq, work))
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        try:
            subprocess.run([a.dosbox, '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch'], cwd=work, env=env,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60)
            log = open(os.path.join(work, find(work, 'irqshare.log')[0])).read()
            print(log)
            good = log.rstrip().endswith('PASSED')
        except subprocess.TimeoutExpired:
            print('DOSBox-X did not finish')
        except IndexError:
            print('no log')
        if a.savestate:
            th.join(5)
            print('save state:', result)
            if result != ['ok']: good = False
    print('PASSED' if good else 'FAILED')
    return 0 if good else 1

if __name__ == '__main__':
    sys.exit(main())
