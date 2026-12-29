#!/usr/bin/env python3
"""cdretry.py [--dosbox PATH] [--core CORE] [--keep]

The read error recovery page of the ATAPI CD-ROM drive with a bad sector (CDRETRY.EXE).
Needs Open Watcom (WATCOM, or ~/src/open-watcom-v2/rel) and genisoimage."""
import argparse, os, shutil, subprocess, sys, tempfile

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'mscdextest'))
from cdbad import make_cd

fails = """READ(10) bad: sense 3/11, sector +0
READ CD bad: sense 3/11, sector +0
READ(10) good: 2048 bytes, 13 13 13
"""
expected = """page 1 current: 0, 00 3
page 1 changeable: 0, 01 255
page 1 default: 0, 00 3
""" + fails + """set 00 100: 0
page 1 current: 0, 00 100
set 00 0: 0
time with 0 < 3 < 100 retries: yes
set 01 1: 0
page 1 current: 0, 01 1
READ(10) bad: 2048 bytes, 55 55 55
READ CD bad: 2352 bytes, 00 55 55
READ(10) good: 2048 bytes, 13 13 13
set 00 3: 0
""" + fails + """set 01 7: 0
page 1 after a reset: 0, 00 3
DONE
"""

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--core', default='auto')
    p.add_argument('--keep', action='store_true', help='keep the temporary directory')
    a = p.parse_args()
    work = tempfile.mkdtemp(prefix='cdretry.')
    try:
        watcom = os.path.expanduser(os.environ.get('WATCOM', '~/src/open-watcom-v2/rel'))
        env = dict(os.environ, WATCOM=watcom, INCLUDE=os.path.join(watcom, 'h'),
                   PATH=os.pathsep.join([os.path.join(watcom, 'binl64'), os.path.join(watcom, 'binl'), os.environ['PATH']]))
        subprocess.run(['wcl', '-bt=dos', '-ml', '-q', os.path.join(here, 'cdretry.c')], cwd=work, env=env, check=True)
        bad = make_cd(work)[0] + 2
        conf = os.path.join(work, 'dosbox.conf')
        with open(conf, 'w') as f:
            f.write('[dosbox]\nmemsize=16\n[cpu]\ncore=%s\ncputype=pentium\n[midi]\nmpu401=none\nmididevice=none\n'
                    '[ide, secondary]\ncd-rom instant mode=false\n[autoexec]\nimgmount d "%s" -t cdrom -ide 2m\n'
                    'mount c "%s"\nc:\ncdretry %d > OUT.TXT\nexit\n' % (a.core, os.path.join(work, 'cd.cue'), work, bad))
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        with open(os.path.join(work, 'log'), 'w') as log:
            subprocess.run([os.path.abspath(a.dosbox), '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                            '-time-limit', '45'], cwd=work, env=env, stdout=log, stderr=log, timeout=80)
        out = ''
        if os.path.exists(os.path.join(work, 'OUT.TXT')):
            with open(os.path.join(work, 'OUT.TXT')) as f: out = f.read()
        want, got = expected.splitlines(), out.splitlines()
        for i, w in enumerate(want):
            g = got[i] if i < len(got) else 'nothing'
            print(w if g == w else '%s   <- should be: %s' % (g, w))
        print('PASSED' if want == got else 'FAILED')
        return 0 if want == got else 1
    finally:
        if a.keep: print(work)
        else: shutil.rmtree(work, ignore_errors=True)

if __name__ == '__main__': sys.exit(main())
