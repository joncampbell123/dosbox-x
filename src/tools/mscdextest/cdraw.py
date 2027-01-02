#!/usr/bin/env python3
"""cdraw.py [--dosbox PATH] [--keep]

Reads whole sectors (2352 bytes) through MSCDEX (CDRAW.EXE) from images that have only a part of them: an ISO file, and CUE
sheets with 2048 and 2336 bytes a sector and a pregap that is not in the image. The rest has to be made up: sync, header,
EDC and ECC. The ECC is checked with its syndromes, not calculated again. With 2336 bytes only sync and header are made up.
Needs Open Watcom (WATCOM, or ~/src/open-watcom-v2/rel) and genisoimage."""
import argparse, os, shutil, subprocess, sys, tempfile

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
from cdbad import edc

TRACK2, PREGAP = 50, 150 # sectors

def times2(b): return (b << 1) ^ (0x11D if b & 0x80 else 0)

def codeword(data):
    """Reed-Solomon code over GF(256): both syndromes are 0"""
    s0 = s1 = 0
    for b in data: s0, s1 = s0 ^ b, times2(s1) ^ b
    return s0 == 0 and s1 == 0

def wrong(raw, lba, user, mode):
    """what is wrong with a whole sector, or None (ECMA-130, 14 and annex A); user: 2048 bytes, or the 2336 of the image"""
    m, bcd = lba + 150, lambda n: n // 10 * 16 + n % 10
    if raw[:12] != b'\0' + b'\xff' * 10 + b'\0': return 'sync'
    if raw[12:16] != bytes([bcd(m // 4500), bcd(m // 75 % 60), bcd(m % 75), mode]): return 'header'
    if len(user) == 2336: return None if raw[16:] == user else 'not that of the image'
    at = 16 if mode == 1 else 24
    if mode == 2 and (raw[16:20] != raw[20:24] or raw[18] & 0x20): return 'sub-header'
    if raw[at:at + 2048] != user: return 'data'
    if edc(raw[0 if mode == 1 else 16:at + 2048]) != int.from_bytes(raw[at + 2048:at + 2052], 'little'): return 'EDC'
    if mode == 1 and raw[2068:2076] != bytes(8): return 'zeros after the EDC'
    e = (raw[12:16] if mode == 1 else bytes(4)) + raw[16:]
    if not all(codeword(e[c:26 * 86:86]) for c in range(86)): return 'P parity'
    for q in range(52):
        diagonal = [e[(q // 2 * 86 + q % 2 + 88 * i) % 2236] for i in range(43)]
        if not codeword(diagonal + [e[2236 + q], e[2288 + q]]): return 'Q parity'

def xa(body): return (body + edc(body).to_bytes(4, 'little')).ljust(2336, b'\x77')

def make_cds(work):
    """list of (image, mode, user data of all sectors)"""
    src, iso = os.path.join(work, 'cd'), os.path.join(work, 'cd.iso')
    os.mkdir(src)
    with open(os.path.join(src, 'NUMBERS.BIN'), 'wb') as f: f.write(b''.join(i.to_bytes(4, 'little') for i in range(20000)))
    subprocess.run(['genisoimage', '-quiet', '-V', 'CDRAW', '-o', iso, src], check=True)
    with open(iso, 'rb') as f: data = f.read()
    track1 = [data[i:i + 2048] for i in range(0, len(data), 2048)]
    track2 = [bytes([i]) * 2048 for i in range(TRACK2)]
    cds = [(iso, 1, track1)]
    for mode, size in (1, 2048), (2, 2336):
        name = os.path.join(work, 'cd%d' % size)
        with open(name + '.bin', 'wb') as f:
            if size == 2336: # as Video CDs have them: track 2 is of form 2, with 2324 bytes of data. No ECC, the drive does not look
                track1 = [xa(bytes([1, 0, 8, 0] * 2) + s) for s in track1]
                track2 = [xa(bytes([1, 1, 0x62, 15] * 2) + s + bytes([i]) * 276) for i, s in enumerate(track2)]
            for s in track1 + track2: f.write(s)
        msf = lambda n: '%02d:%02d:%02d' % (n // 4500, n // 75 % 60, n % 75)
        with open(name + '.cue', 'w') as f:
            f.write('FILE "cd%d.bin" BINARY\n  TRACK 01 MODE%d/%d\n    INDEX 01 00:00:00\n  TRACK 02 MODE%d/%d\n    PREGAP %s\n'
                    '    INDEX 01 %s\n' % (size, mode, size, mode, size, msf(PREGAP), msf(len(track1))))
        cds.append((name + '.cue', mode, track1 + [bytes(2048)] * PREGAP + track2))
    return cds

def reads(sectors):
    """(sector, count): file system, data; around the pregap; into the end, behind the end"""
    n = len(sectors)
    return [(16, 1), (30, 4), (n - TRACK2 - PREGAP - 2, 4), (n - TRACK2 - 2, 4), (n - 1, 1), (n - 2, 4), (n + 5, 1)]

def check(out, raw, mode, sectors):
    """prints what is wrong, returns the number of errors"""
    errors, at, lines = 0, 0, out.split('\n')
    for kind in 'HSG', 'MSF':
        for sector, count in reads(sectors):
            good = max(0, min(count, len(sectors) - sector))
            want = '%s %d+%d: status %s, count %d' % (kind, sector, count, '0100' if good == count else '800B', count)
            got = lines.pop(0) if lines else 'nothing'
            if got != want: errors += 1; print('  %s   <- should be: %s' % (got, want))
            for i in range(count):
                s = raw[at:at + 2352]
                at += 2352
                bad = wrong(s, sector + i, sectors[sector + i], mode) if i < good else None if s == b'\xee' * 2352 else 'written'
                if bad: errors += 1; print('  %s %d+%d, sector %d: %s' % (kind, sector, count, sector + i, bad))
    return errors

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--keep', action='store_true', help='keep the temporary directory')
    a = p.parse_args()
    work = tempfile.mkdtemp(prefix='cdraw.')
    try:
        watcom = os.path.expanduser(os.environ.get('WATCOM', '~/src/open-watcom-v2/rel'))
        env = dict(os.environ, WATCOM=watcom, INCLUDE=os.path.join(watcom, 'h'),
                   PATH=os.pathsep.join([os.path.join(watcom, 'binl64'), os.path.join(watcom, 'binl'), os.environ['PATH']]))
        subprocess.run(['wcl', '-bt=dos', '-ml', '-q', os.path.join(here, 'cdraw.c')], cwd=work, env=env, check=True)
        cds, conf = make_cds(work), os.path.join(work, 'dosbox.conf')
        with open(conf, 'w') as f:
            f.write('[dosbox]\nmemsize=16\n[midi]\nmpu401=none\nmididevice=none\n[autoexec]\nmount c "%s"\nc:\n' % work)
            for n, (image, mode, sectors) in enumerate(cds):
                f.write('imgmount d "%s" -t cdrom -ide 2m\ncdraw %s > OUT%d.TXT\nren RAW.BIN RAW%d.BIN\nimgmount -u d\n' %
                        (image, ' '.join('%d %d' % r for r in reads(sectors)), n, n))
            f.write('exit\n')
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        with open(os.path.join(work, 'log'), 'w') as log:
            subprocess.run([os.path.abspath(a.dosbox), '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                            '-time-limit', '30'], cwd=work, env=env, stdout=log, stderr=log, timeout=60)
        errors = 0
        for n, (image, mode, sectors) in enumerate(cds):
            data = []
            for name in 'OUT%d.TXT' % n, 'RAW%d.BIN' % n:
                path = os.path.join(work, name)
                data.append(b'')
                if os.path.exists(path):
                    with open(path, 'rb') as f: data[-1] = f.read()
            e = check(data[0].decode('latin-1').replace('\r', ''), data[1], mode, sectors)
            print('%s: %s' % (os.path.basename(image), '%d errors' % e if e else 'right'))
            errors += e
        print('FAILED' if errors else 'PASSED')
        return 1 if errors else 0
    finally:
        if a.keep: print(work)
        else: shutil.rmtree(work, ignore_errors=True)

if __name__ == '__main__': sys.exit(main())
