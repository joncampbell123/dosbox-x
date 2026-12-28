#!/usr/bin/env python3
"""cdswap.py [--dosbox PATH] [--core CORE] [--keep]

The guest has to notice that the image in a CD-ROM drive without a drive letter was replaced (CDSWAP.EXE), on IDE and SCSI.
Needs Open Watcom (WATCOM, or ~/src/open-watcom-v2/rel)."""
import argparse, os, shutil, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
expected = ''.join(d + ': sense 0/00, disc 1\nreplaced: sense 6/28\n' + d + ': sense 0/00, disc 2\nreplaced: sense 6/28\n' +
                   d + ': sense 0/00, disc 1\nthen: sense 0/00\nlocked, replaced, eject: sense 0/00\n' + d +
                   ': sense 0/00, disc 2\nsecond eject: sense 0/00\nthen: sense 2/3A\n' for d in ('IDE', 'SCSI')) + 'DONE\n'

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--core', default='auto')
    p.add_argument('--keep', action='store_true', help='keep the temporary directory')
    a = p.parse_args()
    work = tempfile.mkdtemp(prefix='cdswap.')
    try:
        watcom = os.path.expanduser(os.environ.get('WATCOM', '~/src/open-watcom-v2/rel'))
        env = dict(os.environ, WATCOM=watcom, INCLUDE=os.path.join(watcom, 'h'),
                   PATH=os.pathsep.join([os.path.join(watcom, 'binl64'), os.path.join(watcom, 'binl'), os.environ['PATH']]))
        subprocess.run(['wcl', '-bt=dos', '-ml', '-3', '-q', os.path.join(here, 'cdswap.c')], cwd=work, env=env, check=True)
        for n in (1, 2):
            data = bytearray(bytes([n]) * (2048 * 300))
            data[16 * 2048:16 * 2048 + 7] = b'\1CD001\1' # a volume descriptor, IMGMOUNT looks for it
            with open(os.path.join(work, 'cd%d.iso' % n), 'wb') as f: f.write(data)
        conf = os.path.join(work, 'dosbox.conf')
        with open(conf, 'w') as f:
            f.write('[dosbox]\nmemsize=16\n[cpu]\ncore=%s\ncputype=pentium\n[midi]\nmpu401=none\nmididevice=none\n'
                    '[scsi]\ntype=aha1542b\n[autoexec]\nmount c "%s"\nc:\nimgmount :ide:2m cd1.iso -t iso\n'
                    'imgmount :scsi:3 cd1.iso -t iso\ncdswap > OUT.TXT\nexit\n' % (a.core, work))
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
