#!/bin/sh
# Boots the appliance image in QEMU (UEFI) and checks that the kiosk came up.
#
# Usage: qemu-boot-test.sh <buildroot-images-dir> [out-dir] [seconds]
#   Needs qemu-system-x86_64, OVMF (override with OVMF=...), mtools, e2fsprogs (debugfs), python3.
#
# The test boots a copy of the image. The copy's grub.cfg also logs to the serial port.
# After <seconds> it saves a screenshot, powers off, and reads the data partition. It passes when:
#   - the kernel reaches init and the session wrapper is never restarted (no dosbox-x crash loop);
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
trap 'rm -rf "$WORK"' EXIT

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
qemu-system-x86_64 -machine q35,accel="$ACCEL" -m 2048 -smp 2 \
    -bios "$OVMF" \
    -drive file="$DISK",format=raw,if=virtio \
    -vga std -display none \
    -serial file:"$OUT/serial.log" \
    -monitor unix:"$WORK/monitor",server,nowait \
    -no-reboot &
QEMU_PID=$!

sleep "$WAIT"

# Screenshot (PPM from the monitor, converted to PNG), then power off
python3 - "$WORK/monitor" "$WORK/screen.ppm" "$OUT/screen.png" <<'EOF'
import socket, struct, sys, time, zlib
mon, ppm, png = sys.argv[1:4]
s = socket.socket(socket.AF_UNIX)
s.connect(mon)
s.sendall(('screendump %s\n' % ppm).encode())
time.sleep(2)
s.sendall(b'quit\n')
time.sleep(1)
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
wait "$QEMU_PID" 2>/dev/null || true

# Read the data partition (LABEL=KIOSK_DATA, partition 3)
set -- $(part_bytes 3)
dd if="$DISK" of="$WORK/data.ext4" bs=1M iflag=skip_bytes,count_bytes skip="$1" count="$2" status=none
debugfs -R 'cat /logs/session.log' "$WORK/data.ext4" > "$OUT/session.log" 2>/dev/null || true

FAIL=0
check() { # <description> <command...>
    desc="$1"; shift
    if "$@"; then echo "PASS: $desc"; else echo "FAIL: $desc"; FAIL=1; fi
}
check "kernel reached init" grep -q 'Run /init\|Freeing unused kernel' "$OUT/serial.log"
check "session wrapper never restarted" sh -c "! grep -q 'kiosk-session-wrapper.sh.*exited' '$OUT/serial.log'"
check "catalog created on the data partition" sh -c "debugfs -R 'stat /catalog.db' '$WORK/data.ext4' 2>/dev/null | grep -q 'Size:'"
check "session log written" test -s "$OUT/session.log"
check "desktop OpenGL context" sh -c "grep 'OpenGL Version' '$OUT/session.log' | grep -qv 'OpenGL ES'"
grep 'OpenGL Version' "$OUT/session.log" || true
echo "Outputs: $OUT"
exit "$FAIL"
