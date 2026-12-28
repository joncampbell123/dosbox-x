#!/usr/bin/env python3
"""pcibios.py [--dosbox PATH]

Checks return values of the PCI BIOS, INT 1Ah AH=B1h, with PCIBIOS.COM (pcibios.asm, built with nasm). Exit status 0 if all
are right."""
import argparse, os, shutil, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
# AX, BX and the carry flag after each call of the program; None = not defined
EXPECT = (('installation check', 0x0001, 0x0210, 0),
          ('find the PIIX4 bridge', 0x0002, 0x0030, 0),
          ('find a device that is not there', 0x8602, None, 1),
          ('find vendor FFFFh, device FFFFh', 0x8302, None, 1),
          ('find vendor FFFFh, device 1234h', 0x8302, None, 1),
          ('special cycle (not supported)', 0x8106, None, 1),
          ('get interrupt routing (not supported)', 0x810E, None, 1),
          ('set interrupt (not supported)', 0x810F, None, 1),
          ('a function that does not exist', 0x817F, None, 1))

p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
a = p.parse_args()
work = tempfile.mkdtemp(prefix='pcibios.')
try:
    subprocess.run(['nasm', '-f', 'bin', '-o', work + '/PCIBIOS.COM', here + '/pcibios.asm'], check=True)
    with open(work + '/c.conf', 'w') as f:
        f.write('[dosbox]\nenable pci bus=true\npci isa bridge=piix4\n[midi]\nmpu401=none\nmididevice=none\n'
                '[autoexec]\nmount c .\nc:\npcibios > OUT.TXT\nexit\n')
    subprocess.run([os.path.abspath(a.dosbox), '-conf', 'c.conf', '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                    '-time-limit', '30'], cwd=work, env=dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy'),
                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    lines = []
    if os.path.exists(work + '/OUT.TXT'):
        with open(work + '/OUT.TXT') as f: lines = [[int(x, 16) for x in l.split()] for l in f if l.strip()]
finally:
    shutil.rmtree(work, ignore_errors=True)
bad = len(lines) != len(EXPECT)
if bad: print('%d results instead of %d' % (len(lines), len(EXPECT)))
for (name, *want), got in zip(EXPECT, lines):
    ok = len(got) == 3 and all(w is None or w == g for w, g in zip(want, got))
    bad = bad or not ok
    print('%-40s AX=%04X BX=%04X CF=%X %s' % ((name, *got) + (('ok' if ok else 'FAIL'),)))
print('FAILED' if bad else 'PASSED')
sys.exit(1 if bad else 0)
