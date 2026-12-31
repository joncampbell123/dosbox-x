#!/usr/bin/env python3
"""floppytype.py [--dosbox PATH]

Checks the drive type, geometry and parameter table of drive A: (INT 13h AH=08h, CMOS) with disks of several sizes in it.
Needs nasm."""
import argparse, os, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
# size in KB: type, sectors and last cylinder of the disk, sectors in the table (those of the drive for 1.44 MB drives)
DISKS = {360: (1, 9, 39, 9), 1200: (2, 15, 79, 15), 640: (4, 8, 79, 18), 720: (4, 9, 79, 18), 1440: (4, 18, 79, 18),
         1680: (4, 21, 79, 21), 2880: (6, 36, 79, 36), 0: (4, 18, 79, 18)} # 0: no disk in the drive

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--dosbox', default=os.path.join(here, '../../dosbox-x'))
    args = ap.parse_args()
    bad = 0
    with tempfile.TemporaryDirectory(prefix='floppytype-') as work:
        subprocess.run(['nasm', '-f', 'bin', '-o', os.path.join(work, 'FDTYPE.COM'), os.path.join(here, 'fdtype.asm')], check=True)
        lines = ['mount c .', 'c:']
        for size in DISKS:
            if size:
                with open(os.path.join(work, 'D%d.IMG' % size), 'wb') as f: f.truncate(size * 1024)
            lines += ['imgmount 0 %s -t floppy -fs none' % ('D%d.IMG' % size if size else 'empty'), 'FDTYPE > %d.TXT' % size, 'imgmount -u 0']
        with open(os.path.join(work, 'c.conf'), 'w') as f:
            f.write('[midi]\nmpu401=none\nmididevice=none\n[fdc, primary]\nenable=true\n[autoexec]\n%s\nexit\n' % '\n'.join(lines))
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        with open(os.path.join(work, 'log'), 'wb') as log:
            subprocess.run([os.path.abspath(args.dosbox), '-conf', 'c.conf', '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                            '-time-limit', '60'], cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=100)
        for size, want in DISKS.items():
            try:
                with open(os.path.join(work, '%d.TXT' % size)) as f: got = tuple(int(x, 16) for x in f.read().split())
            except (OSError, ValueError): got = None
            want += (want[0] << 4,)
            ok = got == want
            bad += not ok
            print('%-8s %s' % ('%d KB' % size if size else 'no disk', 'ok' if ok else 'WRONG: %s, expected %s' % (got, want)))
    print('PASSED' if not bad else '%d FAILED' % bad)
    return bad != 0

if __name__ == '__main__': sys.exit(main())
