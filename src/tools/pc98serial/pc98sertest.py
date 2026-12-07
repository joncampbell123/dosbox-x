#!/usr/bin/env python3
"""pc98sertest.py [--dosbox PATH] [--exe SERTEST.EXE] [--board pc-9801-101|pc-9861k] [--keep]

PC-98 RS-232C test: runs sertest.c in DOSBox-X with machine=pc98 and serial1=modem against a TCP server
started here on 127.0.0.1. The program programs the 8251 at ports 30h/32h itself, sends AT, dials the
server with ATDT, receives the server's line and sends its own, then does the same in FIFO mode (ports
130h-138h), checks V-FAST mode (port 13Ah) and the port 34h CD change interrupt when the server hangs up.
Then COM2 and COM3 of the extension board (serial2/serial3=modem) each dial their own server: interrupt
level jumper, receive through the RxRDY interrupt (IRQ 3, IRQ 12), send HELLO-FROM-COM2/3. On the
PC-9801-101 they then exchange FIFO-HOST / FIFO-COM2/3 in FIFO mode; on the PC-9861K the FIFO ports must
be absent.
Passes if every program run logs PASSED and the servers received what was sent.

--dosbox  the DOSBox-X binary (default: src/dosbox-x of this tree)
--exe     a built SERTEST.EXE; without it sertest.c is built with Open Watcom's wcl (WATCOM set, wcl on
          PATH, or Open Watcom in ~/src/open-watcom-v2/rel)
--board   the "pc-98 rs-232c board" setting (default pc-9801-101)
--keep    keep the work directory and print its path (it is deleted otherwise)

Exit status 0 if the test passes."""
import argparse, os, shutil, socket, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..', '..'))

def build(work):
    env = dict(os.environ)
    if 'WATCOM' not in env:
        guess = os.path.expanduser('~/src/open-watcom-v2/rel')
        if os.path.isdir(guess): env['WATCOM'] = guess
    if 'WATCOM' in env:
        w = env['WATCOM']
        env['PATH'] = os.path.join(w, 'binl64') + os.pathsep + os.path.join(w, 'binl') + os.pathsep + env['PATH']
        env.setdefault('INCLUDE', os.path.join(w, 'h'))
    if shutil.which('wcl', path=env['PATH']) is None:
        sys.exit('wcl (Open Watcom) not found: set WATCOM or pass --exe')
    shutil.copy(os.path.join(HERE, 'sertest.c'), work)
    # Open Watcom does not accept paths with spaces: build in the work directory with relative names
    r = subprocess.run(['wcl', '-q', '-bt=dos', '-ml', 'sertest.c', '-fe=sertest.exe'], cwd=work, env=env,
                       capture_output=True, text=True)
    if r.returncode != 0 or not os.path.exists(os.path.join(work, 'sertest.exe')):
        sys.exit('build failed:\n' + r.stdout + r.stderr)

def board_server(sock, result, hello, fifo):
    """COM2/COM3: accept one call, send FROM-HOST, wait for the HELLO line, on the PC-9801-101 send FIFO-HOST
    and wait for the FIFO line, hang up"""
    got = b''
    def wait_for(text):
        nonlocal got
        while text not in got:
            d = c.recv(100)
            if not d: break
            got += d
    try:
        sock.settimeout(90)
        c, _ = sock.accept()
        result['connected'] = True
        time.sleep(1.5)
        c.sendall(b'FROM-HOST\r\n')
        c.settimeout(10)
        wait_for(hello)
        if fifo:
            time.sleep(0.5)                 # the program switches to FIFO mode
            c.sendall(b'FIFO-HOST\r\n')
            wait_for(fifo)
        c.close()
    except (socket.timeout, OSError) as e:
        result['error'] = str(e)
    result['received'] = got

def listen():
    sock = socket.socket()
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(('127.0.0.1', 0)); sock.listen(1)
    return sock

def server(sock, result):
    """accept one call, exchange lines with the PC-98, hang up after its BYE"""
    got = b''
    def wait_for(text):
        nonlocal got
        while text not in got:
            d = c.recv(100)
            if not d: break
            got += d
    try:
        sock.settimeout(90)
        c, _ = sock.accept()
        result['connected'] = True
        time.sleep(1.5)                     # after the modem's CONNECT
        c.sendall(b'FROM-HOST\r\n')
        c.settimeout(10)
        wait_for(b'HELLO-FROM-PC98')
        time.sleep(0.5)                     # the program switches to FIFO mode
        c.sendall(b'FIFO-HOST\r\n')
        wait_for(b'FIFO-PC98')
        wait_for(b'BYE')
        time.sleep(0.5)
        result['received'] = got
        c.close()
    except (socket.timeout, OSError) as e:
        result['error'] = str(e)
        result['received'] = got

