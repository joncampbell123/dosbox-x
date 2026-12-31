#!/usr/bin/env python3
"""cdshort.py [--dosbox PATH] [--keep]

Mounts CD images of which the end is missing (ISO, CUE, CHD, MDS and a .mdf file without the .mds): there has to be a message in
the log if more than 150 sectors of the file system are missing. Up to that many are often only padding, which complete images do
not have either (Windows 98). Needs genisoimage."""
import argparse, os, shutil, subprocess, sys, tempfile

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
import cdtrack

SECTORS, MESSAGE = 800, 'is a part of the image missing?'

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
    p.add_argument('--keep', action='store_true', help='keep the temporary directory')
    a = p.parse_args()
    work = tempfile.mkdtemp(prefix='cdshort.')
    try:
        src, iso = os.path.join(work, 'files'), os.path.join(work, 'whole.iso')
        os.mkdir(src)
        with open(os.path.join(src, 'BIG.BIN'), 'wb') as f: f.write(bytes(range(256)) * 8 * SECTORS)
        subprocess.run(['genisoimage', '-quiet', '-no-pad', '-V', 'SHORT', '-o', iso, src], check=True)
        with open(iso, 'rb') as f: data = f.read()
        size, images = len(data) // 2048, []
        for missing in 0, 1, 150, 151, 500:
            cut = os.path.join(work, 'cut%d.iso' % missing)
            with open(cut, 'wb') as f: f.write(data[:(size - missing) * 2048])
            images.append((cut, missing))
            cdtrack.DATA = size - missing # the data track, audio tracks follow
            for fmt in 'cue-mode1/2352', 'cue-mode2/2336', 'chd-MODE1_RAW', 'mds-mode1/2352', 'mds2-mode1/2048', 'mdn-mode1/2352':
                d = os.path.join(work, '%s-%d' % (fmt.replace('/', '-'), missing))
                os.mkdir(d)
                images.append((cdtrack.Disc(cut, fmt).write(d), missing))
        conf, log = os.path.join(work, 'dosbox.conf'), os.path.join(work, 'log')
        with open(conf, 'w') as f:
            f.write('[midi]\nmpu401=none\nmididevice=none\n[autoexec]\n')
            for image, missing in images: f.write('imgmount d "%s" -t cdrom\nimgmount -u d\n' % image)
            f.write('exit\n')
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        with open(log, 'w') as f:
            subprocess.run([os.path.abspath(a.dosbox), '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                            '-time-limit', '30'], cwd=work, env=env, stdout=f, stderr=f, timeout=60)
        with open(log, errors='replace') as f: lines = f.read().splitlines()
        mounts, errors = sum('Image loaded' in l for l in lines), 0
        if mounts != len(images): errors += 1; print('%u images mounted, should be %u' % (mounts, len(images)))
        for image, missing in images:
            got = [l for l in lines if MESSAGE in l and image in l]
            want = missing > 150
            if len(got) != want or want and 'ends at sector %d, but its file system at %d:' % (size - missing, size) not in got[0]:
                errors += 1
                print('%s, %d missing: %s' % (os.path.relpath(image, work), missing, got or 'no message'))
        print('FAILED' if errors else 'PASSED')
        return 1 if errors else 0
    finally:
        if a.keep: print(work)
        else: shutil.rmtree(work, ignore_errors=True)

if __name__ == '__main__': sys.exit(main())
