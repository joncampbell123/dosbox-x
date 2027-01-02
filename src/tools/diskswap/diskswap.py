#!/usr/bin/env python3
"""diskswap.py [--dosbox PATH] [--keep]

Several disk images for one drive (IMGMOUNT A: 1.IMG 2.IMG ...): each floppy drive has its own list.

dos      lists in A:, B: and D: (CD-ROM), IMGSWAP with and without a position, unmounting
guest    swapboot.asm, booted from drive A:, tells over COM1 which disks it sees in both drives after each hotkey
boot     the same with BOOT A.IMG B.IMG C.IMG and a list in drive B:
gap      an image in the list that cannot be read: the images after it can still be reached
nolist   the hotkeys without a list do nothing

Needs nasm; all but the first one need Xvfb and xdotool as well and are left out without them.

--dosbox   the DOSBox-X binary (default: src/dosbox-x of this tree)
--keep     keep the work directory and print its path

Exit status 0 if all pass."""
import argparse, concurrent.futures, os, shutil, struct, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..', '..'))
CONF = '[sdl]\noutput=surface\n[midi]\nmpu401=none\nmididevice=none\n'
NEXT, PREV, IN_A, IN_B = 'o', 'shift+o', 'ctrl+o', 'alt+o'
MODIFIER = {'shift': 'Shift_L', 'ctrl': 'Control_L', 'alt': 'Alt_L'}

def fat_floppy(name):
    """1.44 MB, WHICH.TXT has the name of the disk"""
    text = ('disk ' + name + '\r\n').encode()
    b = bytearray(2880 * 512)
    b[0:3] = b'\xeb\x3c\x90'
    b[3:11] = b'MSDOS5.0'
    b[11:36] = struct.pack('<HBHBHHBHHHII', 512, 1, 1, 2, 224, 2880, 0xF0, 9, 18, 2, 0, 0)[:25]
    b[510:512] = b'\x55\xaa'
    for fat in (1, 10): b[fat * 512:fat * 512 + 5] = b'\xf0\xff\xff\xff\x0f'
    b[19 * 512:19 * 512 + 32] = b'WHICH   TXT\x20' + bytes(10) + struct.pack('<HHHI', 0, 0x5A21, 2, len(text))
    b[33 * 512:33 * 512 + len(text)] = text
    return b

def iso(name):
    text = ('disk ' + name + '\r\n').encode()
    both16 = lambda v: struct.pack('<H', v) + struct.pack('>H', v)
    both32 = lambda v: struct.pack('<I', v) + struct.pack('>I', v)
    def entry(n, sector, size, flags):
        e = both32(sector) + both32(size) + bytes((126, 1, 1, 0, 0, 0, 0, flags, 0, 0)) + both16(1) + bytes((len(n),)) + n
        e += bytes(len(e) % 2)
        return bytes((len(e) + 2, 0)) + e
    b = bytearray(300 * 2048)
    root = entry(b'\0', 19, 2048, 2)
    v = b'\x01CD001\x01\0' + b' ' * 32 + name.encode().ljust(32) + bytes(8) + both32(300) + bytes(32)
    v += both16(1) + both16(1) + both16(2048) + both32(10) + struct.pack('<II', 18, 0) + struct.pack('>II', 18, 0) + root
    b[16 * 2048:16 * 2048 + len(v)] = v
    b[16 * 2048 + 881] = 1
    b[17 * 2048:17 * 2048 + 7] = b'\xffCD001\x01'
    b[18 * 2048:18 * 2048 + 10] = b'\x01\0' + struct.pack('<IH', 19, 1) + b'\0\0'
    d = root + entry(b'\x01', 19, 2048, 2) + entry(b'WHICH.TXT;1', 20, len(text), 0)
    b[19 * 2048:19 * 2048 + len(d)] = d
    b[20 * 2048:20 * 2048 + len(text)] = text
    return b

def write(path, data):
    with open(path, 'wb') as f: f.write(data)

