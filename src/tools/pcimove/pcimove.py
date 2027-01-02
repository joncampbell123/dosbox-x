#!/usr/bin/env python3
"""Runs pcimove.c and pcimmove.c in DOSBox-X with sets of PCI devices: every device has to move its I/O ports (sets A and
B) or its memory (set M), and be there after a save state is loaded in a new DOSBox-X. See README.md. Needs Open Watcom (WATCOM, default
~/src/open-watcom-v2/rel) and, for the save states, a DOSBox-X with the debugger."""
import argparse, os, shutil, socket, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

here = os.path.dirname(os.path.abspath(__file__))
SETS = {
    'A': dict(nic='rtl8139', scsi='am53c974', audio='es1371'),
    'B': dict(nic='rtl8029as', scsi='bt948', audio='es1370'),
    'M': dict(nic='rtl8139', scsi='bt948', audio='none', usb1='ohci', usb2='ehci', memory='ich6', sata='ich9'),
}
DEFAULT = dict(usb1='uhci', usb2='uhci', memory='none', sata='none')
CONF = '''[dosbox]
memsize=16
enable pci bus=true
pci isa bridge=piix4
{debug}[cpu]
core={core}
cputype=pentium
cycles=fixed 30000
[midi]
mpu401=none
mididevice=none
[audiopci]
type={audio}
[sblive]
type=sblive
[ac97]
type=ich
[ne2000]
ne2000=true
backend=nothing
card type={nic}
[scsi]
type={scsi}
[usb1]
type={usb1}
[usb2]
type={usb2}
[hdaudio]
type={memory}
[sata]
type={sata}
[ide, primary]
enable=true
pci bus master=piix4
[autoexec]
mount c "{c}"
c:
{commands}
'''
# waits about 11 seconds: 200 ticks of the BIOS timer at 40h:6Ch
WAIT = bytes.fromhex('31c08ec066268b1e6c046626a16c046629d8663dc800000072f0c3')


