#!/usr/bin/env python3
"""scsitest.py [--dosbox PATH] [--test TEST] [--exe PROGRAM.EXE] [--core CORE] [--savestate] [--keep]

Runs one of the test programs in DOSBox-X, with a CD-ROM image it makes as SCSI ID 3 and for the disk tests an empty hard disk image as ID 0.
The helpers are those of ../audiopci/apcitest.py.

--dosbox     the DOSBox-X binary (default: src/dosbox-x of this tree)
--test       cdrom: scsitest.c with [scsi] type=aha1542b (default)
             disk1542, disk1542cp, disk1520, disk1520pnp, disk974: scsidisk.c with type=aha1542b, aha1542cp, aha1520, aha1520pnp or am53c974
             bt948: bt948.c with type=bt948
             aspi: aspitest.c with the ASPI manager that is built into DOSBox-X
--type       another host adapter than the one of the test
--driver     aspi: load this ASPI manager (ASPI4DOS.SYS, ASPI2DOS.SYS) instead of the built-in one
--exe        the built program; without it it is built with Open Watcom
--core       the CPU core (default: auto)
--savestate  save a state while the program moves a lot of data, run on, then load it: every block must still be right.
             Needs a build with the debugger.
--keep       keep the work directory and print its path (it is deleted otherwise)

Exit status 0 if the test passes."""
import argparse, array, glob, os, shutil, struct, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True  # no __pycache__ in the source tree
sys.path.insert(0, os.path.join(HERE, '..', 'audiopci'))
import apcitest as ap

SECTORS = 3000
TYPES = {'aspi': 'aha1542b', 'cdrom': 'aha1542b', 'disk1542': 'aha1542b', 'disk1542cp': 'aha1542cp', 'disk1520': 'aha1520', 'disk1520pnp': 'aha1520pnp', 'disk974': 'am53c974', 'bt948': 'bt948'}

def make_iso(path):
    """an ISO 9660 image without files; the sectors from 32 on have 32 bit words that count up"""
    both16 = lambda v: struct.pack('<H', v) + struct.pack('>H', v)
    both32 = lambda v: struct.pack('<I', v) + struct.pack('>I', v)
    root = bytes([34, 0]) + both32(20) + both32(2048) + bytes([126, 12, 24, 0, 0, 0, 0, 2, 0, 0]) + both16(1) + b'\1\0'
    pvd = b'\1CD001\1\0' + b' ' * 32 + b'SCSITEST'.ljust(32) + bytes(8) + both32(SECTORS) + bytes(32)
    pvd += both16(1) + both16(1) + both16(2048) + both32(10) + struct.pack('<II', 18, 0) + struct.pack('>II', 19, 0) + root
    pvd = pvd.ljust(881, b' ') + b'\1\0'
    img = bytearray(32 * 2048)
    img[16 * 2048:16 * 2048 + len(pvd)] = pvd
    img[17 * 2048:17 * 2048 + 7] = b'\xffCD001\1'
    img[18 * 2048:18 * 2048 + 10] = b'\1\0' + struct.pack('<I', 20) + struct.pack('<H', 1) + b'\0\0'
    img[19 * 2048:19 * 2048 + 10] = b'\1\0' + struct.pack('>I', 20) + struct.pack('>H', 1) + b'\0\0'
    up = bytearray(root); up[33] = 1
    img[20 * 2048:20 * 2048 + 68] = root + up
    words = array.array('I', range(32 * 512, SECTORS * 512))
    if sys.byteorder == 'big': words.byteswap()
    with open(path, 'wb') as f:
        f.write(img)
        f.write(words.tobytes())

def savestate(ctl, work, result):
    try:
        ctl.accept(60)
        t0 = time.time()
        while not glob.glob(os.path.join(work, '[Rr][Ee][Aa][Dd][Ii][Nn][Gg].[Tt][Xx][Tt]')):
            if time.time() - t0 > 60: raise IOError('the reading did not start')
            time.sleep(0.02)
        time.sleep(0.3)
        sav = os.path.join(work, 'mid.sav')
        for what, wait in (('BREAK', 0.2), ('EXEC SAVESTATE ' + sav, 0), ('EXEC RUN', 0.4),
                           ('BREAK', 0.2), ('EXEC LOADSTATE ' + sav, 0), ('EXEC RUN', 0)):
            ok, lines = ctl.req(what)
            if not ok: raise IOError(what + ' failed: ' + ' / '.join(lines))
            time.sleep(wait)
        result.append('ok')
    except Exception as e:
        result.append('error: %s' % e)