def dos(dosbox, d, boot):
    for n in 'ABCXYZ': write(os.path.join(d, n + '.img'), fat_floppy(n))
    for n in '123': write(os.path.join(d, n + '.iso'), iso(n))
    steps = (('imgmount a A.img B.img C.img -t floppy', 'a', 'A'), ('imgmount b X.img Y.img Z.img -t floppy', 'b', 'X'),
             ('imgmount d 1.iso 2.iso 3.iso -t cdrom', 'd', '1'),
             ('imgswap a: 2', 'a', 'B'), ('imgswap d: 3', 'd', '3'), ('imgswap b: 3', 'b', 'Z'), ('imgswap d: 2', 'd', '2'),
             ('rem', 'a', 'B'), ('imgswap b:', 'b', 'X'), ('imgswap a:', 'a', 'C'), ('imgswap a: 1', 'a', 'A'),
             ('imgmount -u a', 'b', 'X'), ('imgswap b:', 'b', 'Y'),
             ('imgmount a C.img B.img -t floppy', 'a', 'C'), ('imgswap a:', 'a', 'B'), ('rem', 'b', 'Y'))
    lines = ['@echo off']
    for command, drive, _ in steps: lines += [command, 'type %s:\\which.txt >> out.txt' % drive]
    lines += ['imgmount -u a', 'imgmount -u b', 'imgmount -u d', 'echo end >> out.txt']
    write(os.path.join(d, 'T.BAT'), '\r\n'.join(lines + ['']).encode())
    write(os.path.join(d, 'run.conf'), (CONF + '[autoexec]\nmount c .\nc:\ncall t.bat\nexit\n').encode())
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    with open(os.path.join(d, 'log'), 'w') as log:
        rc = subprocess.run([dosbox, '-conf', 'run.conf', '-fastlaunch', '-nopromptfolder', '-nopromptquit', '-time-limit', '60'], cwd=d,
                            env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=log, timeout=90).returncode
    try: got = open(os.path.join(d, 'OUT.TXT')).read().split('\n')
    except OSError: got = []
    got = [l.strip() for l in got if l.strip()]
    want = ['disk ' + s[2] for s in steps] + ['end']
    if got == want and rc == 0: return ''
    for i, w in enumerate(want):
        if i >= len(got) or got[i] != w:
            return 'after "%s": %s instead of %s, exit status %d' % (steps[i][0] if i < len(steps) else 'end', got[i:i + 1], w, rc)
    return 'exit status %d' % rc

