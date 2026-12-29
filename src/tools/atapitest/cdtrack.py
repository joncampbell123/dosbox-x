#!/usr/bin/env python3
"""cdtrack.py [--dosbox PATH] [--keep] [FORMAT ...]

A CD with a data track and three audio tracks, as CUE/BIN, CHD and MDS/MDF, with the data in all sector formats: the table of
contents and sectors of all tracks (CDTRACK.EXE) have to be those of the disc.
Needs Open Watcom (WATCOM, or ~/src/open-watcom-v2/rel) and genisoimage."""
import argparse, os, shutil, struct, subprocess, sys, tempfile, threading

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'mscdextest'))
from cdbad import edc

DATA, PREGAP2, TRACK2, PREGAP3, TRACK3, TRACK4 = 202, 9, 101, 13, 102, 103 # sectors; no multiples of 4
FORM2 = 110 # a sector of form 2 (2324 bytes of data), as Video CDs have them
FORMATS = ['cue-mode1/2048', 'cue-mode1/2352', 'cue-mode2/2336', 'cue-mode2/2352', 'cue-mode1/2448',
           'chd-MODE1', 'chd-MODE1_RAW', 'chd-MODE2', 'chd-MODE2_FORM1', 'chd-MODE2_RAW',
           'mds-mode1/2048', 'mds-mode1/2352', 'mds-mode2/2336', 'mds-mode2/2352', 'mds-mode1/2448', 'mdf-mode1/2352', 'mds2-mode1/2352',
           'mdsx-mode1/2352', 'mdfx-mode1/2448', 'mdsx-mode1/2048', 'mdn-mode1/2048', 'mdn-mode1/2352', 'mdl-mode1/2048']

def bcd(n): return n // 10 * 16 + n % 10

