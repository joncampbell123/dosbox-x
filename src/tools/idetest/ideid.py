#!/usr/bin/env python3
"""ideid.py [--dosbox PATH] [--exe IDEID.EXE] [--keep]

Mounts hard disks and CD-ROMs in several ways and compares the place of each on the IDE channels with what IMGMOUNT was told.
No two drives of a kind may have the same serial number, and the usual places keep the ones they always had.

Exit status 0 if the test passes."""
import argparse, os, re, shutil, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))

# name, IMGMOUNT commands (drive and options), what has to be at each place
CASES = [
    ('four drives', ['2 hd0 -ide 1m', '3 hd1 -ide 1s', 'd cd -ide 2m', 'e cd -ide 2s'],
     {'1m': 'disk', '1s': 'disk', '2m': 'cdrom', '2s': 'cdrom'}),
    ('the other way', ['3 hd1 -ide 2m', '2 hd0 -ide 2s', 'd cd -ide 1m', 'e cd -ide 1s'],
     {'1m': 'cdrom', '1s': 'cdrom', '2m': 'disk', '2s': 'disk'}),
    ('numbers without -ide', ['2 hd0', '3 hd1', '4 hd2'], {'1m': 'disk', '1s': 'disk', '2m': 'disk'}),
    ('CD-ROMs without -ide', ['2 hd0', 'd cd', 'e cd'], {'1m': 'disk', '1s': 'cdrom', '2m': 'cdrom'}),
]
USUAL = {('1m', 'disk'): '8086', ('2m', 'cdrom'): '123456789'}

def build(work):
    env = dict(os.environ)
    w = env.setdefault('WATCOM', os.path.expanduser('~/src/open-watcom-v2/rel'))
    env['PATH'] = os.pathsep.join([os.path.join(w, 'binl64'), os.path.join(w, 'binl'), env['PATH']])
    env.setdefault('INCLUDE', os.path.join(w, 'h'))
    if shutil.which('wcl', path=env['PATH']) is None:
        sys.exit('wcl (Open Watcom) not found: set WATCOM or pass --exe')
    shutil.copy(os.path.join(HERE, 'ideid.c'), work)
    r = subprocess.run(['wcl', '-q', '-bt=dos', '-l=dos', '-ms', '-3', 'ideid.c', '-fe=ideid.exe'], cwd=work, env=env,
                       capture_output=True, text=True)
    if r.returncode != 0: sys.exit('build failed:\n' + r.stdout + r.stderr)

def run(a, work, number):
    name, mounts, want = CASES[number]
    d = os.path.join(work, 'c%u' % number)
    os.mkdir(d)
    shutil.copy(os.path.join(work, 'ideid.exe'), d)
    lines = ['[midi]', 'mpu401=none', 'mididevice=none', '[autoexec]', 'mount c "%s"' % d]
    for m in mounts:
        drive, image, *options = m.split()
        if image == 'cd': file, kind = os.path.join(work, 'cd.iso'), '-t iso'
        else:
            file, kind = os.path.join(d, image + '.img'), '-t hdd -fs none -size 512,63,16,20'
            with open(file, 'wb') as f: f.truncate(512 * 63 * 16 * 20)
        lines.append('imgmount %s "%s" %s %s' % (drive, file, kind, ' '.join(options)))
    conf = os.path.join(d, 'dosbox.conf')
    with open(conf, 'w') as f: f.write('\n'.join(lines + ['c:', 'ideid', 'exit', '']))
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    with open(os.path.join(d, 'log'), 'w') as f:
        subprocess.run([os.path.abspath(a.dosbox), '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                        '-time-limit', '30'], cwd=d, env=env, stdin=subprocess.DEVNULL, stdout=f, stderr=f, timeout=60)
    logs = [f for f in os.listdir(d) if f.upper() == 'IDEID.LOG']
    text = open(os.path.join(d, logs[0])).read() if logs else ''
    got = {m[1]: (m[2], m[3]) for m in re.finditer(r'^(\d[ms]) (\w+) \[.*?\] \[(.*?)\]$', text, re.M)}
    errors = []
    if not text.rstrip().endswith('end'): errors.append('the program did not finish')
    if {p: k for p, (k, s) in got.items()} != want: errors.append('drives %s, should be %s' % ({p: k for p, (k, s) in got.items()}, want))
    if len(set(got.values())) != len(got): errors.append('two drives with the same serial number')
    errors += ['%s: serial number %s, should be %s' % (p, s, USUAL[p, k]) for p, (k, s) in got.items() if USUAL.get((p, k), s) != s]
    return '%s: %s\n%s' % (name, '; '.join(errors) or 'ok', ''.join('    %s\n' % l for l in text.splitlines() if l != 'end')), bool(errors)

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dosbox', default=os.path.join(HERE, '..', '..', 'dosbox-x'))
    p.add_argument('--exe')
    p.add_argument('--keep', action='store_true')
    a = p.parse_args()
    work = tempfile.mkdtemp(prefix='ideid.')
    try:
        if a.exe: shutil.copy(a.exe, os.path.join(work, 'ideid.exe'))
        else: build(work)
        files = os.path.join(work, 'files')
        os.mkdir(files)
        with open(os.path.join(files, 'A.TXT'), 'w') as f: f.write('a\n')
        subprocess.run(['genisoimage', '-quiet', '-V', 'IDEID', '-o', os.path.join(work, 'cd.iso'), files], check=True)
        with ThreadPoolExecutor(4) as pool: results = list(pool.map(lambda n: run(a, work, n), range(len(CASES))))
        for text, bad in results: print(text, end='')
        failed = any(bad for text, bad in results)
        print('FAILED' if failed else 'PASSED')
        return 1 if failed else 0
    finally:
        if a.keep: print(work)
        else: shutil.rmtree(work, ignore_errors=True)

if __name__ == '__main__': sys.exit(main())
