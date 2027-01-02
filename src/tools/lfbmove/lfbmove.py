#!/usr/bin/env python3
"""Runs lfbmove.c in DOSBox-X on the PCI video cards: the video memory has to move with base address register 0, be back
at its usual place after a restart of the guest, and be at the moved place after a save state is loaded in a new DOSBox-X.
See README.md. Needs Open Watcom (WATCOM, default ~/src/open-watcom-v2/rel) and, for the save states, a DOSBox-X with the
debugger."""
import argparse, os, shutil, socket, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

here = os.path.dirname(os.path.abspath(__file__))
CARDS = ['svga_s3trio64', 'svga_s3virge', 'svga_dosbox']
MORE = ['svga_s386c928', 'svga_s3vision864', 'svga_s3vision868', 'svga_s3vision964', 'svga_s3vision968', 'svga_s3trio32',
        'svga_s3trio64v+', 'svga_s3virgevx', 'svga_s3virgedx', 'svga_s3virgegx']
CONF = '''[dosbox]
machine={machine}
memsize=16
vmemsize=4
enable pci bus=true
{debug}[cpu]
core={core}
cputype=pentium_mmx
cycles={cycles}
[midi]
mpu401=none
mididevice=none
[autoexec]
mount c "{c}"
c:
{commands}
'''
# waits about 11 seconds: 200 ticks of the BIOS timer at 40h:6Ch
WAIT = bytes.fromhex('31c08ec066268b1e6c046626a16c046629d8663dc800000072f0c3')
RESET = bytes.fromhex('b0fee664ebfe')  # through the keyboard controller


def start(args, d, name, machine, core, commands, port=None):
    c = os.path.join(d, 'c')
    if not os.path.isdir(c):
        os.makedirs(c)
        shutil.copy(os.path.join(args.tmp, 'LFBMOVE.EXE'), c)
        for f, b in (('WT.COM', WAIT), ('RS.COM', RESET), ('T.BAT', b'wt\r\nlfbmove s > s.txt\r\nexit\r\n')):
            with open(os.path.join(c, f), 'wb') as o:
                o.write(b)
    debug = 'mcp_server=%d\ndebugger headless=true\n' % port if port else ''
    with open(os.path.join(d, name + '.conf'), 'w') as f:
        f.write(CONF.format(machine=machine, core=core, c=c, debug=debug, commands='\n'.join(commands),
                            cycles='fixed 30000' if port else 'max'))
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    with open(os.path.join(d, name + '.log'), 'w') as log:
        return subprocess.Popen([args.dosbox, '-conf', name + '.conf', '-nopromptquit', '-nopromptfolder', '-fastlaunch',
                                 '-time-limit', '60'], cwd=d, env=env, stdin=subprocess.DEVNULL, stdout=log,
                                stderr=subprocess.STDOUT)


def finish(p, seconds=70):
    try:
        p.wait(seconds)
    except subprocess.TimeoutExpired:
        p.kill()
        p.wait()


def text(d, name, remove=False):
    """the output of the DOS program, without the lines of the DOS extender"""
    c = os.path.join(d, 'c')
    for f in os.listdir(c):
        if f.lower() == name:
            with open(os.path.join(c, f), 'rb') as i:
                r = i.read().decode('latin-1').replace('\r', '')
            if remove:
                os.remove(os.path.join(c, f))
            return '\n'.join(x for x in r.split('\n') if x.strip() and 'CauseWay DOS' not in x and 'No rights' not in x)
    return ''


def moving(args, machine, core):
    d = os.path.join(args.tmp, 'move-%s-%s' % (machine, core))
    finish(start(args, d, 'run', machine, core, ['lfbmove > out.txt', 'exit']))
    out = text(d, 'out.txt')
    return out.endswith(' 0 failed'), out


def restart(args, machine, core):
    d = os.path.join(args.tmp, 'restart-%s-%s' % (machine, core))
    finish(start(args, d, 'run', machine, core, ['if exist flag goto two', 'echo x > flag', 'lfbmove m', 'lfbmove s > a.txt',
                                                 'rs', ':two', 'lfbmove s > b.txt', 'exit']))
    a, b = text(d, 'a.txt'), text(d, 'b.txt')
    ok = 'at C0000000, pattern 1, VESA BIOS C0000000' in a and 'at E0000000' in b and 'VESA BIOS E0000000' in b
    return ok, a + '\n' + b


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


def state(args, machine, core):
    """the linear framebuffer is on in both sessions, at different places"""
    d = os.path.join(args.tmp, 'state-%s-%s' % (machine, core))
    shown = []
    for name, first, what in (('1', 'lfbmove m', 'SAVESTATE'), ('2', 'lfbmove l', 'LOADSTATE')):
        dbg = Debugger()
        p = start(args, d, name, machine, core, [first, 't'], dbg.port)
        try:
            dbg.accept()
            time.sleep(6)
            dbg.request('BREAK')
            time.sleep(0.5)
            r = dbg.request('EXEC %s %s' % (what, os.path.join(d, 'state.sav')))
            if 'ERR' in r.split('\n')[0]:
                return False, r
            dbg.request('EXEC RUN')
        except OSError as e:
            return False, 'debugger: %s' % e
        finally:
            finish(p, 40)
        shown.append(text(d, 's.txt', True))
    # -1: the prompt is written over the start of the pattern
    ok = all('at C0000000, pattern ' in s and 'pattern 0' not in s and s.endswith('VESA BIOS C0000000') for s in shown)
    return ok, '\n'.join(shown)


ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument('--dosbox', default=os.path.join(here, '..', '..', 'dosbox-x'))
ap.add_argument('--core', action='append', help='default: normal, full, dynamic_x86 and dynamic_rec; more than once')
ap.add_argument('--keep', action='store_true', help='keep the temporary directory')
args = ap.parse_args()
args.dosbox = os.path.abspath(args.dosbox)
cores = args.core or ['normal', 'full', 'dynamic_x86', 'dynamic_rec']
args.tmp = tempfile.mkdtemp(prefix='lfbmove.')
try:
    w = os.environ.get('WATCOM', os.path.expanduser('~/src/open-watcom-v2/rel'))
    env = dict(os.environ, WATCOM=w, INCLUDE=os.path.join(w, 'h'),
               PATH=os.pathsep.join([os.path.join(w, 'binl64'), os.path.join(w, 'binw'), os.environ['PATH']]))
    shutil.copy(os.path.join(here, 'lfbmove.c'), args.tmp)
    subprocess.run(['wcl386', '-q', '-bt=dos', '-l=causeway', '-fe=LFBMOVE.EXE', 'lfbmove.c'], cwd=args.tmp, env=env, check=True)
    last = cores[-1]
    jobs = [(state, m, last) for m in CARDS] + [(restart, m, last) for m in CARDS]
    jobs += [(moving, m, c) for m in CARDS for c in cores] + [(moving, m, last) for m in MORE]
    bad = 0
    with ThreadPoolExecutor(8) as ex:
        for (f, m, c), (ok, out) in zip(jobs, ex.map(lambda j: j[0](args, *j[1:]), jobs)):
            print('%-6s %s-%s-%s' % ('ok' if ok else 'FAILED', f.__name__, m, c))
            if not ok:
                bad += 1
                print('       ' + out.replace('\n', '\n       '))
    print('FAILED: %d' % bad if bad else 'PASSED')
finally:
    if args.keep:
        print(args.tmp)
    else:
        shutil.rmtree(args.tmp, ignore_errors=True)
sys.exit(1 if bad else 0)
