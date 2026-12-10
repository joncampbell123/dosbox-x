#!/bin/sh
# Boots the appliance image in QEMU (UEFI) and checks that the kiosk came up.
#
# Usage: [GROW=<size>] qemu-boot-test.sh <buildroot-images-dir> [out-dir] [seconds]
#   Needs qemu-system-x86_64, OVMF (override with OVMF=...), mtools, e2fsprogs (debugfs), python3.
#   GROW (e.g. 2G) enlarges the disk copy first, like writing the image to a bigger disk.
#
# The test boots a copy of the image. The copy's grub.cfg also logs to the serial port.
# After <seconds> it saves a screenshot, cuts the power, and reads the data partition. It passes when:
#   - the kernel reaches init without a panic, and dosbox-x never traps or segfaults;
#   - the data partition was checked (e2fsck) and mounted at boot;
#   - after the power cut, e2fsck finds the data partition consistent once its journal is replayed;
#   - the session wrapper started exactly once (it logs one start line per start, so a second
#     one means init respawned it after any crash, not only signals), as the kiosk user;
#   - DOSBox-X created the catalog and its session log (svlogd's logs/current) on the data
#     partition, and the log shows a desktop OpenGL context (not "OpenGL ES");
#   - MIDI opened through FluidSynth with a soundfont (the VM has no sound card: QEMU's HDA
#     codecs don't probe under TCG, so audio output itself is not exercised);
#   - with GROW: the data partition and its filesystem grew into the added space.
# Outputs in <out-dir>: serial.log, screen.png, session.log.
# qemu-powercut-test.sh cuts the power repeatedly on one disk; both use qemu-lib.sh.
set -eu

IMAGES="${1:?usage: qemu-boot-test.sh <images-dir> [out-dir] [seconds]}"
OUT="${2:-$PWD/qemu-boot-test}"
WAIT="${3:-120}"

mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
WORK="$(mktemp -d)"
. "$(dirname "$0")/qemu-lib.sh"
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
ql_patch_grub "$DISK"

ql_start "$DISK" "$OUT/serial.log"
echo "Booting ($QL_ACCEL) for ${WAIT}s..."
sleep "$WAIT"
CUT=0
ql_power_off "$OUT/screen.png" || CUT=1  # Checked below, after the diagnostics are collected

ql_extract_data "$DISK" "$WORK/data.ext4"
DATA_PART_BYTES="$QL_DATA_PART_BYTES"
ql_session_log "$WORK/data.ext4" "$OUT/session.log"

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
check "power was cut while QEMU was still running (no early reboot or crash)" test "$CUT" -eq 0
check "kernel reached init" grep -q 'Run /init\|Freeing unused kernel' "$SERIAL"
check "no kernel panic" sh -c '! grep -q "Kernel panic" "$1"' _ "$SERIAL"
check "dosbox-x never trapped or segfaulted" \
    sh -c '! grep -q "traps: dosbox-x\|dosbox-x\[[0-9]*\]: segfault" "$1"' _ "$SERIAL"
check "data partition checked and mounted at boot" \
    sh -c 'grep -q "kiosk-data: e2fsck .*: \(clean\|errors corrected\)" "$1" &&
           grep -q "kiosk-data: mounted" "$1"' _ "$SERIAL"
# e2fsck -fp: 0 clean; 1 journal replay and routine fixes; 4 or more: damage the power cut left
check "data partition consistent after the power cut (e2fsck -fp exit $QL_FSCK_RC)" test "$QL_FSCK_RC" -lt 4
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
