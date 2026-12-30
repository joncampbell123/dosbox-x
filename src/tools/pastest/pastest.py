#!/usr/bin/env python3
"""pastest.py [--dosbox PATH] [--type pas|pasplus|pas16] [--driver MVSOUND.SYS] [--core CORE] [--keep]

Runs pastest.c in DOSBox-X: the DOS driver of the Pro AudioSpectrum that is built into DOSBox-X, or Media Vision's.
The helpers are those of ../audiopci/apcitest.py.

--dosbox     the DOSBox-X binary (default: src/dosbox-x of this tree)
--type       the card, [sblaster] sbtype (default: pas16)
--driver     load this MVSOUND.SYS instead of the built-in driver
--options    options for it, such as "D:3 Q:7"
--irq, --dma [sblaster] pas irq and pas dma
--core       the CPU core (default: auto)
--exe        the built program; without it it is built with Open Watcom
--savestate  test save states instead: a state is loaded in the same process, and in a new one that was started with
             another IRQ and DMA channel. The sound has to have the same level afterwards.
--levels     measure how loud FM music and digital sound are, on all three cards. They have to be the same on all of them,
             50% has to be less than 100%, and 0% silent.
--record     record the 1 kHz tone of "recording source" with the PCM of the card, in all formats it has
--mixer      record FM music, a CD, the PC speaker and "recording source" with different settings of the input mixer. Needs
             genisoimage.
--parts      the parts to run (default: functions device blocks keys)
--set        more lines for [sblaster], separated by ;
--keep       keep the work directory and print its path (it is deleted otherwise)

Exit status 0 if the test passes."""
import argparse, array, glob, os, shutil, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True  # no __pycache__ in the source tree
sys.path.insert(0, os.path.join(HERE, '..', 'audiopci'))
import apcitest as ap

def config(a, d, card, load, command, dosbox=''):
    return ('[dosbox]\nmachine=svga_s3\nmemsize=16\ncaptures=%s\n%s'
            '[cpu]\ncore=%s\ncputype=pentium\ncycles=20000\n'
            '[sblaster]\nsbtype=%s\n%s'
            '[midi]\nmpu401=none\nmididevice=none\n'
            '[autoexec]\nmount c "%s"\nc:\n%s%s\nexit\n' % (d, dosbox, a.core, a.type, card, d, load, command))

def find(d, name):
    return next((os.path.join(d, f) for f in os.listdir(d) if f.lower() == name), None)