def raw_sector(lba, user, mode2):
    m = lba + 150
    head = b'\0' + b'\xff' * 10 + b'\0' + bytes([bcd(m // 4500), bcd(m // 75 % 60), bcd(m % 75), 2 if mode2 else 1])
    if mode2:
        body = bytes([0, 0, 8, 0] * 2) + user
        return head + body + edc(body).to_bytes(4, 'little') + bytes([lba & 255]) * 276
    return head + user + edc(head + user).to_bytes(4, 'little') + bytes(8) + bytes([lba & 255]) * 276

def audio(track, n): return struct.pack('<I', track << 16 | n) * 588

class Disc:
    def __init__(self, iso, fmt):
        self.fmt, self.kind = fmt, fmt.split('-')[1].upper()
        self.mode2 = 'MODE2' in self.kind
        with open(iso, 'rb') as f: data = f.read()
        data = data.ljust(DATA * 2048, b'\x5a')
        self.user = [data[i * 2048:i * 2048 + 2048] for i in range(DATA)]
        form2 = b'form 2'.ljust(2324, b'\x66')
        if self.mode2: self.user[FORM2] = form2[:2048]
        self.user[100] = b'bad sector'.ljust(2048, b'\x55')
        self.raw = [raw_sector(i, u, self.mode2) for i, u in enumerate(self.user)]
        if self.mode2: # sub-header: file 1, channel 1, form 2 and real time video
            body = bytes([1, 1, 0x62, 15] * 2) + form2
            self.raw[FORM2] = self.raw[FORM2][:16] + body + edc(body).to_bytes(4, 'little')
        self.whole = self.kind.endswith(('2352', '2448', 'RAW'))
        self.has_raw = self.whole or self.kind in ('MODE2/2336', 'MODE2') # but for sync and header
        if self.whole: self.raw[100] = self.raw[100][:2060] + b'\1\2\3\4' + self.raw[100][2064:2072] + b'\4\3\2\1' + self.raw[100][2076:]
        self.a2 = [audio(1, i) for i in range(PREGAP2)] + [audio(2, i) for i in range(TRACK2)]
        self.a3, self.a4 = [audio(3, i) for i in range(TRACK3)], [audio(4, i) for i in range(TRACK4)]
        self.start2 = DATA + PREGAP2
        self.start3 = self.start2 + TRACK2 + PREGAP3
        self.gap4 = 6750 + 4500 + 150 if fmt.startswith('mds2') else 0 # lead-out, lead-in and pregap of a second session
        self.start4 = self.start3 + TRACK3 + self.gap4
        self.end = self.start4 + TRACK4
        self.data_only = fmt[:3] in ('mdn', 'mdl')

    def stored(self, i):
        """the data sector as the image has it"""
        if self.whole: return self.raw[i]
        return self.raw[i][16:] if self.has_raw else self.user[i]

    def write(self, work):
        if self.fmt.startswith('chd'): return self.write_chd(work)
        if self.fmt.startswith('md'): return self.write_mds(work)
        name = os.path.join(work, 'cd')
        with open(name + '.bin', 'wb') as f:
            for i in range(DATA): f.write(self.stored(i) + (b'\x7e' * 96 if '2448' in self.kind else b''))
        with open(name + '2.bin', 'wb') as f: f.write(b''.join(self.a2 + self.a3 + self.a4))
        msf = lambda n: '%02d:%02d:%02d' % (n // 4500, n // 75 % 60, n % 75)
        with open(name + '.cue', 'w') as f:
            f.write('FILE "cd.bin" BINARY\n  TRACK 01 %s\n    INDEX 01 00:00:00\nFILE "cd2.bin" BINARY\n' % self.kind)
            f.write('  TRACK 02 AUDIO\n    INDEX 00 00:00:00\n    INDEX 01 %s\n' % msf(PREGAP2))
            f.write('  TRACK 03 AUDIO\n    PREGAP %s\n    INDEX 01 %s\n' % (msf(PREGAP3), msf(len(self.a2))))
            f.write('  TRACK 04 AUDIO\n    INDEX 01 %s\n' % msf(len(self.a2) + TRACK3))
        return name + '.cue'

    def write_chd(self, work):
        """version 5, not compressed; frames of 2352 + 96 bytes, 8 in a hunk, tracks padded to 4 frames, big endian audio"""
        def swap(s): return b''.join(s[i:i + 2][::-1] for i in range(0, 2352, 2))
        tracks = [([self.stored(i) for i in range(DATA)], self.kind, 0, 'MODE1'), ([swap(s) for s in self.a2], 'AUDIO', PREGAP2, 'VAUDIO'),
                  ([swap(s) for s in self.a3], 'AUDIO', PREGAP3, 'AUDIO'), ([swap(s) for s in self.a4], 'AUDIO', 0, 'MODE1')]
        frames, meta = [], []
        for n, (sectors, kind, pregap, pgtype) in enumerate(tracks):
            meta.append(b'TRACK:%d TYPE:%s SUBTYPE:NONE FRAMES:%d PREGAP:%d PGTYPE:%s PGSUB:NONE POSTGAP:0\0' %
                        (n + 1, kind.encode(), len(sectors), pregap, pgtype.encode()))
            frames += [s.ljust(2352, b'\0') + b'\x7e' * 96 for s in sectors] + [b'\x99' * 2448] * (-len(sectors) % 4)
        size, hunk = len(frames) * 2448, 8 * 2448
        body = b''.join(frames)
        hunks = (len(body) + hunk - 1) // hunk
        body = body.ljust(hunks * hunk, b'\0')
        at = 124 + 4 * hunks # map, metadata, then the hunks at a multiple of their size
        metas = b''
        for i, m in enumerate(meta):
            nxt = 0 if i == len(meta) - 1 else at + len(metas) + 16 + len(m)
            metas += b'CHT2' + struct.pack('>IQ', 1 << 24 | len(m), nxt) + m
        first = (at + len(metas) + hunk - 1) // hunk
        head = b'MComprHD' + struct.pack('>II4IQQQII', 124, 5, 0, 0, 0, 0, size, 124, at, hunk, 2448) + bytes(60)
        with open(os.path.join(work, 'cd.chd'), 'wb') as f:
            f.write((head + b''.join(struct.pack('>I', first + i) for i in range(hunks)) + metas).ljust(first * hunk, b'\0') + body)
        return os.path.join(work, 'cd.chd')

    def write_mds(self, work):
        """version 1; the pregaps are not in the file; subchannel data after the sectors of all tracks"""
        if self.data_only: # no list: .mdf .md1 .md2, or .md0 .md1 .mdf
            self.split(work, b''.join(self.stored(i) for i in range(DATA)), ['cd.mdf', 'cd.md1', 'cd.md2'] if self.fmt[:3] == 'mdn' else ['cd.md0', 'cd.md1', 'cd.mdf'])
            return os.path.join(work, 'cd.mdf')
        sub = b'\x7e' * 96 if '2448' in self.kind else b''
        tracks = [([self.stored(i) for i in range(DATA)], 0, 150, 0xAB if self.mode2 else 0xAA), (self.a2[PREGAP2:], self.start2, PREGAP2, 0xA9),
                  (self.a3, self.start3, PREGAP3, 0xA9), (self.a4, self.start4, 150 if self.gap4 else 0, 0xA9)]
        sessions = [tracks[:3], tracks[3:]] if self.gap4 else [tracks]
        blocks, extra, sblocks, at = b'', b'', b'', 0
        first = 88 + 24 * len(sessions)
        extras = first + 80 * (4 + 3 * len(sessions))
        names = ['cd.mdf', 'cd.md1', 'cd.md2'] if self.fmt[3] == 'x' else ['*.mdf' if self.gap4 else 'cd.mdf']
        with open(os.path.join(work, 'cd.mdf'), 'wb') as f:
            n = 0
            for i, ts in enumerate(sessions):
                end = ts[-1][1] + len(ts[-1][0])
                sblocks += struct.pack('<iiHBBHHII', ts[0][1] - 150, end, i + 1, len(ts) + 3, 3, n + 1, n + len(ts), 0, first + len(blocks))
                for p in (0xA0, 0xA1, 0xA2): blocks += struct.pack('<BBBBB75x', 0, 0, 0x14, 0, p)
                for sectors, start, pregap, mode in ts:
                    n += 1
                    blocks += struct.pack('<BBBBB7xIH18xIQII24x', mode, 8 if sub else 0, 0x10 if mode == 0xA9 else 0x14, 0, n, extras + len(extra),
                                          len(sectors[0]) + len(sub), start, at, len(names), extras + 32)
                    extra += struct.pack('<II', pregap, len(sectors))
                    for s in sectors: at += f.write(s + sub)
        if len(names) > 1:
            with open(os.path.join(work, 'cd.mdf'), 'rb') as f: data = f.read()
            self.split(work, data, names)
        foot, text = b'', b''
        for name in names:
            foot += struct.pack('<IIII', extras + 32 + 16 * len(names) + len(text), 1, 0, 0)
            text += name.encode('utf-16le') + b'\0\0'
        head = b'MEDIA DESCRIPTOR\1\5' + struct.pack('<HH58xII', 0, len(sessions), 88, 0)
        with open(os.path.join(work, 'cd.mds'), 'wb') as f:
            f.write(head + sblocks + blocks + extra + foot + text)
        return os.path.join(work, 'cd.' + self.fmt[:3])

    def split(self, work, data, names):
        """the parts do not end between two sectors"""
        size = len(data) // len(names) // 4 * 4 + 1000
        for i, name in enumerate(names):
            with open(os.path.join(work, name), 'wb') as f: f.write(data[i * size:(i + 1) * size])

    def sector(self, lba):
        """what READ and READ CD return: bytes, a sense code or None (not checked: made up by DOSBox-X)"""
        if lba < DATA:
            if lba == 100 and self.whole: return '3/11', '3/11'
            return self.user[lba], self.raw[lba] if self.has_raw else None
        if self.start3 - PREGAP3 <= lba < self.start3 or self.fmt.startswith('md') and DATA <= lba < self.start2:
            return '5/64', bytes(2352) # a pregap that is not in the file
        if self.gap4 and self.start3 + TRACK3 <= lba < self.start4 - 150: return '5/21', '5/21' # lead-out
        for start, data in ((DATA, self.a2), (self.start3, self.a3), (self.start4, self.a4)):
            if start <= lba < start + len(data): return '5/64', data[lba - start]
        return '5/64', None

    def runs(self):
        """reads of several sectors: first, number, those that can be read, the error"""
        r = [(DATA - 3, 8, 3, '5/64'), (DATA - 8, 8, 8, '')]
        if self.whole: r += [(97, 8, 3, '3/11'), (100, 4, 0, '3/11')]
        if self.gap4: r += [(self.start4 - self.gap4, 4, 0, '5/21')]
        return r

def result(name, lba, want):
    if isinstance(want, str): return '%s %d: sense %s' % (name, lba, want)
    s = 0
    for b in want: s = (s * 33 + b) & 0xFFFFFFFF
    return '%s %d: %d %08X' % (name, lba, len(want), s)

def test(a, work, exe, iso, fmt):
    os.mkdir(work)
    shutil.copy(exe, os.path.join(work, 'CDTRACK.EXE'))
    d = Disc(iso, fmt)
    image = d.write(work)
    lbas = [0, 16, 100, DATA - 1, DATA, d.start2, d.start2 + TRACK2 - 1, d.start3 - 1, d.start3, d.start3 + 50, d.start4 - d.gap4 - 1, d.start4 - d.gap4, d.start4, d.end - 1]
    want = ['tracks: 0 01/4=0 02/0=%d 03/0=%d 04/0=%d AA/0=%d' % (d.start2, d.start3, d.start4, d.end)]
    if d.data_only:
        want = ['tracks: 0 01/4=0 AA/0=%d' % DATA]
        lbas = [0, 16, 100] + list(range(60, 75)) + list(range(130, 145)) + [DATA - 1]
    if d.mode2: lbas.append(FORM2)
    if fmt[3] == 'x': lbas += [d.start2 + 5, d.start2 + 60, d.start4 + 20]
    for l in lbas: want += [w and result(n, l, w) for n, w in zip(('READ', 'READ CD'), d.sector(l))]
    runs = [] if d.data_only else d.runs()
    for l, n, good, sense in runs:
        want.append(result('READ', l, b''.join(d.user[l:l + good])).replace(':', '+%d:' % n) + (', sense %s at %d' % (sense, l + good) if sense else ''))
    want.append('DONE')
    other = os.path.join(work, 'other') # the working directory: files of another disc with the same names
    os.mkdir(other)
    for name in ('cd.bin', 'cd2.bin'):
        with open(os.path.join(other, name), 'wb') as f: f.write(b'\x99' * 3000000)
    conf = os.path.join(work, 'dosbox.conf')
    with open(conf, 'w') as f:
        f.write('[dosbox]\nmemsize=16\n[cpu]\ncputype=pentium\n[midi]\nmpu401=none\nmididevice=none\n'
                '[ide, secondary]\ncd-rom instant mode=true\n[autoexec]\nimgmount d "%s" -t cdrom -ide 2m\n'
                'mount c "%s"\nc:\ncdtrack %s > OUT.TXT\nexit\n' % (image, work, ' '.join(list(map(str, lbas)) + ['%d+%d' % r[:2] for r in runs])))
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    with open(os.path.join(work, 'log'), 'w') as log:
        subprocess.run([os.path.abspath(a.dosbox), '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                        '-time-limit', '30'], cwd=other, env=env, stdout=log, stderr=log, timeout=60)
    got = []
    if os.path.exists(os.path.join(work, 'OUT.TXT')):
        with open(os.path.join(work, 'OUT.TXT')) as f: got = f.read().splitlines()
    got += ['nothing'] * (len(want) - len(got))
    return ['  %s   <- should be: %s' % (g, w) for g, w in zip(got, want) if w is not None and g != w]

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--keep', action='store_true', help='keep the temporary directory')
    p.add_argument('formats', nargs='*', metavar='FORMAT', help='default: ' + ' '.join(FORMATS))
    a = p.parse_args()
    work, results = tempfile.mkdtemp(prefix='cdtrack.'), {}
    try:
        watcom = os.path.expanduser(os.environ.get('WATCOM', '~/src/open-watcom-v2/rel'))
        env = dict(os.environ, WATCOM=watcom, INCLUDE=os.path.join(watcom, 'h'),
                   PATH=os.pathsep.join([os.path.join(watcom, 'binl64'), os.path.join(watcom, 'binl'), os.environ['PATH']]))
        subprocess.run(['wcl', '-bt=dos', '-ml', '-q', os.path.join(here, 'cdtrack.c')], cwd=work, env=env, check=True)
        os.mkdir(os.path.join(work, 'files'))
        with open(os.path.join(work, 'files', 'TEST.TXT'), 'w') as f: f.write('test\n')
        iso = os.path.join(work, 'cd.iso')
        subprocess.run(['genisoimage', '-quiet', '-V', 'CDTRACK', '-o', iso, os.path.join(work, 'files')], check=True)
        formats = a.formats or FORMATS
        def run(f):
            try: results[f] = test(a, os.path.join(work, f.replace('/', '-')), os.path.join(work, 'cdtrack.exe'), iso, f)
            except Exception as e: results[f] = ['  ' + repr(e)]
        for i in range(0, len(formats), 4): # four at a time
            threads = [threading.Thread(target=run, args=(f,)) for f in formats[i:i + 4]]
            for t in threads: t.start()
            for t in threads: t.join()
        for f in formats: print('\n'.join(['%s: %s' % (f, 'wrong' if results[f] else 'ok')] + results[f]))
        good = not any(results.values())
        print('PASSED' if good else 'FAILED')
        return 0 if good else 1
    finally:
        if a.keep: print(work)
        else: shutil.rmtree(work, ignore_errors=True)

if __name__ == '__main__': sys.exit(main())
