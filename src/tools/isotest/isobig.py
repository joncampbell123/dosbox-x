#!/usr/bin/env python3
"""Files before, across and beyond 4 GB on ISO 9660 and UDF images, read in DOS from a mounted image, see README.md"""
import argparse, os, random, shutil, struct, subprocess, sys, tempfile, threading

here = os.path.dirname(os.path.abspath(__file__))
GB4 = 1 << 32
# name, size, first sector (None: where genisoimage puts it)
FILES = [('LOW.BIN', 150001, None), ('ACROSS.BIN', 200003, GB4 // 2048 - 37), ('NEXT.BIN', 40 * 2048, GB4 // 2048 + 61),
         ('BEYOND.BIN', 180005, GB4 // 2048 + 1000), ('HUGE.BIN', GB4 - 1, GB4 // 2048 + 2000)]
EXTENT = 0x3FFFF800 # the most that a UDF extent can have in whole sectors
KEEP = 300000 # bytes at both ends of the huge file that are not zero

def crc16(data):
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8): crc = (crc << 1 ^ (0x1021 if crc & 0x8000 else 0)) & 0xffff
    return crc

class File:
    def __init__(self, name, size):
        self.name, self.size = name, size
        rnd = random.Random(name)
        self.head = rnd.randbytes(min(size, KEEP))
        self.tail = rnd.randbytes(KEEP) if size > KEEP else b''
    def read(self, pos, n):
        n = max(0, min(n, self.size - pos))
        out = bytearray(n)
        for start, data in ((0, self.head), (self.size - len(self.tail), self.tail)):
            a, b = max(pos, start), min(pos + n, start + len(data))
            if a < b: out[a - pos:b - pos] = data[a - start:b - start]
        return bytes(out)

def make_image(path, small, files):
    """moves the files of the small image, in both of its file systems"""
    with open(small, 'rb') as f: image = bytearray(f.read())
    part = None
    for s in range(17, len(image) // 2048): # partition descriptor
        if struct.unpack_from('<H', image, s * 2048)[0] == 5: part = struct.unpack_from('<I', image, s * 2048 + 188)[0]; break
    end, moved = 0, []
    for index, (f, (_, size, sector)) in enumerate(zip(files, FILES)):
        old_size = 10000 + index # the sizes in the small image tell the files
        name = f.name.encode() + b';1'
        at = image.index(name) - 33
        assert image.count(name) == 1 and struct.unpack_from('<I', image, at + 10)[0] == old_size
        old = struct.unpack_from('<I', image, at + 2)[0]
        if sector is None: sector = old + 1000 # the first ones stay below 4 GB
        struct.pack_into('<I', image, at + 2, sector); struct.pack_into('>I', image, at + 6, sector)
        struct.pack_into('<I', image, at + 10, size); struct.pack_into('>I', image, at + 14, size)
        found = 0
        for fe in range(part * 2048, len(image), 2048): # UDF file entry
            if struct.unpack_from('<H', image, fe)[0] != 261 or struct.unpack_from('<Q', image, fe + 56)[0] != old_size: continue
            ea = struct.unpack_from('<I', image, fe + 168)[0]
            ads = b''.join(struct.pack('<II', min(EXTENT, size - o), sector - part + o // 2048) for o in range(0, size, EXTENT))
            struct.pack_into('<QQ', image, fe + 56, size, (size + 2047) // 2048)
            struct.pack_into('<I', image, fe + 172, len(ads))
            image[fe + 176 + ea:fe + 176 + ea + len(ads)] = ads
            length = 176 + ea + len(ads) - 16
            struct.pack_into('<HH', image, fe + 8, crc16(image[fe + 16:fe + 16 + length]), length)
            image[fe + 4] = (sum(image[fe:fe + 4]) + sum(image[fe + 5:fe + 16])) & 255
            found += 1
        assert found == 1
        assert sector >= end # they do not overlap
        moved.append((sector * 2048, f))
        end = max(end, sector + (size + 2047) // 2048)
    struct.pack_into('<I', image, 16 * 2048 + 80, end); struct.pack_into('>I', image, 16 * 2048 + 84, end)
    with open(path, 'wb') as out: # with holes
        out.truncate(end * 2048)
        out.write(image)
        for at, f in moved:
            out.seek(at); out.write(f.head)
            if f.tail: out.seek(at + f.size - len(f.tail)); out.write(f.tail)

def make_ops(files):
    """the operations and what they have to print"""
    rnd, ops, want = random.Random(1), [], []
    for f in files:
        pos = 0
        def seek(how, distance):
            nonlocal pos
            pos = [0, pos, f.size][how] + distance
            assert 0 <= pos <= f.size
            ops.append('S %d %d' % (how, distance & 0xffffffff)); want.append('S %d' % pos)
        def read(n):
            nonlocal pos
            data, h = f.read(pos, n), 0
            for b in data: h = (h * 33 + b) & 0xffffffff
            pos += len(data)
            ops.append('R %d' % n); want.append('R %d %08X' % (len(data), h))
        ops.append('O D:\\' + f.name); want.append('O D:\\%s ok' % f.name)
        for n in (1, 2047, 2048, 5000, 65000, 65000, 65000, 65000): read(n) # to the end, if the file is not huge
        seek(1, 0)
        seek(2, 0); read(10)
        seek(2, -3000); read(1000); seek(1, 0); read(5000); seek(1, 0) # the last read is short
        seek(0, 4096); read(100); seek(1, 50); read(100); seek(1, -200); read(4000); seek(1, -4100); read(10)
        for _ in range(25):
            at = rnd.randrange(min(f.size, KEEP))
            if rnd.random() < .5: seek(2, -at)
            else: seek(0, at)
            read(rnd.randrange(1, 9000))
            if pos >= 5000: seek(1, -rnd.randrange(5000)); read(rnd.randrange(1, 5000))
        for at in (0x3FFFF800, 0x7FFFFFFF, 0x80000000, 0xC0000000): # extents of UDF, sign
            if at < f.size: seek(0, at - 5); read(10); seek(1, 0)
    return ops, want + ['DONE']

def test(dosbox, work, exe, image, udf, ops, want):
    os.mkdir(work)
    shutil.copy(exe, work)
    with open(os.path.join(work, 'OPS.TXT'), 'w', newline='\r\n') as f: f.write('\n'.join(ops) + '\n')
    with open(os.path.join(work, 't.conf'), 'w') as f:
        f.write('[midi]\nmpu401=none\nmididevice=none\n[cpu]\ncycles=max\n[autoexec]\nmount c "%s"\nimgmount d "%s" -t iso -o udf=%d\n'
                'c:\nisobig > OUT.TXT\nexit\n' % (work, image, udf))
    with open(os.path.join(work, 'log.txt'), 'wb') as log:
        subprocess.run([dosbox, '-conf', 't.conf', '-nopromptquit', '-nopromptfolder', '-fastlaunch', '-time-limit', '60'], cwd=work,
                       env=dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy'), stdout=log, stderr=log, timeout=90)
    with open(os.path.join(work, 'OUT.TXT')) as f: got = f.read().split('\n')
    wrong, name = [], ''
    for i, w in enumerate(want):
        g = got[i].strip() if i < len(got) else 'nothing'
        if w[0] == 'O': name = w.split()[1]
        if g != w: wrong.append('  %s, %s: %s, should be %s' % (name, ops[i] if i < len(ops) else 'end', g, w))
    return wrong

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--keep', action='store_true', help='keep the files')
    a = p.parse_args()
    dosbox = os.path.abspath(a.dosbox)
    work = tempfile.mkdtemp(prefix='isobig.')
    try:
        watcom = os.path.expanduser(os.environ.get('WATCOM', '~/src/open-watcom-v2/rel'))
        env = dict(os.environ, WATCOM=watcom, INCLUDE=os.path.join(watcom, 'h'),
                   PATH=os.pathsep.join([os.path.join(watcom, 'binl64'), os.path.join(watcom, 'binl'), os.environ['PATH']]))
        subprocess.run(['wcl', '-bt=dos', '-ml', '-q', os.path.join(here, 'isobig.c')], cwd=work, env=env, check=True)
        os.mkdir(os.path.join(work, 'files'))
        files = [File(name, size) for name, size, _ in FILES]
        for i, f in enumerate(files):
            with open(os.path.join(work, 'files', f.name), 'wb') as out: out.write(bytes(10000 + i))
        small, image = os.path.join(work, 'small.iso'), os.path.join(work, 'big.iso')
        subprocess.run(['genisoimage', '-quiet', '-udf', '-V', 'ISOBIG', '-o', small, os.path.join(work, 'files')], check=True)
        make_image(image, small, files)
        ops, want = make_ops(files)
        results = {}
        def run(name, udf):
            try: results[name] = test(dosbox, os.path.join(work, name), os.path.join(work, 'isobig.exe'), image, udf, ops, want)
            except Exception as e: results[name] = ['  ' + repr(e)]
        threads = [threading.Thread(target=run, args=x) for x in (('iso', 0), ('udf', 1))]
        for t in threads: t.start()
        for t in threads: t.join()
        for name in ('iso', 'udf'):
            wrong = results[name]
            print('%s: %s' % (name, '%d of %d wrong' % (len(wrong), len(want)) if wrong else 'ok, %d operations' % len(want)))
            if wrong: print('\n'.join(wrong[:12]))
        good = not any(results.values())
        print('PASSED' if good else 'FAILED')
        return 0 if good else 1
    finally:
        if a.keep: print(work)
        else: shutil.rmtree(work, ignore_errors=True)

if __name__ == '__main__': sys.exit(main())
