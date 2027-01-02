#!/usr/bin/env python3
"""Host time and emulated time of waits in the BIOS, see README.md."""
import argparse
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
MAX_LOAD = 0.45         # of a host CPU, while the guest waits

# name, WAIT in waits.asm, PC-98, the shortest and the longest time in ms, a long wait
TESTS = (
    ('nothing', 0, False, 0, 100, False),
    ('nothing (PC-98)', 0, True, 0, 100, False),
    ('INT 16h, a key', 1, False, 2000, 4500, True),
    ('INT 15h AH=86h, 3 s', 2, False, 2900, 3150, True),
    ('INT 14h timeout, 3 s', 3, False, 2950, 3150, True),
    ('INT 13h, first read', 4, False, 100, 2000, False),
    ('INT 18h, a key (PC-98)', 5, True, 2000, 5000, True),
)


def run(args, tmp, core, number):
    name, wait, pc98, _, _, _ = TESTS[number]
    folder = os.path.join(tmp, '%s%d' % (core, number))
    os.mkdir(folder)
    subprocess.run(['nasm', '-f', 'bin', '-DWAIT=%d' % (wait if wait else 0), '-o', os.path.join(folder, 'WAITS.COM'),
                    os.path.join(HERE, 'waits.asm')], check=True)
    commands = ['mount c "%s"' % folder, 'c:']
    if wait == 4:
        with open(os.path.join(folder, 'disk.img'), 'wb') as image:
            image.write(b'\0' * 510 + b'\x55\xaa' + b'\0' * (1474560 - 512))
        commands.append('imgmount 0 "%s" -t floppy -fs none' % os.path.join(folder, 'disk.img'))
    if wait in (1, 5):
        commands.append('autotype -w 3 a')
    commands += ['WAITS > OUT.TXT', 'exit']
    if pc98 and not wait:
        commands[-2] = 'rem'
    conf = os.path.join(folder, 'test.conf')
    with open(conf, 'w') as f:
        f.write('[dosbox]\nmachine=%s\n[cpu]\ncore=%s\ncputype=pentium\ncycles=max\n[serial]\nserial1=dummy\n'
                '[midi]\nmpu401=none\nmididevice=none\n[sblaster]\nsbtype=none\n[autoexec]\n%s\n'
                % ('pc98' if pc98 else 'svga_s3', core, '\n'.join(commands)))
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    with open(os.path.join(folder, 'log'), 'wb') as log:
        process = subprocess.Popen([args.dosbox, '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                                    '-time-limit', '30'], cwd=folder, env=env, stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=log)
        usage = os.wait4(process.pid, 0)[2]
    text = ''
    if os.path.exists(os.path.join(folder, 'OUT.TXT')):
        with open(os.path.join(folder, 'OUT.TXT')) as f:
            text = f.read().strip()
    return usage.ru_utime + usage.ru_stime, int(text) if text.isdigit() else None


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--dosbox', default=os.path.join(ROOT, 'src', 'dosbox-x'))
    parser.add_argument('--core', nargs='+', default=['normal', 'dynamic_x86', 'dynamic_rec', 'kvm'])
    args = parser.parse_args()
    args.dosbox = os.path.abspath(args.dosbox)
    failed = 0
    with tempfile.TemporaryDirectory() as tmp, ThreadPoolExecutor(4) as pool:
        jobs = {(core, i): pool.submit(run, args, tmp, core, i) for core in args.core for i in range(len(TESTS))}
        for core in args.core:
            for i, (name, wait, pc98, low, high, long_wait) in enumerate(TESTS):
                if not wait:
                    continue
                cpu, ms = jobs[core, i].result()
                cpu -= jobs[core, 1 if pc98 else 0].result()[0]
                ok = ms is not None and low <= ms <= high
                load = ''
                if ok and long_wait:
                    share = cpu * 1000 / ms
                    ok = share <= MAX_LOAD
                    load = ', %3.0f%% of a host CPU' % (share * 100)
                failed += not ok
                print('%-4s %-11s %-23s %s%s' % ('ok' if ok else 'FAIL', core, name,
                                                 'no result' if ms is None else '%5d ms' % ms, load))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
