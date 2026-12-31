#!/usr/bin/env python3
"""pcibios.py [--dosbox PATH] [--core CORE ...]

Checks the PCI BIOS with PCIBIOS.COM (pcibios.asm, built with nasm), through INT 1Ah and through the entry point for protected
mode, and that the setting turns the entry point off. Exit status 0 if all is right."""
import argparse, concurrent.futures, os, shutil, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
BOTH, REAL, PROT = 'RP', 'R', 'P'
ID = 0x71108086 # the PIIX4 bridge
# calls, AX, BX, ECX and the carry flag after the call; None = not defined or not checked
READS = (('installation check', BOTH, 0x0001, 0x0210, 0, 0),
         ('find the PIIX4 bridge', BOTH, 0x0002, 0x0030, None, 0),
         ('find a device that is not there', BOTH, 0x8602, None, None, 1),
         ('find vendor FFFFh, device FFFFh', BOTH, 0x8302, None, None, 1),
         ('find vendor FFFFh, device 1234h', BOTH, 0x8302, None, None, 1),
         ('find an ISA bridge by its class', BOTH, 0x0003, 0x0030, None, 0),
         ('find a class that is not there', BOTH, 0x8603, None, None, 1),
         ('special cycle (not supported)', BOTH, 0x8106, None, None, 1),
         ('read a byte', BOTH, 0x0008, 0x0030, 0x55555501, 0),
         ('read a word', BOTH, 0x0009, 0x0030, 0x55557110, 0),
         ('read a dword', BOTH, 0x000A, 0x0030, ID, 0),
         ('read an empty slot', BOTH, 0x000A, 0x00F8, 0xFFFFFFFF, 0),
         ('a function that does not exist', BOTH, 0x817F, None, None, 1))
WRITES = []
for size, ax, real, prot in (('byte', 0x000B, 0x8080808A, 0x80808005), ('word', 0x000C, 0x0B098005, 0x0A8B8005),
                             ('dword', 0x000D, 0x80808080, 0x0A0B8583)):
    for how, value in ((REAL, real), (PROT, prot)):
        WRITES += [('write a ' + size, how, ax, 0x0030, None, 0), ('read it back', BOTH, 0x000A, 0x0030, value, 0)]

def run(a, work, core, entry):
    d = os.path.join(work, '%s-%d' % (core, entry))
    os.mkdir(d)
    shutil.copy(work + '/PCIBIOS.COM', d)
    with open(d + '/c.conf', 'w') as f:
        f.write('[dosbox]\nenable pci bus=true\npci isa bridge=piix4\npci bios protected mode entry point=%s\n[cpu]\ncore=%s\n'
                'cputype=pentium\n[midi]\nmpu401=none\nmididevice=none\n[autoexec]\nmount c .\nc:\npcibios w > OUT.TXT\nexit\n'
                % ('true' if entry else 'false', core))
    try: # a triple fault restarts the machine and the program again and again
        subprocess.run([a.dosbox, '-conf', 'c.conf', '-nopromptquit', '-nopromptfolder', '-fastlaunch'], cwd=d, timeout=15,
                       env=dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy'),
                       stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except subprocess.TimeoutExpired: pass
    text = ''
    if os.path.exists(d + '/OUT.TXT'):
        with open(d + '/OUT.TXT') as f: text = f.read()
    errors, lines = [], [l.split() for l in text.split('\n') if l[:2] in ('R ', 'P ')]
    if ('There is none' in text) == entry: errors.append('entry point: %s' % text.split('\n')[0])
    want = [(e, how) for e in list(READS) + (WRITES if entry else [w for w in WRITES if w[1] != PROT])
            for how in e[1] if entry or how == REAL]
    if len(want) != len(lines): errors.append('%d results instead of %d' % (len(lines), len(want)))
    before = None
    for ((name, both, ax, bx, cx, cf), how), line in zip(want, lines):
        eax, ebx, ecx, edx, edi, carry, *esp = (int(x, 16) for x in line[1:])
        ok = line[0] == how and eax & 0xFFFF == ax and carry == cf and not any(esp)
        ok = ok and (bx is None or ebx == bx)
        if entry or name != 'read it back': ok = ok and (cx is None or ecx == cx)
        if both == BOTH and how == PROT: ok = ok and line[1:7] == before # the same as INT 1Ah
        if name == 'installation check': ok = ok and edx == 0x20494350 and (edi != 0) == entry
        before = line[1:7]
        if not ok: errors.append('%s: %s' % (name, ' '.join(line)))
    return errors

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--core', nargs='+', default=['normal', 'dynamic_x86', 'dynamic_rec', 'kvm'])
    a = p.parse_args()
    a.dosbox = os.path.abspath(a.dosbox)
    work, good = tempfile.mkdtemp(prefix='pcibios.'), True
    try:
        subprocess.run(['nasm', '-f', 'bin', '-o', work + '/PCIBIOS.COM', here + '/pcibios.asm'], check=True)
        with concurrent.futures.ThreadPoolExecutor(4) as pool:
            jobs = [(core, entry, pool.submit(run, a, work, core, entry)) for core in a.core for entry in (True, False)]
            for core, entry, job in jobs:
                errors = job.result()
                print('%s, entry point %s: %s' % (core, 'on' if entry else 'off', 'FAIL' if errors else 'ok'))
                for e in errors[:6]: print('    ' + e)
                good = good and not errors
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print('PASSED' if good else 'FAILED')
    return 0 if good else 1

if __name__ == '__main__': sys.exit(main())
