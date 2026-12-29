#!/usr/bin/env python3
"""cdbad.py [--dosbox PATH] [--keep]

Reads a bad sector and an audio track of a CD image through MSCDEX (CDBAD.EXE) and compares the results with those of Microsoft's MSCDEX.
Needs Open Watcom (WATCOM, or ~/src/open-watcom-v2/rel) and genisoimage."""
import argparse, os, shutil, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))

# MS-DOS 5.0, MSCDEX 2.23 and ATAPICD.SYS (1998) on the emulated ATAPI drive
expected = """1508 good: ok, 10 EE EE EE
1508 bad: error 15, EE EE EE EE
1508 four: error 15, 10 11 EE EE
1508 after: ok, 13 EE EE EE
80 good: status 0100, count 1, 10 EE EE EE
80 bad: status 800B, count 1, EE EE EE EE
80 four: status 800B, count 4, 10 11 EE EE
80 raw good: status 0100, count 1, 10 EE EE EE
80 raw bad: status 800B, count 1, EE EE EE EE
80 raw four: status 800B, count 4, 10 11 EE EE
82 prefetch bad: status 0100, count 1, EE EE EE EE
80 good: status 0100, count 1, 13 EE EE EE
80 outside: status 800B, count 1, EE EE EE EE
1508 outside: error 15, EE EE EE EE
1508 audio: error 15, EE EE EE EE
1508 data and audio: error 15, 20 20 EE EE
80 audio: status 800B, count 1, EE EE EE EE
80 data and audio: status 800B, count 4, 20 20 EE EE
80 raw audio: status 0100, count 1, 30 EE EE EE
80 raw data and audio: status 0100, count 4, 20 20 30 30
1508 last: ok, 40 40 EE EE
1508 past the end: error 15, EE EE EE EE
1508 long, past the end: error 15, EE EE EE EE
80 last: status 0100, count 2, 40 40 EE EE
80 past the end: status 800B, count 4, EE EE EE EE
80 long, past the end: status 800B, count 27, EE EE EE EE
80 raw last: status 0100, count 2, 40 40 EE EE
80 raw past the end: status 800B, count 4, 40 40 EE EE
DONE
"""

def edc(data):
    e = 0
    for b in data:
        e ^= b
        for _ in range(8): e = (e >> 1) ^ (0xD8018001 if e & 1 else 0)
    return e

def make_cd(work):
    """cd.bin and cd.cue: MODE1/2352 without the ECC; the bad sector is filled with 55h, as dump programs do"""
    src, iso = os.path.join(work, 'cd'), os.path.join(work, 'cd.iso')
    os.mkdir(src)
    with open(os.path.join(src, 'PATTERN.BIN'), 'wb') as f: f.write(b''.join(bytes([0x10 + i]) * 2048 for i in range(8)))
    subprocess.run(['genisoimage', '-quiet', '-V', 'CDBAD', '-o', iso, src], check=True)
    with open(iso, 'rb') as f: data = f.read() + b'\x20' * 4096
    first = data.index(b'\x10' * 2048) // 2048
    bcd = lambda n: n // 10 * 16 + n % 10
    with open(os.path.join(work, 'cd.bin'), 'wb') as f:
        for lba in range(len(data) // 2048):
            m = lba + 150
            head = b'\0' + b'\xff' * 10 + b'\0' + bytes([bcd(m // 4500), bcd(m // 75 % 60), bcd(m % 75), 1])
            sector = head + data[lba * 2048:lba * 2048 + 2048]
            f.write(head + b'\x55' * 2336 if lba == first + 2 else sector + edc(sector).to_bytes(4, 'little') + bytes(284))
        f.write(b'\x30' * 2352 * 300)
        audio = len(data) // 2048
        end = audio + 300 + 30
        for lba in range(end - 30, end):
            m = lba + 150
            sector = b'\0' + b'\xff' * 10 + b'\0' + bytes([bcd(m // 4500), bcd(m // 75 % 60), bcd(m % 75), 1]) + b'\x40' * 2048
            f.write(sector + edc(sector).to_bytes(4, 'little') + bytes(284))
    with open(os.path.join(work, 'cd.cue'), 'w') as f:
        msf = lambda n: '%02d:%02d:%02d' % (n // 4500, n // 75 % 60, n % 75)
        f.write('FILE "cd.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n  TRACK 02 AUDIO\n    INDEX 01 %s\n'
                '  TRACK 03 MODE1/2352\n    INDEX 01 %s\n' % (msf(audio), msf(audio + 300)))
    return first, audio, end

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--keep', action='store_true', help='keep the temporary directory')
    a = p.parse_args()
    work = tempfile.mkdtemp(prefix='cdbad.')
    try:
        watcom = os.path.expanduser(os.environ.get('WATCOM', '~/src/open-watcom-v2/rel'))
        env = dict(os.environ, WATCOM=watcom, INCLUDE=os.path.join(watcom, 'h'),
                   PATH=os.pathsep.join([os.path.join(watcom, 'binl64'), os.path.join(watcom, 'binl'), os.environ['PATH']]))
        subprocess.run(['wcl', '-bt=dos', '-ml', '-q', os.path.join(here, 'cdbad.c')], cwd=work, env=env, check=True)
        first, audio, end = make_cd(work)
        conf = os.path.join(work, 'dosbox.conf')
        with open(conf, 'w') as f:
            f.write('[dosbox]\nmemsize=16\n[midi]\nmpu401=none\nmididevice=none\n[autoexec]\nimgmount d "%s" -t cdrom -ide 2m\n'
                    'mount c "%s"\nc:\ncdbad %d %d %d > out.txt\nexit\n' % (os.path.join(work, 'cd.cue'), work, first, audio, end))
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        with open(os.path.join(work, 'log'), 'w') as log:
            subprocess.run([os.path.abspath(a.dosbox), '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                            '-time-limit', '30'], cwd=work, env=env, stdout=log, stderr=log, timeout=60)
        out = ''
        for name in ('OUT.TXT', 'out.txt'):
            path = os.path.join(work, name)
            if os.path.exists(path):
                with open(path) as f: out = f.read()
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