def guest(dosbox, d, boot, commands, keys):
    """keys: (hotkey, the two disks that the guest has to see after it)"""
    for n in 'ABCXYZ':
        b = bytearray(2880 * 512)
        b[0:512] = boot
        b[512] = ord(n)
        write(os.path.join(d, n + '.img'), b)
    write(os.path.join(d, 'BAD.vhd'), b'this is not a disk image' * 100)
    write(os.path.join(d, 'run.conf'), (CONF + '[serial]\nserial1=file file:ser.txt\n[autoexec]\n' + '\n'.join(commands) + '\n').encode())
    r, w = os.pipe()
    x = subprocess.Popen(['Xvfb', '-displayfd', str(w), '-screen', '0', '800x600x24', '-noreset'], pass_fds=(w,), stdin=subprocess.DEVNULL,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    os.close(w)
    p = None
    try:
        display = os.read(r, 20).decode().strip()
        if not display: return 'Xvfb does not start'
        env = dict(os.environ, DISPLAY=':' + display, SDL_AUDIODRIVER='dummy')
        env.pop('SDL_VIDEODRIVER', None)
        log = open(os.path.join(d, 'log'), 'w')
        p = subprocess.Popen([dosbox, '-conf', 'run.conf', '-fastlaunch', '-nopromptfolder', '-nopromptquit', '-time-limit', '100'], cwd=d,
                             env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=log)
        def seen():
            try: return open(os.path.join(d, 'ser.txt'), 'rb').read().decode('latin-1').split()
            except OSError: return []
        def wait(want, seconds):
            end = time.time() + seconds
            while time.time() < end and p.poll() is None:
                if seen()[-1:] == [want]: return True
                time.sleep(0.1)
            return False
        do = lambda *a: subprocess.run(('xdotool',) + a, env=env, capture_output=True, text=True).stdout
        for number, (key, want) in enumerate(keys):
            if key:
                parts = [MODIFIER.get(k, k) for k in key.split('+')]
                do('keydown', 'F12')
                for k in parts: time.sleep(0.1); do('keydown', k)
                time.sleep(0.1)
                for k in reversed(parts): do('keyup', k)
                do('keyup', 'F12')
            if not wait(want, 12 if key else 30):
                return 'step %d (%s): the guest saw %s, %s expected%s' % (number, key or 'start', ' '.join(seen()), want,
                                                                       '' if p.poll() is None else ', DOSBox-X has ended')
            if not key: do('windowfocus', do('search', '--name', 'DOSBox').split()[-1])
            time.sleep(1.5) # nothing else may change after that
            if seen()[-1:] != [want] or p.poll() is not None: return 'step %d (%s): %s after %s' % (number, key, seen()[-1:], want)
        return ''
    finally:
        os.close(r)
        for q in (p, x):
            if q and q.poll() is None:
                q.terminate()
                try: q.wait(3)
                except subprocess.TimeoutExpired: q.kill(); q.wait() # it asks whether to quit

A, B = 'imgmount 0 A.img B.img C.img -t floppy -fs none', 'imgmount 1 X.img Y.img Z.img -t floppy -fs none'
CASES = {
    'dos': dos,
    'guest': lambda *a: guest(*a, (A, B, 'boot -l a'), ((None, 'AX'), (IN_A, 'BX'), (IN_A, 'CX'), (IN_B, 'CY'), (NEXT, 'AZ'), (PREV, 'CY'),
                                                       (IN_A, 'AY'), (IN_B, 'AZ'), (IN_B, 'AX'))),
    'boot': lambda *a: guest(*a, (B, 'boot A.img B.img C.img'), ((None, 'AX'), (IN_A, 'BX'), (IN_B, 'BY'), (NEXT, 'CZ'), (PREV, 'BY'))),
    'gap': lambda *a: guest(*a, ('imgmount 0 A.img BAD.vhd C.img -t floppy -fs none', 'imgmount 1 X.img -t floppy -fs none', 'boot -l a'),
                            ((None, 'AX'), (NEXT, 'CX'), (NEXT, 'AX'), (PREV, 'CX'))),
    'nolist': lambda *a: guest(*a, ('imgmount 0 A.img -t floppy -fs none', 'imgmount 1 X.img -t floppy -fs none', 'boot -l a'),
                               ((None, 'AX'), (PREV, 'AX'), (NEXT, 'AX'), (IN_A, 'AX'), (IN_B, 'AX'))),
}

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--dosbox', default=os.path.join(ROOT, 'src', 'dosbox-x'))
    ap.add_argument('--keep', action='store_true')
    a = ap.parse_args()
    dosbox = os.path.abspath(a.dosbox)
    work = tempfile.mkdtemp(prefix='diskswap.')
    failed = 0
    try:
        subprocess.run(['nasm', '-f', 'bin', '-o', os.path.join(work, 'boot.bin'), os.path.join(HERE, 'swapboot.asm')], check=True)
        boot = open(os.path.join(work, 'boot.bin'), 'rb').read()
        window = shutil.which('Xvfb') and shutil.which('xdotool')
        with concurrent.futures.ThreadPoolExecutor(5) as pool:
            jobs = {}
            for name, case in CASES.items():
                if name != 'dos' and not window: print('%-8s left out, needs Xvfb and xdotool' % name); continue
                os.mkdir(os.path.join(work, name))
                jobs[name] = pool.submit(case, dosbox, os.path.join(work, name), boot)
            for name, job in jobs.items():
                error = job.result()
                failed += bool(error)
                print('%-8s %s' % (name, 'FAIL ' + error if error else 'ok'))
    finally:
        if a.keep: print(work)
        else: shutil.rmtree(work)
    return 1 if failed else 0

if __name__ == '__main__': sys.exit(main())
