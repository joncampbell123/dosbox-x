# Shared helpers for the appliance QEMU tests (qemu-boot-test.sh, qemu-powercut-test.sh,
# qemu-firstrun-test.sh).
# Source it after setting WORK (a private temporary directory). POSIX sh.
#
# Needs qemu-system-x86_64, OVMF (override with OVMF=...), mtools, e2fsprogs (debugfs), python3.

OVMF="${OVMF:-/usr/share/ovmf/OVMF.fd}"
QEMU_PID=

# Byte offset and size of GPT partition <n> (1-based) of disk image <disk>
part_bytes() { # <disk> <n>
    python3 - "$1" "$2" <<'EOF'
import struct, sys
with open(sys.argv[1], 'rb') as f:
    f.seek(512)
    hdr = f.read(92)
    assert hdr[:8] == b'EFI PART', 'no GPT header'
    entries_lba, _count, entry_size = struct.unpack_from('<QII', hdr, 72)
    f.seek(entries_lba * 512 + (int(sys.argv[2]) - 1) * entry_size)
    first, last = struct.unpack_from('<QQ', f.read(entry_size), 32)
    print(first * 512, (last - first + 1) * 512)
EOF
}

# Log to the serial port too, in this disk copy only. The last console= becomes /dev/console, so
# BusyBox init's respawn messages go to the serial log as well.
ql_patch_grub() { # <disk>
    set -- "$1" $(part_bytes "$1" 1)
    ql_esp="$1@@$2"
    mtype -i "$ql_esp" ::EFI/BOOT/grub.cfg \
        | sed 's/ quiet loglevel=0/ console=tty1 console=ttyS0,115200/' > "$WORK/grub.cfg"
    grep -q 'console=ttyS0' "$WORK/grub.cfg" || { echo "FAIL: could not patch grub.cfg"; return 1; }
    mcopy -o -i "$ql_esp" "$WORK/grub.cfg" ::EFI/BOOT/grub.cfg
}

# Starts QEMU in the background on <disk>, the serial port logged to <serial-log>; sets QEMU_PID.
# The monitor socket is $WORK/monitor.
ql_start() { # <disk> <serial-log>
    ql_accel=tcg
    if [ -w /dev/kvm ]; then ql_accel=kvm; fi
    rm -f "$WORK/monitor"
    # -cpu max: the image targets core2 (BR2_x86_core2), and TCG's default qemu64 CPU lacks SSSE3
    qemu-system-x86_64 -machine q35,accel="$ql_accel" -cpu max -m 2048 -smp 2 \
        -bios "$OVMF" \
        -drive file="$1",format=raw,if=virtio \
        -vga std -display none \
        -serial file:"$2" \
        -monitor unix:"$WORK/monitor",server,nowait \
        -no-reboot &
    QEMU_PID=$!
    QL_ACCEL="$ql_accel"
}

# Cuts power: the monitor's "quit" stops the VM at once (no guest shutdown, nothing flushed by
# the guest). With <png>, first saves a screenshot (a failed screenshot is reported, not fatal).
# Kills QEMU if it has not exited within 30 s (a hung or failed monitor: the kill is the cut).
# Fails (returns 1) only when there was no running VM to cut: QEMU had already stopped (a panic
# or reboot under -no-reboot, a crash).
ql_power_off() { # [png]
    ql_cut=0
    python3 - "$WORK/monitor" "$WORK/screen.ppm" "${1:-}" <<'EOF' || ql_cut=$?
import socket, struct, sys, zlib
mon, ppm, png = sys.argv[1:4]
s = socket.socket(socket.AF_UNIX)
s.settimeout(60)
try:
    s.connect(mon)
except OSError:
    print('QEMU had already exited: nothing to cut')
    sys.exit(2)
buf = b''
def until_prompt():
    global buf
    while b'(qemu)' not in buf:
        chunk = s.recv(4096)
        if not chunk:
            break
        buf += chunk
    buf = buf.split(b'(qemu)', 1)[-1]
until_prompt()  # banner
if png:
    # Each command waits for the next "(qemu)" prompt, so the PPM is complete before it is read
    s.sendall(('screendump %s\n' % ppm).encode())
    until_prompt()
s.sendall(b'quit\n')
s.close()
if png:
    try:
        data = open(ppm, 'rb').read()
        parts = data.split(b'\n', 3)  # P6, "w h", maxval, pixels
        w, h = map(int, parts[1].split())
        pixels = parts[3]
        rows = b''.join(b'\x00' + pixels[y * w * 3:(y + 1) * w * 3] for y in range(h))
        def chunk(kind, body):
            return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body) & 0xffffffff)
        with open(png, 'wb') as f:
            f.write(b'\x89PNG\r\n\x1a\n')
            f.write(chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)))
            f.write(chunk(b'IDAT', zlib.compress(rows, 9)))
            f.write(chunk(b'IEND', b''))
    except Exception as e:  # The cut happened; only the screenshot is missing
        print('no screenshot: %s' % e)
