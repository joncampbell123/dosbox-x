#!/bin/sh
# Boots the appliance image in QEMU (UEFI) and checks that the kiosk came up.
#
# Usage: qemu-boot-test.sh <buildroot-images-dir> [out-dir] [seconds]
#   Needs qemu-system-x86_64, OVMF (override with OVMF=...), mtools, e2fsprogs (debugfs), python3.
#
# The test boots a copy of the image. The copy's grub.cfg also logs to the serial port.
# After <seconds> it saves a screenshot, powers off, and reads the data partition. It passes when:
#   - the kernel reaches init without a panic, and dosbox-x never traps or segfaults;
#   - the session wrapper ran once: it rotates the log on every start and the copy starts
#     empty, so a session.log.1 means init respawned it (any crash, not only signals);
#   - DOSBox-X created the catalog and its session log on the data partition;
#   - the session log shows a desktop OpenGL context (not "OpenGL ES").
# Outputs in <out-dir>: serial.log, screen.png, session.log.
set -eu

IMAGES="${1:?usage: qemu-boot-test.sh <images-dir> [out-dir] [seconds]}"
OUT="${2:-$PWD/qemu-boot-test}"
WAIT="${3:-120}"
OVMF="${OVMF:-/usr/share/ovmf/OVMF.fd}"

mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
WORK="$(mktemp -d)"
QEMU_PID=
cleanup() {
    if [ -n "$QEMU_PID" ]; then kill "$QEMU_PID" 2>/dev/null || true; fi
    rm -rf "$WORK"
}
trap cleanup EXIT
trap 'exit 130' INT TERM  # dash skips the EXIT trap on signal death; exiting runs it

DISK="$WORK/disk.img"
cp "$IMAGES/dosbox-x-kiosk-appliance.img" "$DISK"

# Byte offset and size of GPT partition <n> (1-based)
part_bytes() {
    python3 - "$DISK" "$1" <<'EOF'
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

# Log to the serial port in the test copy only. The last console= becomes /dev/console, so
# BusyBox init's respawn messages go to the serial log too.
set -- $(part_bytes 1)
ESP="$DISK@@$1"
mtype -i "$ESP" ::EFI/BOOT/grub.cfg \
    | sed 's/ quiet loglevel=0/ console=tty1 console=ttyS0,115200/' > "$WORK/grub.cfg"
grep -q 'console=ttyS0' "$WORK/grub.cfg" || { echo "FAIL: could not patch grub.cfg"; exit 1; }
mcopy -o -i "$ESP" "$WORK/grub.cfg" ::EFI/BOOT/grub.cfg

ACCEL=tcg
if [ -w /dev/kvm ]; then ACCEL=kvm; fi

echo "Booting ($ACCEL) for ${WAIT}s..."
# -cpu max: the image targets core2 (BR2_x86_core2), and TCG's default qemu64 CPU lacks SSSE3
qemu-system-x86_64 -machine q35,accel="$ACCEL" -cpu max -m 2048 -smp 2 \
    -bios "$OVMF" \
    -drive file="$DISK",format=raw,if=virtio \
    -vga std -display none \
    -serial file:"$OUT/serial.log" \
    -monitor unix:"$WORK/monitor",server,nowait \
    -no-reboot &
QEMU_PID=$!

sleep "$WAIT"

# Screenshot (PPM from the monitor, converted to PNG), then power off. Each command waits for
# the monitor's next "(qemu)" prompt, so the PPM is complete before it is read. If QEMU has
# already exited (the guest powered off or rebooted), there is nothing to capture.
python3 - "$WORK/monitor" "$WORK/screen.ppm" "$OUT/screen.png" <<'EOF' || true
import socket, struct, sys, zlib
mon, ppm, png = sys.argv[1:4]
s = socket.socket(socket.AF_UNIX)
s.settimeout(60)
try:
    s.connect(mon)
except OSError:
    print('QEMU had already exited: no screenshot')
    sys.exit(1)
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
s.sendall(('screendump %s\n' % ppm).encode())
until_prompt()
s.sendall(b'quit\n')
s.close()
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
EOF
# Give QEMU 30 s to act on "quit", then kill it
i=0
while kill -0 "$QEMU_PID" 2>/dev/null && [ "$i" -lt 30 ]; do sleep 1; i=$((i + 1)); done
kill "$QEMU_PID" 2>/dev/null || true
wait "$QEMU_PID" 2>/dev/null || true
QEMU_PID=

# Read the data partition (LABEL=KIOSK_DATA, partition 3). The guest was not unmounted:
# replay the ext4 journal first, since debugfs reads only checkpointed metadata.
set -- $(part_bytes 3)
dd if="$DISK" of="$WORK/data.ext4" bs=1M iflag=skip_bytes,count_bytes skip="$1" count="$2" status=none
e2fsck -fy "$WORK/data.ext4" >/dev/null 2>&1 || true
debugfs -R 'cat /logs/session.log' "$WORK/data.ext4" > "$OUT/session.log" 2>/dev/null || true

SERIAL="$OUT/serial.log"
DATA="$WORK/data.ext4"
FAIL=0
check() { # <description> <command...>
    desc="$1"; shift
    if "$@"; then echo "PASS: $desc"; else echo "FAIL: $desc"; FAIL=1; fi
}
exists_on_data() { debugfs -R "stat $1" "$DATA" 2>/dev/null | grep -q 'Size:'; }
wrapper_started_once() { ! exists_on_data /logs/session.log.1; }
check "kernel reached init" grep -q 'Run /init\|Freeing unused kernel' "$SERIAL"
check "no kernel panic" sh -c '! grep -q "Kernel panic" "$1"' _ "$SERIAL"
check "dosbox-x never trapped or segfaulted" \
    sh -c '! grep -q "traps: dosbox-x\|dosbox-x\[[0-9]*\]: segfault" "$1"' _ "$SERIAL"
check "session wrapper started once (no session.log.1)" wrapper_started_once
check "catalog created on the data partition" exists_on_data /catalog.db
check "session log written" test -s "$OUT/session.log"
# -a: after the hard power-off, delayed allocation can leave NUL blocks in the log
# Desktop GL reports a bare version ("4.5 (Compatibility Profile) Mesa ..."); GLES reports
# "OpenGL ES 3.2 ...", and a failed context logs "(null)"
check "desktop OpenGL context" grep -aq "OpenGL Version : [0-9]" "$OUT/session.log"
grep -a 'OpenGL Version' "$OUT/session.log" || true
echo "Outputs: $OUT"
exit "$FAIL"