def start(args, d, c, core, devices, commands, port=None):
    os.makedirs(d, exist_ok=True)
    debug = 'mcp_server=%d\ndebugger headless=true\n' % port if port else ''
    with open(os.path.join(d, 'run.conf'), 'w') as f:
        f.write(CONF.format(debug=debug, core=core, c=c, commands='\n'.join(commands), **dict(DEFAULT, **devices)))
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    return subprocess.Popen([args.dosbox, '-conf', 'run.conf', '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                             '-time-limit', '100'], cwd=d, env=env, stdin=subprocess.DEVNULL,
                            stdout=open(os.path.join(d, 'log'), 'w'), stderr=subprocess.STDOUT)


def finish(p, seconds):
    try:
        p.wait(seconds)
    except subprocess.TimeoutExpired:
        p.kill()
        p.wait()


def text(c, name):
    try:
        with open(os.path.join(c, name), 'rb') as f:
            return f.read().decode('latin-1').replace('\r', '')
    except OSError:
        return ''


def program(name):
    return 'pcimmove' if name == 'M' else 'pcimove'


def disk(tmp, name, prog):
    c = os.path.join(tmp, name)
    os.makedirs(c)
    shutil.copy(os.path.join(tmp, prog.upper() + '.EXE'), c)
    with open(os.path.join(c, 'WT.COM'), 'wb') as f:
        f.write(WAIT)
    # a state has the position in the batch file, not its contents: the same one in both sessions
    with open(os.path.join(c, 'T.BAT'), 'wb') as f:
        f.write(b'wt\r\n%s s > shown.txt\r\nexit\r\n' % prog.encode())
    return c


def moving(args, tmp, name, core):
    tag = 'move-%s-%s' % (name, core)
    c = disk(tmp, tag, program(name))
    p = start(args, os.path.join(tmp, tag + '.run'), c, core, SETS[name], [program(name) + ' > out.txt', 'exit'])
    finish(p, 60)
    out = text(c, 'OUT.TXT')
    return tag, out.rstrip().endswith(' 0 failed') and '\n0 ' not in out, out


class Debugger:
    def __init__(self):
        self.listener = socket.socket()
        self.listener.bind(('127.0.0.1', 0))
        self.listener.listen(1)
        self.listener.settimeout(30)
        self.port = self.listener.getsockname()[1]
        self.n = 0

    def accept(self):
        self.s, _ = self.listener.accept()
        self.s.settimeout(30)
        self.f = self.s.makefile('rb')

    def request(self, what):
        self.n += 1
        self.s.sendall(('REQ %d %s\n' % (self.n, what)).encode())
        r = ''
        while True:
            line = self.f.readline().decode('latin-1')
            if not line or line.startswith('END'):
                return r
            r += line


def states(args, tmp, name, core):
    tag = 'state-%s-%s' % (name, core)
    state = os.path.join(tmp, tag + '.sav')
    shown = []
    for session, first in (('1', program(name) + ' m > moved.txt'), ('2', program(name) + ' s > before.txt')):
        c = disk(tmp, tag, program(name)) if session == '1' else os.path.join(tmp, tag)
        dbg = Debugger()
        p = start(args, os.path.join(tmp, tag + '.' + session), c, core, SETS[name], [first, 't'], dbg.port)
        try:
            dbg.accept()
            time.sleep(6)
            dbg.request('BREAK')
            time.sleep(0.5)
            r = dbg.request('EXEC %s %s' % ('SAVESTATE' if session == '1' else 'LOADSTATE', state))
            if 'ERR' in r.split('\n')[0]:
                return tag, False, r
            dbg.request('EXEC RUN')
        except OSError as e:
            return tag, False, 'debugger: %s' % e
        finally:
            finish(p, 25)
        shown.append(text(c, 'SHOWN.TXT'))
        if shown[-1]:
            os.remove(os.path.join(c, 'SHOWN.TXT'))
    moved = text(os.path.join(tmp, tag), 'MOVED.TXT')
    ok = moved != '' and 'silent' not in moved and shown[0] == moved and shown[1] == moved
    return tag, ok, 'moved:\n%s\nafter saving:\n%s\nafter loading:\n%s' % (moved, shown[0], shown[1])


ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
ap.add_argument('--core', action='append', help='default: normal and dynamic_x86; can be given more than once')
ap.add_argument('--keep', action='store_true', help='keep the temporary directory')
args = ap.parse_args()
args.dosbox = os.path.abspath(args.dosbox)
tmp = tempfile.mkdtemp(prefix='pcimove.')
try:
    w = os.environ.get('WATCOM', os.path.expanduser('~/src/open-watcom-v2/rel'))
    env = dict(os.environ, WATCOM=w, INCLUDE=w + '/h', PATH=w + '/binl64:' + w + '/binw:' + os.environ['PATH'])
    for compiler, prog in ((['wcl', '-bt=dos', '-ms', '-3'], 'pcimove'), (['wcl386', '-bt=dos', '-l=causeway'], 'pcimmove')):
        subprocess.run(compiler + ['-q', '-fe=' + prog.upper() + '.EXE', os.path.join(here, prog + '.c')], cwd=tmp, check=True, env=env)
    cores = args.core or ['normal', 'dynamic_x86']
    with ThreadPoolExecutor(4) as ex:
        jobs = [ex.submit(moving, args, tmp, s, c) for s in SETS for c in cores]
        jobs += [ex.submit(states, args, tmp, s, cores[0]) for s in SETS]
        results = [j.result() for j in jobs]
    for tag, ok, out in results:
        print('%s %s' % ('ok  ' if ok else 'FAIL', tag))
        if not ok:
            print(out)
    ok = all(r[1] for r in results)
    print('PASSED' if ok else 'FAILED')
finally:
    if args.keep:
        print(tmp)
    else:
        shutil.rmtree(tmp, ignore_errors=True)
sys.exit(0 if ok else 1)