EOF
    # POSIX sh has no local variables: ql_ names stay clear of the callers' (a test's loop counter)
    if [ "$ql_cut" -ne 0 ] && [ "$ql_cut" -ne 2 ]; then
        # The monitor failed before "quit" went through. If QEMU is still running, the kill here
        # is the cut; if it is gone, it stopped on its own (it exited between the connect and
        # "quit"): nothing was cut. The pause lets a QEMU that is already exiting finish (and an
        # unreaped one would still answer kill -0, so ask ps for its state). The kill itself
        # decides: it is the cut only if it reached a running QEMU.
        sleep 1
        if [ "$(ps -o stat= -p "$QEMU_PID" 2>/dev/null | cut -c1)" != Z ] && kill -KILL "$QEMU_PID" 2>/dev/null; then
            echo "QEMU monitor failed (python exit $ql_cut); killed QEMU instead"
            ql_cut=0
        else
            echo "QEMU stopped on its own before the cut (monitor exit $ql_cut)"
            ql_cut=2
        fi
    fi
    ql_wait=0
    while kill -0 "$QEMU_PID" 2>/dev/null && [ "$ql_wait" -lt 30 ]; do sleep 1; ql_wait=$((ql_wait + 1)); done
    kill "$QEMU_PID" 2>/dev/null || true
    wait "$QEMU_PID" 2>/dev/null || true
    QEMU_PID=
    [ "$ql_cut" -ne 2 ]
}

# Sends human-monitor commands to the running VM, one per argument, each waiting for the next
# prompt. Fails when the monitor cannot be reached (QEMU stopped). Used for "sendkey <keys>"
# (QEMU key names, e.g. "shift", "ctrl-f12") and by ql_screendump.
ql_monitor() { # <command>...
    python3 - "$WORK/monitor" "$@" <<'EOF'
import socket, sys
s = socket.socket(socket.AF_UNIX)
s.settimeout(60)
s.connect(sys.argv[1])
buf = b''
def until_prompt():
    global buf
    while b'(qemu)' not in buf:
        chunk = s.recv(4096)
        if not chunk:  # QEMU closed the monitor before answering
            raise SystemExit('monitor closed before the (qemu) prompt')
        buf += chunk
    buf = buf.split(b'(qemu)', 1)[-1]
until_prompt()  # banner
for cmd in sys.argv[2:]:
    s.sendall((cmd + '\n').encode())
    until_prompt()
s.close()
EOF
}

# Saves the VM's screen as <png> without stopping it. A failed screenshot is reported, not fatal.
ql_screendump() { # <png>
    rm -f "$WORK/shot.ppm"
    ql_monitor "screendump $WORK/shot.ppm" || { echo "no screenshot: monitor unreachable"; return 0; }
    python3 - "$WORK/shot.ppm" "$1" <<'EOF' || echo "no screenshot: conversion failed"
import struct, sys, zlib
data = open(sys.argv[1], 'rb').read()
parts = data.split(b'\n', 3)  # P6, "w h", maxval, pixels
w, h = map(int, parts[1].split())
pixels = parts[3]
rows = b''.join(b'\x00' + pixels[y * w * 3:(y + 1) * w * 3] for y in range(h))
def chunk(kind, body):
    return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body) & 0xffffffff)
with open(sys.argv[2], 'wb') as f:
    f.write(b'\x89PNG\r\n\x1a\n')
    f.write(chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)))
    f.write(chunk(b'IDAT', zlib.compress(rows, 9)))
    f.write(chunk(b'IEND', b''))
EOF
}

# Copies the data partition (KIOSK_DATA, partition 3) of <disk> to <file> and checks it the way
# the appliance does at boot, but forced: e2fsck -fp replays the journal (the guest never
# unmounted it) and fixes what a power cut normally leaves (orphan inodes, counters), exiting 0
# or 1; real damage makes it exit 4 or more. QL_FSCK_RC is that exit code. Then -fy fixes
# whatever is left, so debugfs (which reads only checkpointed metadata) can read the copy.
# QL_DATA_PART_BYTES is the partition size.
ql_extract_data() { # <disk> <file>
    set -- "$1" "$2" $(part_bytes "$1" 3)
    QL_DATA_PART_BYTES="$4"
    dd if="$1" of="$2" bs=1M iflag=skip_bytes,count_bytes skip="$3" count="$4" status=none
    QL_FSCK_RC=0
    e2fsck -fp "$2" >/dev/null 2>&1 || QL_FSCK_RC=$?
    e2fsck -fy "$2" >/dev/null 2>&1 || true
}

# Writes <file> (a data partition copy) back over partition 3 of <disk>
ql_store_data() { # <disk> <file>
    set -- "$1" "$2" $(part_bytes "$1" 3)
    dd if="$2" of="$1" bs=1M oflag=seek_bytes seek="$3" conv=notrunc status=none
}

# The session log from a data partition copy: svlogd's rotated files (@<timestamp>.s, oldest
# first by name), then current
ql_session_log() { # <data-file> <out>
    : > "$2"
    for ql_f in $(debugfs -R 'ls -l /logs' "$1" 2>/dev/null | awk '{print $NF}' | grep '^@.*\.[su]$' | sort); do
        debugfs -R "cat /logs/$ql_f" "$1" >> "$2" 2>/dev/null || true
    done
    debugfs -R 'cat /logs/current' "$1" >> "$2" 2>/dev/null || true
}