def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[1])
    p.add_argument('--dosbox', default=os.path.join(ap.ROOT, 'src', 'dosbox-x'))
    p.add_argument('--test', default='cdrom', choices=('aspi', 'cdrom', 'disk1542', 'disk1542cp', 'disk1520', 'disk1520pnp', 'disk974', 'bt948'))
    p.add_argument('--type')
    p.add_argument('--driver')
    p.add_argument('--exe')
    p.add_argument('--core', default='auto')
    p.add_argument('--savestate', action='store_true')
    p.add_argument('--timeout', type=int, default=60)
    p.add_argument('--keep', action='store_true')
    a = p.parse_args()
    ap.HERE = HERE      # build() copies the source from there
    work = tempfile.mkdtemp(prefix='scsitest.')
    good = False
    try:
        prog = {'cdrom': 'scsitest', 'aspi': 'aspitest', 'bt948': 'bt948'}.get(a.test, 'scsidisk')
        if a.exe: shutil.copy(a.exe, os.path.join(work, prog + '.exe'))
        else: ap.build(work, prog + '.c', prog + '.exe')
        hdd = os.path.join(work, 'disk.img')
        with open(hdd, 'wb') as f: f.truncate(40 * 16 * 63 * 512)
        # scsitest.c wants nobody at ID 0
        disk = '' if a.test == 'cdrom' else 'imgmount 2 "%s" -fs none -size 512,63,16,40 -scsi 0\n' % hdd
        iso = os.path.join(work, 'test.iso')
        make_iso(iso)
        extra, result, th = '', [], None
        load = ''
        card = a.type or TYPES[a.test]
        scsi = 'iobase=334\n' if card == 'bt948' else ''    # an ISA address, as the tests of the AHA-1542 need
        if a.driver:
            shutil.copy(a.driver, os.path.join(work, 'ASPI.SYS'))
            load = 'device c:\\aspi.sys%s\n' % (' /p334' if card in ('aha1542b', 'aha1542cp') else '')
        if a.savestate:
            ctl = ap.Control()
            extra = 'mcp_server=%d\ndebugger headless=true\n' % ctl.port
            th = threading.Thread(target=savestate, args=(ctl, work, result), daemon=True)
            th.start()
        conf = os.path.join(work, 'test.conf')
        with open(conf, 'w') as f:
            f.write('[dosbox]\nmachine=svga_s3\nmemsize=32\nenable pci bus=true\ncaptures=%s\n%s'
                    '[cpu]\ncore=%s\ncputype=pentium\ncycles=50000\n'
                    '[scsi]\ntype=%s\n%saspi=%s\n[sblaster]\nsbtype=none\noplmode=none\n'
                    '[midi]\nmpu401=none\nmididevice=none\n'
                    '[autoexec]\nmount c "%s"\nimgmount d "%s" -t iso -scsi 3\n'
                    '%sc:\n%s%s %s\nexit\n'
                    % (work, extra, a.core, card, scsi, 'false' if a.driver else 'true', work, iso, disk, load, prog, a.test[4:] if prog == 'scsidisk' else '1542cp' if card == 'aha1542cp' else ''))
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        with open(os.path.join(work, 'dosbox.txt'), 'wb') as o:
            r = subprocess.run([a.dosbox, '-conf', conf, '-nopromptquit', '-nopromptfolder', '-fastlaunch'], cwd=work, env=env, stdout=o, stderr=o, timeout=a.timeout)
        logs = glob.glob(os.path.join(work, ''.join('[%s%s]' % (c.upper(), c) for c in prog) + '.[Ll][Oo][Gg]'))
        log = open(logs[0], errors='replace').read() if logs else '(no log, exit status %d)' % r.returncode
        print(log)
        good = log.rstrip().endswith('PASSED')
        if a.savestate:
            th.join(5)
            print('save state:', result)
            if result != ['ok']: good = False
    except subprocess.TimeoutExpired:
        print('DOSBox-X did not finish')
    finally:
        if a.keep: print('work directory:', work)
        else: shutil.rmtree(work, ignore_errors=True)
    print('PASSED' if good else 'FAILED')
    return 0 if good else 1

if __name__ == '__main__':
    sys.exit(main())