def level(name):
    """the usual amplitude of the test tone, a square wave"""
    s = array.array('h')
    with open(name, 'rb') as f: b = f.read()
    s.frombytes(b[:len(b) // 4 * 4])
    loud = sorted(abs(x) for x in s[::2] if abs(x) > 200)
    return loud[len(loud) // 2] if len(loud) > 10000 else 0

def bursts(name):
    """the sounds in a recording: (length in ms, effective level)"""
    s = array.array('h')
    with open(name, 'rb') as f: b = f.read()
    s.frombytes(b[:len(b) // 4 * 4])
    n, found, quiet = 441 * 2, [], 99                       # 20 ms, left
    for i in range(0, len(s) - 2 * n, 2 * n):
        w = s[i:i + 2 * n:2]
        mean = sum(w) / len(w)
        rms = (sum((x - mean) ** 2 for x in w) / len(w)) ** 0.5
        if rms < 60:
            quiet += 1
            continue
        if quiet > 7: found.append([])                      # shorter gaps are from the recording
        quiet = 0
        found[-1].append(rms)
    return [(len(f) * 20, round(sorted(f)[len(f) // 2])) for f in found if len(f) > 8]

def levels(a, work, load, card):
    good, runs, table = True, [], {}
    for card_type in ('pas', 'pasplus', 'pas16'):
        d = os.path.join(work, card_type)
        os.mkdir(d)
        shutil.copy(os.path.join(work, 'pastest.exe'), d)
        if a.driver: shutil.copy(a.driver, os.path.join(d, 'MVSOUND.SYS'))
        conf, raw = os.path.join(d, 'test.conf'), os.path.join(d, 'sound.raw')
        a.type = card_type
        with open(conf, 'w') as f:
            f.write(config(a, d, card, load, 'pastest levels') + '[mixer]\nrate=44100\n')
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='disk', SDL_DISKAUDIOFILE=raw, SDL_DISKAUDIODELAY='22')
        o = open(os.path.join(d, 'dosbox.txt'), 'wb')
        runs.append((card_type, raw, d, subprocess.Popen([a.dosbox, '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch'],
                     cwd=d, env=env, stdout=o, stderr=o)))
    end = time.time() + a.timeout
    for card_type, raw, d, proc in runs:
        try:
            proc.wait(max(1, end - time.time()))
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            print('DOSBox-X did not finish')
            good = False
        b = bursts(raw) if os.path.exists(raw) else []
        print('%-8s %s' % (card_type, '  '.join('%d ms: %d' % x for x in b)))
        table[card_type] = [x[1] for x in b]
    # FM 100%, FM 50%, FM 100% after the mute key was pressed twice, digital sound 100% and 50%
    for card_type, v in table.items():
        if len(v) != 5: print(card_type, 'has %d sounds instead of 5' % len(v)); good = False
        elif not (v[1] < v[0] * 0.8 and abs(v[2] - v[0]) < v[0] * 0.05 and v[4] < v[3] * 0.8): print(card_type, 'has wrong levels'); good = False
        elif len(table['pas16']) == 5 and any(abs(x - y) > y * 0.1 for x, y in zip(v[::3], table['pas16'][::3])):
            print(card_type, 'is not as loud as pas16'); good = False
    return good

def recordings(d, card_type):
    """the recordings of record() in pastest.c: the 1 kHz tone has an amplitude of 16384"""
    good = True
    for bits, channels in ((8, 1), (8, 2), (16, 1), (16, 2))[:4 if card_type == 'pas16' else 2]:
        name = find(d, 'rec%u_%u.raw' % (bits, channels))
        if not name: print('no recording with %u bit, %u channels' % (bits, channels)); good = False; continue
        with open(name, 'rb') as f: b = f.read()
        s = [(x - 128) * 256 for x in b] if bits == 8 else array.array('h', b)
        rate = 1193180 / (1193180 // 22050 // channels * channels)
        for c in range(channels):
            level, rest = ap.fit(s[c::channels], rate)
            print('%2u bit, channel %u of %u: 1 kHz tone %.0f, the rest %.0f' % (bits, c + 1, channels, level, rest))
            if abs(level - 16384) > 330 or rest > (160 if bits == 8 else 33): good = False
    return good

# record_mixer() in pastest.c: what is recorded, 1 = as loud as it is
MIXES = (('as the driver starts', 1, 1, 1, 0), ('FM only', 1, 0, 0, 0), ('line input only', 0, 1, 0, 0), ('CD only', 0, 0, 1, 0),
         ('microphone only', 0, 1, 0, 0), ('FM and CD at 50%', 0.5, 0, 0.5, 0), ('FM and CD on the output mixer', 0, 0, 0, 0),
         ('FM only, the volume at 0', 1, 0, 0, 0), ('PC speaker only', 0, 0, 0, 1))

def mixes(d, card_type):
    good, rate = True, 1193180 / (1193180 // 22050 // 2 * 2)
    for i, (what, fm, source, cd, speaker) in enumerate(MIXES):
        name = find(d, 'mix%u.raw' % i)
        if not name: print('FAIL no recording,', what); good = False; continue
        with open(name, 'rb') as f: b = f.read()
        s = array.array('h', b) if card_type == 'pas16' else [(x - 128) * 256 for x in b]
        ok, text = True, []
        for c, side in enumerate(('left', 'right')):
            x = s[c::2][:4096]
            # the speaker has a level of its own, and an own weakness: its sound is squeezed when a program reads the DMA counter
            got = [ap.amplitude(x, f, rate) for f in (171.8, 1000, 2000, 600.2)]
            for g, want in zip(got, (6075 * fm, 16384 * source, (8000, 4000)[c] * cd)):
                if abs(g - want) > (want * 0.03 if want else 90): ok = False
            if (got[3] < 2500) if speaker else (got[3] > 90): ok = False
            text.append('%s: FM %.0f, source %.0f, CD %.0f, speaker %.0f' % (side, *got))
        print('%s %s: %s' % ('ok  ' if ok else 'FAIL', what, '; '.join(text)))
        good = good and ok
    return good

def savestate(a, work, load, card):
    """run 1 saves a state and loads it, run 2 is a new process that loads it"""
    good, levels, d, sav = True, [], work, os.path.join(work, 'test.sav')
    other = '' if a.type == 'pas' else 'pas irq=11\npas dma=1\n'
    if a.driver: shutil.copy(a.driver, os.path.join(d, 'MVSOUND.SYS'))
    for run in 1, 2:
        ctl = ap.Control()
        conf, raw = os.path.join(d, 'run%d.conf' % run), os.path.join(d, 'run%d.raw' % run)
        with open(conf, 'w') as f:
            f.write(config(a, d, card if run == 1 else other, load if run == 1 else '', 'pastest ' + ('s' if run == 1 else 'w'),
                           'mcp_server=%d\ndebugger headless=true\n' % ctl.port))
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='disk', SDL_DISKAUDIOFILE=raw, SDL_DISKAUDIODELAY='22')
        with open(os.path.join(d, 'run%d.txt' % run), 'wb') as o:
            proc = subprocess.Popen([a.dosbox, '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch'], cwd=d, env=env, stdout=o, stderr=o)
        def wait_for(name):
            end = time.time() + a.timeout
            while not find(d, name):
                if time.time() > end or proc.poll() is not None: raise IOError('no ' + name)
                time.sleep(0.02)
        def debugger(*commands):
            for c in commands:
                ok, _ = ctl.req(c)
                if not ok: raise IOError(c + ' failed')
                if c == 'BREAK': time.sleep(0.2)
        try:
            ctl.accept(a.timeout)
            if run == 1:
                wait_for('save.now')
                time.sleep(0.4)
                debugger('BREAK', 'EXEC SAVESTATE ' + sav, 'EXEC RUN')
                wait_for('load.now')
            else:
                wait_for('wait.now')
            time.sleep(0.3)
            debugger('BREAK', 'EXEC LOADSTATE ' + sav, 'EXEC RUN')
            proc.wait(a.timeout)
        except (OSError, subprocess.TimeoutExpired) as e:
            print('run %d: %s' % (run, e))
            good = False
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        log = find(d, 'pastest.log')
        print('Save state, %s:' % ('the same process' if run == 1 else 'a new process'))
        text = open(log, errors='replace').read() if log else '(no log)'
        print(text)
        if not text.rstrip().endswith('PASSED'): good = False
        if log: os.rename(log, os.path.join(d, 'run%d.log' % run))
        levels.append(level(raw))
        if not os.path.exists(sav): break
    print('level of the sound:', levels)
    if len(levels) != 2 or 0 in levels or abs(levels[0] - levels[1]) > levels[0] // 20: good = False
    return good

def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[1])
    p.add_argument('--dosbox', default=os.path.join(ap.ROOT, 'src', 'dosbox-x'))
    p.add_argument('--type', default='pas16', choices=('pas', 'pasplus', 'pas16'))
    p.add_argument('--driver')
    p.add_argument('--options', default='')
    p.add_argument('--irq')
    p.add_argument('--dma')
    p.add_argument('--core', default='auto')
    p.add_argument('--exe')
    p.add_argument('--set', default='')
    p.add_argument('--savestate', action='store_true')
    p.add_argument('--levels', action='store_true')
    p.add_argument('--record', action='store_true')
    p.add_argument('--mixer', action='store_true')
    p.add_argument('--parts', nargs='*', default=['functions', 'device', 'blocks', 'keys'])
    p.add_argument('--timeout', type=int, default=60)
    p.add_argument('--keep', action='store_true')
    a = p.parse_args()
    ap.HERE = HERE      # build() copies the source from there
    work = tempfile.mkdtemp(prefix='pastest.')
    good = True
    try:
        if a.exe: shutil.copy(a.exe, os.path.join(work, 'pastest.exe'))
        else: ap.build(work, 'pastest.c', 'pastest.exe', False)
        load = ''
        if a.driver: load = 'device c:\\mvsound.sys %s\n' % a.options
        card = ''.join(l + '\n' for l in a.set.split(';') if l)
        if a.irq: card += 'pas irq=%s\n' % a.irq
        if a.dma: card += 'pas dma=%s\n' % a.dma
        if a.savestate or a.levels:
            good = (levels if a.levels else savestate)(a, work, load, card)
            print('PASSED' if good else 'FAILED')
            return 0 if good else 1
        if a.record:
            a.parts = ['record']
            card += 'recording source=1khz tone\n'
        if a.mixer:
            a.parts = ['mixer %u' % ap.audio_cd(work)]
            load += 'imgmount d "%s" -t cdrom\n' % os.path.join(work, 'cd.cue')
            card += 'recording source=1khz tone\n'
        runs = []
        for part in a.parts:                    # all at once
            d = os.path.join(work, part.split()[0])
            os.mkdir(d)
            shutil.copy(os.path.join(work, 'pastest.exe'), d)
            if a.driver: shutil.copy(a.driver, os.path.join(d, 'MVSOUND.SYS'))
            conf = os.path.join(d, 'test.conf')
            with open(conf, 'w') as f:
                f.write(config(a, d, card, load, 'pastest ' + part))
            env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
            o = open(os.path.join(d, 'dosbox.txt'), 'wb')
            runs.append((d, subprocess.Popen([a.dosbox, '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch'], cwd=d, env=env, stdout=o, stderr=o)))
        end = time.time() + a.timeout
        for d, proc in runs:
            try:
                proc.wait(max(1, end - time.time()))
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
                print('DOSBox-X did not finish')
            logs = glob.glob(os.path.join(d, '[Pp][Aa][Ss][Tt][Ee][Ss][Tt].[Ll][Oo][Gg]'))
            log = open(logs[0], errors='replace').read() if logs else '(no log)'
            print(log)
            if not log.rstrip().endswith('PASSED'): good = False
            if a.record and not recordings(d, a.type): good = False
            if a.mixer and not mixes(d, a.type): good = False
    finally:
        if a.keep: print('work directory:', work)
        else: shutil.rmtree(work, ignore_errors=True)
    print('PASSED' if good else 'FAILED')
    return 0 if good else 1

if __name__ == '__main__':
    sys.exit(main())