def limit_memory():
    try:
        import resource
        resource.setrlimit(resource.RLIMIT_AS, (4000000 * 1024, 4000000 * 1024))
    except (ImportError, ValueError, OSError):
        pass

def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[1])
    ap.add_argument('--dosbox', default=os.path.join(ROOT, 'src', 'dosbox-x'))
    ap.add_argument('--exe')
    ap.add_argument('--board', default='pc-9801-101', choices=('pc-9801-101', 'pc-9861k'))
    ap.add_argument('--keep', action='store_true')
    args = ap.parse_args()
    if not os.path.exists(args.dosbox):
        sys.exit('no DOSBox-X binary at %s (--dosbox)' % args.dosbox)

    work = tempfile.mkdtemp(prefix='pc98sertest.')
    try:
        if args.exe: shutil.copy(args.exe, os.path.join(work, 'sertest.exe'))
        else: build(work)

        sock = listen()
        port = sock.getsockname()[1]
        result = {}
        th = threading.Thread(target=server, args=(sock, result), daemon=True); th.start()
        boards = []
        for ch in (2, 3):
            bsock = listen()
            bres = {}
            fifo = b'FIFO-COM%d\r\n' % ch if args.board == 'pc-9801-101' else None
            bth = threading.Thread(target=board_server, args=(bsock, bres, b'HELLO-FROM-COM%d\r\n' % ch, fifo),
                                   daemon=True)
            bth.start()
            boards.append((ch, bsock, bres, bth))

        fsuffix = ' f' if args.board == 'pc-9801-101' else ''
        conf = os.path.join(work, 'test.conf')
        with open(conf, 'w') as f:
            f.write('[log]\nlogfile=%s\n[dosbox]\nmachine=pc98\nmemsize=16\n[pc98]\npc-98 rs-232c board=%s\n[cpu]\ncycles=max\n'
                    '[serial]\nserial1=modem\nserial2=modem\nserial3=modem\n'
                    '[autoexec]\nmount c "%s"\nc:\nsertest %d\nsertest %d 2%s\nsertest %d 3%s\nexit\n'
                    % (os.path.join(work, 'dosbox.log'), args.board, work, port,
                       boards[0][1].getsockname()[1], fsuffix, boards[1][1].getsockname()[1], fsuffix))
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        with open(os.path.join(work, 'dosbox.out'), 'w') as out:
            subprocess.run([args.dosbox, '-nopromptquit', '-nopromptfolder', '-fastlaunch', '-time-limit', '60',
                            '-conf', conf], env=env, stdout=out, stderr=subprocess.STDOUT, timeout=120,
                           preexec_fn=limit_memory if os.name == 'posix' else None)
        th.join(15); sock.close()
        for _, bsock, _, bth in boards:
            bth.join(15); bsock.close()

        logf = os.path.join(work, 'SERTEST.LOG')
        log = open(logf, errors='replace').read() if os.path.exists(logf) else ''
        print('DOS side (SERTEST.LOG):')
        print(''.join('  ' + l + '\n' for l in log.splitlines()) or '  (no log)')
        got = result.get('received', b'')
        print('server side: %s, received %r%s' % ('called' if result.get('connected') else 'no call', got,
                                                ', ' + result['error'] if 'error' in result else ''))
        ok = log.rstrip().endswith('PASSED') and all(t in got for t in (b'HELLO-FROM-PC98\r\n', b'FIFO-PC98\r\n', b'BYE'))
        for ch, _, bres, _ in boards:
            blogf = os.path.join(work, 'SERTEST%d.LOG' % ch)
            blog = open(blogf, errors='replace').read() if os.path.exists(blogf) else ''
            print('COM%d (SERTEST%d.LOG):' % (ch, ch))
            print(''.join('  ' + l + '\n' for l in blog.splitlines()) or '  (no log)')
            bgot = bres.get('received', b'')
            print('COM%d server side: %s, received %r%s' % (ch, 'called' if bres.get('connected') else 'no call', bgot,
                                                         ', ' + bres['error'] if 'error' in bres else ''))
            ok = ok and blog.rstrip().endswith('PASSED') and (b'HELLO-FROM-COM%d\r\n' % ch) in bgot
            if args.board == 'pc-9801-101': ok = ok and (b'FIFO-COM%d\r\n' % ch) in bgot
        print('PASSED' if ok else 'FAILED')
        if not ok and not args.keep:
            out = open(os.path.join(work, 'dosbox.log'), errors='replace').read() if \
                os.path.exists(os.path.join(work, 'dosbox.log')) else ''
            print('DOSBox-X log, serial lines:')
            for l in out.splitlines():
                if 'erial' in l or 'odem' in l: print('  ' + l)
        return 0 if ok else 1
    finally:
        if args.keep: print('work directory: %s' % work)
        else: shutil.rmtree(work, ignore_errors=True)

if __name__ == '__main__':
    sys.exit(main())
