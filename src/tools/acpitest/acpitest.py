#!/usr/bin/env python3
"""acpitest.py [--dosbox PATH] [--core CORE ...] [--keep]

ACPITEST.COM with the ACPI settings of [dosbox] (acpi sci irq, acpi iobase, acpi rsd ptr location, acpi reserved size):
all checks have to be OK, and everything where the setting says. Then states that are loaded with the same and with
another "acpi iobase". Needs nasm and a DOSBox-X with the debugger."""
import argparse, os, re, shutil, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'audiopci'))
import apcitest as ap

APIC = '\n[cpu]\ncputype=opteron' # the only table that it adds is the MADT
PCI = '[ide, primary]\npci bus master=piix4\n'
# settings, then irq, ports, KB of the tables, EBDA, and if a message has to say that a value cannot be used
TESTS = [
    ('acpi=1.0b', 9, 0x820, 256, False, False),
    ('acpi=2.0c', 9, 0x820, 256, False, False),
    ('acpi=3.0', 9, 0x820, 256, False, False),
    ('acpi=3.0a\nacpi sci irq=11', 11, 0x820, 256, False, False),
    ('acpi=3.0b\nacpi rsd ptr location=ebda', 9, 0x820, 256, True, False),
    ('acpi=4.0', 9, 0x820, 256, False, False),
    ('acpi=4.0a' + APIC, 9, 0x820, 256, False, False),
    ('acpi=5.0', 9, 0x820, 256, False, False),
    ('acpi=5.0a' + APIC, 9, 0x820, 256, False, False),
    ('acpi=6.0', 9, 0x820, 256, False, False),
    ('acpi=6.0' + APIC, 9, 0x820, 256, False, False),
    ('acpi=2.0c' + APIC, 9, 0x820, 256, False, False),
    ('acpi=3.0b' + APIC, 9, 0x820, 256, False, False),
    ('acpi=1.0b\nacpi sci irq=10', 10, 0x820, 256, False, False),
    ('acpi=2.0c\nacpi sci irq=11\nacpi iobase=b000', 11, 0xB000, 256, False, False),
    ('acpi=1.0b\nacpi iobase=1000\nacpi rsd ptr location=ebda', 9, 0x1000, 256, True, False),
    ('acpi=2.0c\nacpi rsd ptr location=ebda\nacpi reserved size=64', 9, 0x820, 64, True, False),
    ('acpi=2.0c\nacpi rsd ptr location=bios\nacpi reserved size=8192', 9, 0x820, 8192, False, False),
    ('acpi=1.0b\nacpi reserved size=600', 9, 0x820, 1024, False, True),
    ('acpi=1.0b\nacpi sci irq=5', 9, 0x820, 256, False, True),
    ('acpi=1.0b\nacpi iobase=1200', 9, 0x820, 256, False, True),
    ('acpi=1.0b\nacpi iobase=ce0', 9, 0x820, 256, False, True),
    ('acpi=2.0c\ndos mem limit=600\nacpi rsd ptr location=ebda\nenable pci bus=false', 9, 0x820, 256, True, False),
    ('acpi=1.0b\nacpi iobase=c000\n[sblaster]\nsbtype=none\n[ac97]\ntype=ich\niobase=c000', 9, None, 256, False, None),
]

# revisions of the FACP and the MADT, IAPC_BOOT_ARCH, version of the FACS. IAPC_BOOT_ARCH bit 3 (no message signaled interrupts) is new in 3.0a
REVISIONS = {
    '1.0': (1, 1, 0, 0), '1.0b': (1, 1, 0, 0), '2.0': (3, 1, 3, 1), '2.0c': (3, 1, 3, 1),
    '3.0': (4, 2, 3, 1), '3.0a': (4, 2, 11, 1), '3.0b': (4, 2, 11, 1), '4.0': (4, 3, 11, 2), '4.0a': (4, 3, 11, 2),
    '5.0': (5, 3, 11, 2), '5.0a': (5, 3, 11, 2), '6.0': (6, 3, 11, 2),
}

