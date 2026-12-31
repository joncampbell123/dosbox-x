#!/usr/bin/env python3
"""nettest.py [--dosbox PATH] [--server MACHINE] [--client MACHINE] [--core CORE] [--irq N] [--keep] test...

Runs one of the network test programs in two DOSBox-X instances without a window, which are connected with ETHNET.

test      card  ne2ktest: the registers of the card, without a driver
          rtl   rtl8139test: the registers of the RTL8139 (not on PC-98)
          pkt   pkttest: the built-in packet driver
          odi   oditest: the built-in ODI interface
          ndis  ndistest: the built-in NDIS interface
          Without one, all of them run at the same time.
--dosbox  the DOSBox-X binary (default: src/dosbox-x of this tree)
--server, --client  the machine type of each side, for example svga_s3 or pc98 (default: svga_s3)
--core    the CPU core (default: auto)
--irq     nicirq (default: 5)
--keep    keep the work directory and print its path (it is deleted otherwise)

Exit status 0 if all pass. Needs nasm."""
import argparse, os, shutil, socket, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..'))

# test: (source, extra settings, server commands, client commands). LGY: only on PC-98.
TESTS = {
    'card': ('ne2ktest', 'packet driver=false\n', ['S', 'R', 'T'], ['LGY L', 'LGY I', 'O', 'S', 'T', 'R', 'P']),
    'rtl':  ('rtl8139test', 'card type=rtl8139\npacket driver=false\n', ['S', 'U', 'R', 'T'], ['S', 'U', 'T', 'R', 'A']),
    'pkt':  ('pkttest', '', ['S'], ['C']),
    'odi':  ('oditest', 'odi=true\n', ['S'], ['C']),
    'ndis': ('ndistest', 'ndis=true\n', ['S'], ['C']),
}

def free_port():
    with socket.socket() as t:
        t.bind(('', 0))
        return t.getsockname()[1]

def start(a, work, test, name, machine, connect):
    src, conf, server, client = TESTS[test]
    d = os.path.join(work, test, name)
    os.makedirs(d)
    subprocess.run(['nasm', '-f', 'bin', '-o', os.path.join(d, 'T.COM'), src + '.asm'], cwd=os.path.join(HERE, src), check=True)
    with open(os.path.join(d, 'PROTOCOL.INI'), 'w', newline='\r\n') as f: f.write('[NE2000]\nDriverName=NE2000$\n')
    # both sides need a moment to exchange the link status after ETHNET CONNECT
    with open(os.path.join(d, 'wait.asm'), 'w') as f:
        f.write('cpu 386\norg 100h\n%include "../nettime.inc"\ntick bx\n.w: tick ax\nsub ax,bx\ncmp ax,9\njb .w\nmov ax,4c00h\nint 21h\n')
    subprocess.run(['nasm', '-f', 'bin', '-o', os.path.join(d, 'WAIT.COM'), os.path.join(d, 'wait.asm')], cwd=os.path.join(HERE, src), check=True)
    lines = []
    for c in (server if name == 'server' else client):
        if c.startswith('LGY '):
            if machine != 'pc98': continue
            c = c[4:]
        lines.append('T %s >> OUT.TXT\nif errorlevel 1 echo ERROR in %s >> OUT.TXT\n' % (c, c))
    # a cycle is a nanosecond on the KVM core: 20000 are 2% of a CPU, too little to send at 100 Mbit/s in time
    cycles = 300000 if a.core == 'kvm' else 20000
    with open(os.path.join(d, 'run.conf'), 'w') as f:
        f.write('[dosbox]\nmachine=%s\n[cpu]\ncore=%s\ncycles=fixed %d\n[midi]\nmpu401=none\nmididevice=none\n' % (machine, a.core, cycles))
        f.write('[ne2000]\nne2000=true\nbackend=ethnet\nnicirq=%d\n%s' % (a.irq, conf))
        f.write('[autoexec]\nmount c "%s"\nc:\n%s > NET.TXT\nWAIT\n%secho DONE >> OUT.TXT\nexit\n' % (d, connect, ''.join(lines)))
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    log = open(os.path.join(d, 'log.txt'), 'w')
    return subprocess.Popen([a.dosbox, '-conf', 'run.conf', '-nopromptquit', '-nopromptfolder', '-fastlaunch'],
                            cwd=d, env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=log)

def text(*path):
    try:
        with open(os.path.join(*path), errors='replace') as f: return f.read().strip()
    except OSError:
        return '(no %s)' % path[-1]

def run(a, work, test, result):
    procs, notes = [], ''
    try:
        port = free_port()
        procs.append(start(a, work, test, 'server', a.server, 'ETHNET STARTSERVER %d' % port))
        time.sleep(3)
        procs.append(start(a, work, test, 'client', a.client, 'ETHNET CONNECT 127.0.0.1 %d' % port))
        end = time.time() + 60
        for q in reversed(procs):
            try: q.wait(max(1, end - time.time()))
            except subprocess.TimeoutExpired: notes += 'timeout\n'
    finally:
        for q in procs:
            if q.poll() is None: q.kill()
            q.wait()
    out = {n: text(work, test, n, 'OUT.TXT') for n in ('server', 'client')}
    good = not notes and all(o.endswith('DONE') and 'PASS' in o and 'FAIL' not in o and 'ERROR' not in o for o in out.values())
    if not good:
        for n, o in out.items(): notes += '%s:\n%s\n%s\n' % (n, text(work, test, n, 'NET.TXT'), o)
    result[test] = (good, notes)

def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[1])
    p.add_argument('test', nargs='*', help=', '.join(TESTS))
    p.add_argument('--dosbox', default=os.path.join(ROOT, 'src', 'dosbox-x'))
    p.add_argument('--server', default='svga_s3')
    p.add_argument('--client', default='svga_s3')
    p.add_argument('--core', default='auto')
    p.add_argument('--irq', type=int, default=5)
    p.add_argument('--keep', action='store_true')
    a = p.parse_args()
    for t in a.test:
        if t not in TESTS: p.error('unknown test ' + t)
    a.dosbox = os.path.abspath(a.dosbox)
    # PC-98 has no RTL8139
    if not a.test: a.test = [t for t in TESTS if t != 'rtl' or 'pc98' not in (a.server, a.client)]
    work = tempfile.mkdtemp(prefix='nettest.')
    result = {}
    try:
        th = [threading.Thread(target=run, args=(a, work, t, result)) for t in a.test]
        for t in th: t.start()
        for t in th: t.join()
    finally:
        if a.keep: print(work)
        else: shutil.rmtree(work)
    for t in a.test:
        good, notes = result.get(t, (False, 'did not run\n'))
        print('%s: %s' % (t, 'PASSED' if good else 'FAILED'))
        if notes: print('  ' + notes.rstrip().replace('\n', '\n  '))
    return 0 if len(result) == len(a.test) and all(r[0] for r in result.values()) else 1

if __name__ == '__main__': sys.exit(main())
