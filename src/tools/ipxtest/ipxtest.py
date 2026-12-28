#!/usr/bin/env python3
"""ipxtest.py [--dosbox PATH] [--link tunnel|ethnet] [--server MACHINE] [--client MACHINE] [--core CORE] [--restart jump|reset] [--keep]

Runs IPXTEST S and IPXTEST C in two DOSBox-X instances without a window, connected with IPXNET or ETHNET.

--dosbox  the DOSBox-X binary (default: src/dosbox-x of this tree)
--link    how they are connected (default: tunnel)
--server, --client  the machine type of each side, for example svga_s3 or pc98 (default: svga_s3)
--core    the CPU core (default: auto)
--restart the client boots another system first, which restarts the PC: with a jump to the reset vector, or a reset
--keep    keep the work directory and print its path (it is deleted otherwise)

Exit status 0 if both print PASS. Needs nasm."""
import argparse, os, shutil, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..', '..'))

def free_port():
    # the tunnel uses UDP, ETHNET TCP or UDP: take one that is free for both
    while True:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as u, socket.socket() as t:
            u.bind(('', 0))
            try:
                t.bind(('', u.getsockname()[1]))
                return u.getsockname()[1]
            except OSError:
                pass

def start(a, work, name, machine, connect, args):
    d = os.path.join(work, name)
    os.mkdir(d)
    subprocess.run(['nasm', '-f', 'bin', '-o', os.path.join(d, 'IPXTEST.COM'), os.path.join(HERE, 'ipxtest.asm')], check=True)
    with open(os.path.join(d, 'run.conf'), 'w') as f:
        f.write('[dosbox]\nmachine=%s\n[cpu]\ncore=%s\n[midi]\nmpu401=none\nmididevice=none\n[ipx]\nipx=true\n' % (machine, a.core))
        if a.link == 'ethnet': f.write('[ne2000]\nne2000=true\nbackend=ethnet\nnicirq=%d\n' % (5 if machine == 'pc98' else 10))
        f.write('[autoexec]\nmount c "%s"\nc:\n' % d)
        if a.restart and name == 'client':
            code = b'\xEA\0\0\xFF\xFF' if a.restart == 'jump' else b'\xB0\xFE\xE6\x64\xEB\xFE'
            with open(os.path.join(d, 'BOOT.IMG'), 'wb') as img: img.write((code.ljust(510, b'\0') + b'\x55\xAA').ljust(1474560, b'\0'))
            f.write('if exist DONE goto on\necho 1 > DONE\nboot BOOT.IMG\n:on\n')
        f.write('%s > NET.TXT\nIPXTEST %s > OUT.TXT\nexit\n' % (connect, args))
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    log = open(os.path.join(d, 'log.txt'), 'w')
    return subprocess.Popen([a.dosbox, '-conf', 'run.conf', '-nopromptquit', '-nopromptfolder', '-fastlaunch'],
                            cwd=d, env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=log)

def text(work, name, file):
    try:
        with open(os.path.join(work, name, file), errors='replace') as f: return f.read().strip()
    except OSError:
        return '(no %s)' % file

def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[1])
    p.add_argument('--dosbox', default=os.path.join(ROOT, 'src', 'dosbox-x'))
    p.add_argument('--link', choices=('tunnel', 'ethnet'), default='tunnel')
    p.add_argument('--server', default='svga_s3')
    p.add_argument('--client', default='svga_s3')
    p.add_argument('--core', default='auto')
    p.add_argument('--restart', choices=('jump', 'reset'))
    p.add_argument('--keep', action='store_true')
    a = p.parse_args()
    a.dosbox = os.path.abspath(a.dosbox)
    work = tempfile.mkdtemp(prefix='ipxtest.')
    procs, good = [], False
    try:
        port, cmd = free_port(), 'IPXNET' if a.link == 'tunnel' else 'ETHNET'
        procs.append(start(a, work, 'server', a.server, '%s STARTSERVER %d' % (cmd, port), 'S'))
        time.sleep(3)
        procs.append(start(a, work, 'client', a.client, '%s CONNECT 127.0.0.1 %d' % (cmd, port), 'C'))
        end = time.time() + 45
        for q in reversed(procs):
            try: q.wait(max(1, end - time.time()))
            except subprocess.TimeoutExpired: print('timeout')
        out = {n: text(work, n, 'OUT.TXT') for n in ('server', 'client')}
        good = all(o.endswith('PASS') for o in out.values())
        for n, o in out.items():
            print('%s: %s' % (n, ' / '.join(o.split('\n'))))
            if not good: print('  ' + ' / '.join(text(work, n, 'NET.TXT').split('\n')))
        print('PASSED' if good else 'FAILED')
    finally:
        for q in procs:
            if q.poll() is None: q.kill()
            q.wait()
        if a.keep: print(work)
        else: shutil.rmtree(work)
    return 0 if good else 1

if __name__ == '__main__': sys.exit(main())