def start(a, d, core, settings, command, control=False):
    os.makedirs(d, exist_ok=True)
    shutil.copy(a.com, os.path.join(d, 'ACPITEST.COM'))
    ctl = ap.Control() if control else None
    with open(os.path.join(d, 'dosbox.conf'), 'w') as f:
        f.write('[log]\nmisc=debug\n[midi]\nmpu401=none\nmididevice=none\n[cpu]\ncore=%s\ncputype=pentium_ii\ncycles=%s\n[autoexec]\nmount c "%s"\nc:\n%s\nexit\n'
                '[dosbox]\nmemsize=32\n%s\n%s\n' % (core, 'max' if core == 'kvm' else '50000', d, command, 'mcp_server=%d\ndebugger headless=true' % ctl.port if ctl else '', settings))
    with open(os.path.join(d, 'log'), 'w') as log:
        proc = subprocess.Popen([os.path.abspath(a.dosbox), '-conf', 'dosbox.conf', '-nopromptquit', '-nopromptfolder', '-fastlaunch', '-time-limit', '50'],
                                cwd=d, env=dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy'), stdout=log, stderr=log)
    if ctl: ctl.accept(20)
    return ctl, proc

def text(d, name):
    for f in os.listdir(d):
        if f.lower() == name.lower():
            with open(os.path.join(d, f), encoding='latin1') as h: return h.read()
    return ''

def check(out, want_lines):
    lines = [l for l in out.splitlines() if ': ' in l and not l.startswith('Setup')]
    bad = [l for l in lines if not l.endswith('OK')]
    if len(lines) < want_lines: bad.append('only %d lines' % len(lines))
    return bad

def run(a, d, core, test):
    settings, irq, ports, kb, ebda, message = test
    p = start(a, d, core, settings, 'acpitest > OUT.TXT')[1]
    try: p.wait(60)
    finally:
        if p.poll() is None: p.kill()
    out, log = text(d, 'OUT.TXT'), text(d, 'log')
    bad = check(out, 14)
    m = re.search(r'Setup: (.*)', out)
    v = {k: int(x, 16) for l in out.splitlines() if l.startswith('Setup: ') for k, x in re.findall(r'(\w+)=([0-9A-F]{8})', l)}
    if len(v) < 11: return bad + ['no setup line']
    if ports is None: # the default if a card has the ports
        ports = 0x820
    if v['irq'] != irq: bad.append('IRQ %d' % v['irq'])
    if v['ports'] != ports: bad.append('ports %x' % v['ports'])
    if v['rsdt'] != 0xFFFF0000 - 0x4000: bad.append('RSDT at %x' % v['rsdt'])
    if 'Setting up version' in log and ('at 0x%x-' % (0xFFFF0000 - (kb << 10))) not in log: bad.append('not %d KB' % kb)
    version = re.match(r'acpi=(\S+)', settings).group(1)
    facp, madt, boot, facs = REVISIONS[version]
    want = (facp, madt if APIC in settings else 0, boot, facs)
    have = (v['facp'], v['madt'], v['boot'], v['facs'])
    if have != want: bad.append('revisions of FACP and MADT, boot flags, version of FACS: %d, %d, %x, %d' % have)
    top = v['int12'] << 10
    if v['e820'] > (0xA0000 if not ebda else top): bad.append('E820h has RAM up to %x' % v['e820'])
    if ebda and not (v['ebda'] << 4 == top and top <= v['rsdp'] < top + 1024): bad.append('no EBDA: %s' % m.group(1))
    if not ebda and not (v['ebda'] == 0 and v['rsdp'] >= 0xE0000): bad.append('EBDA: %s' % m.group(1))
    if log.count('ACPI debug: 0xacd1db60') != 1: bad.append('debug port: %d messages' % log.count('ACPI debug:'))
    said = bool(re.search(r'ACPI: "acpi (sci irq|iobase|reserved size)"', log))
    if message is not None and said != message: bad.append('message: %s' % said)
    return bad

def state(a, d, core):
    """a state of a machine with iobase=1000 fits in the same one, but not in one with other ports"""
    bad, sav, procs = [], os.path.join(d, 'x.sav'), []
    base = 'acpi=2.0c\nacpi sci irq=10\nacpi rsd ptr location=ebda\nforceloadstate=true\nacpi iobase='
    try:
        ctl, p = start(a, d + '/save', core, base + '1000', 'acpitest s > OUT.TXT', True)
        procs.append(p)
        time.sleep(6)
        for c in ('BREAK', 'EXEC SAVESTATE ' + sav):
            if not ctl.req(c)[0]: return [c + ' failed']
        p.kill()
        for name, ports in (('same', '1000'), ('other', '4000')):
            ctl, p = start(a, d + '/' + name, core, base + ports, 'pause', True)
            procs.append(p)
            time.sleep(3)
            for c in ('BREAK', 'EXEC LOADSTATE ' + sav, 'EXEC RUN'): ctl.req(c)
            time.sleep(1)
        time.sleep(1)
        same, other = text(d + '/same', 'log'), text(d + '/other', 'log')
        if 'ACPI state not loaded' in same: bad.append('the state did not load')
        if 'the save state needs "acpi iobase=1000"' not in other: bad.append('no message about the other ports')
    finally:
        for p in procs:
            if p.poll() is None: p.kill()
            p.wait()
    return bad

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--core', nargs='+', default=['normal', 'dynamic_x86', 'dynamic_rec'])
    p.add_argument('--keep', action='store_true')
    a = p.parse_args()
    work = tempfile.mkdtemp(prefix='acpitest.')
    try:
        a.com = os.path.join(work, 'acpitest.com')
        subprocess.run(['nasm', '-f', 'bin', '-o', a.com, os.path.join(here, 'acpitest.asm')], check=True)
        jobs = [(c + ': ' + t[0].replace('\n', ', '), run, (a, '%s/%s%d' % (work, c, i), c, t)) for c in a.core for i, t in enumerate(TESTS)]
        jobs += [(c + ': save state', state, (a, '%s/%ss' % (work, c), c)) for c in a.core]
        good = True
        with ThreadPoolExecutor(6) as pool:
            for (name, _, _), f in [(j, pool.submit(j[1], *j[2])) for j in jobs]:
                try: bad = f.result()
                except Exception as e: bad = [repr(e)]
                good = good and not bad
                print(name + ': ' + ('; '.join(bad) if bad else 'ok'))
        print('PASSED' if good else 'FAILED')
        return 0 if good else 1
    finally:
        if a.keep: print(work)
        else: shutil.rmtree(work, ignore_errors=True)

if __name__ == '__main__': sys.exit(main())
