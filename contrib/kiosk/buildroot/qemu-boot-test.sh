#!/bin/sh
# Boots the appliance image in QEMU (UEFI) and checks that the kiosk came up.
#
# Usage: [GROW=<size>] qemu-boot-test.sh <buildroot-images-dir> [out-dir] [seconds]
#   Needs qemu-system-x86_64, OVMF (override with OVMF=...), mtools, e2fsprogs (debugfs), python3.
#   GROW (e.g. 2G) enlarges the disk copy first, like writing the image to a bigger disk.
#
# The test boots a copy of the image. The copy's grub.cfg also logs to the serial port.
# After <seconds> it saves a screenshot, powers off, and reads the data partition. It passes when:
#   - the kernel reaches init without a panic, and dosbox-x never traps or segfaults;
#   - the data partition was checked (e2fsck) and mounted at boot;
#   - the session wrapper started exactly once (it logs one start line per start, so a second
#     one means init respawned it after any crash, not only signals), as the kiosk user;
#   - DOSBox-X created the catalog and its session log (svlogd's logs/current) on the data
#     partition, and the log shows a desktop OpenGL context (not "OpenGL ES");
#   - MIDI opened through FluidSynth with a soundfont (the VM has no sound card: QEMU's HDA
#     codecs don't probe under TCG, so audio output itself is not exercised);
#   - with GROW: the data partition and its filesystem grew into the added space.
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
GROW="${GROW:-}"
if [ -n "$GROW" ]; then truncate -s "+$GROW" "$DISK"; fi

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
DATA_PART_BYTES="$2"
dd if="$DISK" of="$WORK/data.ext4" bs=1M iflag=skip_bytes,count_bytes skip="$1" count="$2" status=none
e2fsck -fy "$WORK/data.ext4" >/dev/null 2>&1 || true
# The session log: svlogd's rotated files (@<timestamp>.s, oldest first by name) then current
: > "$OUT/session.log"
for f in $(debugfs -R 'ls -l /logs' "$WORK/data.ext4" 2>/dev/null | awk '{print $NF}' | grep '^@.*\.[su]$' | sort); do
    debugfs -R "cat /logs/$f" "$WORK/data.ext4" >> "$OUT/session.log" 2>/dev/null || true
done
debugfs -R 'cat /logs/current' "$WORK/data.ext4" >> "$OUT/session.log" 2>/dev/null || true

SERIAL="$OUT/serial.log"
DATA="$WORK/data.ext4"
FAIL=0
check() { # <description> <command...>
    desc="$1"; shift
    if "$@"; then echo "PASS: $desc"; else echo "FAIL: $desc"; FAIL=1; fi
}
exists_on_data() { debugfs -R "stat $1" "$DATA" 2>/dev/null | grep -q 'Size:'; }
wrapper_starts() { grep -ac 'kiosk-session-wrapper: start' "$OUT/session.log" || true; }
fs_bytes() { # block count x block size of the data filesystem
    # %.0f: mawk prints large products like 3.22123e+09 with plain print
    dumpe2fs -h "$DATA" 2>/dev/null | awk -F: '/^Block count/ {c=$2} /^Block size/ {s=$2} END {printf "%.0f\n", c*s}'
}
data_grew() {
    image_bytes=$(stat -c %s "$IMAGES/dosbox-x-kiosk-appliance.img")
    fs=$(fs_bytes)
    # The partition took the added space, and the filesystem fills the partition (within 1%)
    [ "$DATA_PART_BYTES" -gt $(( 1073741824 + $(numfmt --from=iec "$GROW") / 2 )) ] &&
        [ "$fs" -gt $(( DATA_PART_BYTES / 100 * 99 )) ] &&
        echo "  data partition $(( DATA_PART_BYTES / 1048576 )) MiB, filesystem $(( fs / 1048576 )) MiB (image $(( image_bytes / 1048576 )) MiB)"
}
check "kernel reached init" grep -q 'Run /init\|Freeing unused kernel' "$SERIAL"
check "no kernel panic" sh -c '! grep -q "Kernel panic" "$1"' _ "$SERIAL"
check "dosbox-x never trapped or segfaulted" \
    sh -c '! grep -q "traps: dosbox-x\|dosbox-x\[[0-9]*\]: segfault" "$1"' _ "$SERIAL"
check "data partition checked and mounted at boot" \
    sh -c 'grep -q "kiosk-data: e2fsck .*: \(clean\|errors corrected\)" "$1" &&
           grep -q "kiosk-data: mounted" "$1"' _ "$SERIAL"
check "session log written" test -s "$OUT/session.log"
check "session wrapper started exactly once" test "$(wrapper_starts)" -eq 1
check "DOSBox-X runs as the kiosk user" grep -aq 'kiosk-session-wrapper: start (uid=1000(kiosk)' "$OUT/session.log"
check "catalog created on the data partition" exists_on_data /catalog.db
# svlogd runs as root: its directory must be root's, set up (and bound at /run/kiosk-logs) at boot
check "session logs root-owned and bound at boot" \
    sh -c 'grep -q "kiosk-data: session logs in .*bound at /run/kiosk-logs" "$1" &&
           debugfs -R "stat /logs" "$2" 2>/dev/null | grep -q "User: *0 *Group: *0"' _ "$SERIAL" "$DATA"
# "synth" renders FluidSynth into DOSBox-X's mixer and opens only once a soundfont has loaded
check "MIDI opened through FluidSynth with a soundfont" \
    sh -c 'grep -aq "MIDI:Opened device:\(synth\|fluidsynth\)" "$1" &&
           ! grep -aq "Failed to load SoundFont" "$1"' _ "$OUT/session.log"
if [ -n "$GROW" ]; then check "data partition grew into the added $GROW" data_grew; fi
# -a: after the hard power-off, delayed allocation can leave NUL blocks in the log
# Desktop GL reports a bare version ("4.5 (Compatibility Profile) Mesa ..."); GLES reports
# "OpenGL ES 3.2 ...", and a failed context logs "(null)"
check "desktop OpenGL context" grep -aq "OpenGL Version : [0-9]" "$OUT/session.log"
grep -a 'OpenGL Version' "$OUT/session.log" || true
echo "Outputs: $OUT"
exit "$FAIL"
