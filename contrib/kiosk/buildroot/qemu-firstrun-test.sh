#!/bin/sh
# First-run and return test for the appliance image (Phase 9 §9.1/§9.2): the parts of the two
# use cases that run without media or a mouse.
#
# Usage: [COUNTDOWN_AT=50] [KEYS_FROM=20] [KEYS_UNTIL=110] [KEY_EVERY=3] [RETURN_WAIT=180]
#        qemu-firstrun-test.sh <buildroot-images-dir> [out-dir]
#   Needs qemu-system-x86_64, OVMF (override with OVMF=...), mtools, e2fsprogs, python3.
#   Takes about 7 minutes under TCG.
#
# 1. First run: a fresh copy of the image boots with an empty data partition. Shift is pressed
#    through QEMU's monitor (sendkey) every KEY_EVERY seconds from KEYS_FROM to KEYS_UNTIL, so
#    one press falls inside the 30 s boot countdown wherever TCG puts it. Screenshots at
#    COUNTDOWN_AT and at the end. The power is cut. Passes when the session log shows the
#    countdown cancelled by that input and never expiring, and the catalog was created.
# 2. Return: on the host, the data partition gets an Integrated DOS machine and a title that
#    boots automatically (default_boot_action SPECIFIC_ITEM, no countdown): GAME.BAT writes
#    DONE.TXT and exits, with return_on_exit set. The same disk boots for RETURN_WAIT seconds.
#    Passes when the title ran (DONE.TXT), the session ended through the title's exit
#    (SHELL_EXIT), the kiosk relaunched into the hub (--kiosk-skip-countdown), the play count
#    is 1, and the session wrapper never restarted (DOSBox-X never crashed).
# In both boots: no kernel panic, and dosbox-x never trapped or segfaulted.
# Outputs in <out-dir>: serial-1.log, serial-2.log, session.log, countdown.png, hub.png, return.png.
set -eu

IMAGES="${1:?usage: qemu-firstrun-test.sh <images-dir> [out-dir]}"
OUT="${2:-$PWD/qemu-firstrun-test}"
COUNTDOWN_AT="${COUNTDOWN_AT:-50}"
KEYS_FROM="${KEYS_FROM:-20}"
KEYS_UNTIL="${KEYS_UNTIL:-110}"
KEY_EVERY="${KEY_EVERY:-3}"
RETURN_WAIT="${RETURN_WAIT:-180}"
for v in COUNTDOWN_AT KEYS_FROM KEYS_UNTIL RETURN_WAIT KEY_EVERY; do
    eval "val=\$$v"
    # Digits only, no leading zero: dash reads 08 as bad octal in $((...))
    case "$val" in 0) ;; ''|*[!0-9]*|0*) echo "$v must be a whole number of seconds (got '$val')"; exit 2;; esac
done
[ "$KEY_EVERY" -gt 0 ] || { echo "KEY_EVERY must be at least 1 (got $KEY_EVERY)"; exit 2; }
[ "$KEYS_FROM" -le "$KEYS_UNTIL" ] || { echo "KEYS_FROM ($KEYS_FROM) is after KEYS_UNTIL ($KEYS_UNTIL)"; exit 2; }

mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
WORK="$(mktemp -d)"
. "$(dirname "$0")/qemu-lib.sh"
cleanup() {
    if [ -n "$QEMU_PID" ]; then kill "$QEMU_PID" 2>/dev/null || true; fi
    rm -rf "$WORK"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

DISK="$WORK/disk.img"
DATA="$WORK/data.ext4"
rm -f "$OUT"/serial-1.log "$OUT"/serial-2.log "$OUT/session.log" \
    "$OUT/countdown.png" "$OUT/hub.png" "$OUT/return.png"
cp "$IMAGES/dosbox-x-kiosk-appliance.img" "$DISK"
ql_patch_grub "$DISK"

FAIL=0
check() { # <description> <command...>
    desc="$1"; shift
    if "$@"; then echo "PASS: $desc"; else echo "FAIL: $desc"; FAIL=1; fi
}
in_log() { grep -aq "$1" "$OUT/session.log"; }
count_in() { grep -ac "$1" "$2" 2>/dev/null || true; }
on_data() { debugfs -R "stat $1" "$DATA" 2>/dev/null | grep -q 'Size:'; }
no_trap() { # grep exit 1 (no match) passes; a match or an unreadable log (exit 2) fails
    trap_rc=0
    grep -q 'Kernel panic\|traps: dosbox-x\|dosbox-x\[[0-9]*\]: segfault' "$1" || trap_rc=$?
    [ "$trap_rc" -eq 1 ]
}

# --- 1. First run: countdown, cancelled by a key ---------------------------------------------
echo "First run: Shift every ${KEY_EVERY}s from ${KEYS_FROM}s to ${KEYS_UNTIL}s, screenshot at ${COUNTDOWN_AT}s"
ql_start "$DISK" "$OUT/serial-1.log"
# TCG boot times vary by tens of seconds, so the countdown's 30 s window is not known in advance.
# Shift is pressed throughout: before the countdown nothing reads it, and in the hub it does
# nothing. The checks below tell a missed window (expired) from input that never arrives.
t=0
sleep "$KEYS_FROM"; t="$KEYS_FROM"
while [ "$t" -lt "$KEYS_UNTIL" ]; do
    if [ "$t" -ge "$COUNTDOWN_AT" ] && [ ! -f "$OUT/countdown.png" ]; then ql_screendump "$OUT/countdown.png"; fi
    ql_monitor "sendkey shift" || echo "sendkey failed (QEMU stopped?)"
    sleep "$KEY_EVERY"; t=$((t + KEY_EVERY))
done
ql_screendump "$OUT/hub.png"
CUT1=0
ql_power_off || CUT1=1

ql_extract_data "$DISK" "$DATA"
ql_session_log "$DATA" "$OUT/session.log"
check "first boot: power cut while QEMU still ran" test "$CUT1" -eq 0
check "first boot: no panic or dosbox-x trap" no_trap "$OUT/serial-1.log"
check "first run created the catalog" on_data /catalog.db
check "the countdown was cancelled by the key press" in_log 'Watchdog countdown cancelled by user input'
check "the countdown never expired" sh -c '! grep -aq "Watchdog timer expired" "$1"' _ "$OUT/session.log"
rm -rf "$WORK/cat"; mkdir -p "$WORK/cat"
debugfs -R "dump /catalog.db $WORK/cat/catalog.db" "$DATA" >/dev/null 2>&1 || true
if debugfs -R "stat /catalog.db-wal" "$DATA" 2>/dev/null | grep -q 'Size:'; then
    debugfs -R "dump /catalog.db-wal $WORK/cat/catalog.db-wal" "$DATA" >/dev/null 2>&1 || true
fi
[ -s "$WORK/cat/catalog.db" ] || { echo "FAIL: no catalog to seed"; exit 1; }

# --- 2. A title that exits returns to the hub -------------------------------------------------
python3 - "$WORK/cat/catalog.db" <<'EOF'
import sqlite3, sys
con = sqlite3.connect(sys.argv[1])
con.execute("""INSERT OR REPLACE INTO machines (id, display_name, archetype_id, archetype_tier, boot_mode)
               VALUES ('mach-first', 'First-run rig', 'ARCH_386DX', 3, 'INTEGRATED_DOS')""")
con.execute("""INSERT OR REPLACE INTO catalog_items
               (id, machine_id, item_type, title, launch_mechanism, host_container_dir,
                guest_working_dir, guest_executable, return_on_exit)
               VALUES ('item-first', 'mach-first', 'GAME', 'Exits at once', 'INTEGRATED_AUTOEXEC',
                       '/var/lib/dosbox-kiosk/games/first', 'C:\\', 'GAME.BAT', 1)""")
con.execute("""UPDATE kiosk_config SET default_boot_action = 'SPECIFIC_ITEM',
               default_target_uuid = 'item-first', boot_timeout_sec = 0 WHERE id = 1""")
con.commit()
con.execute('PRAGMA wal_checkpoint(TRUNCATE)')
con.close()
EOF
printf '@ECHO OFF\r\nECHO done> DONE.TXT\r\n' > "$WORK/GAME.BAT"
{
    echo "rm /catalog.db-wal"
    echo "rm /catalog.db-shm"
    echo "rm /catalog.db"
    echo "write $WORK/cat/catalog.db /catalog.db"
    echo "sif /catalog.db uid 1000"
    echo "sif /catalog.db gid 1000"
    echo "mkdir /games"
    echo "mkdir /games/first"
    echo "write $WORK/GAME.BAT /games/first/GAME.BAT"
    for p in /games /games/first /games/first/GAME.BAT; do
        echo "sif $p uid 1000"
        echo "sif $p gid 1000"
    done
} > "$WORK/seed.debugfs"
debugfs -w -f "$WORK/seed.debugfs" "$DATA" >/dev/null 2>&1
on_data /games/first/GAME.BAT && on_data /catalog.db || { echo "FAIL: seeding the data partition failed"; exit 1; }
e2fsck -fn "$DATA" >/dev/null 2>&1 || { echo "FAIL: the seeded data partition is not clean"; exit 1; }
ql_store_data "$DISK" "$DATA"
starts_before=$(count_in 'kiosk-session-wrapper: start' "$OUT/session.log")

echo "Return: booting the seeded title for ${RETURN_WAIT}s"
ql_start "$DISK" "$OUT/serial-2.log"
sleep "$RETURN_WAIT"
CUT2=0
ql_power_off "$OUT/return.png" || CUT2=1
ql_extract_data "$DISK" "$DATA"
ql_session_log "$DATA" "$OUT/session.log"
plays=$(debugfs -R "dump /catalog.db $WORK/cat2.db" "$DATA" >/dev/null 2>&1; \
        debugfs -R "dump /catalog.db-wal $WORK/cat2.db-wal" "$DATA" >/dev/null 2>&1; \
        python3 -c "import sqlite3,sys; print(sqlite3.connect(sys.argv[1]).execute(\"SELECT play_count FROM catalog_items WHERE id='item-first'\").fetchone()[0])" "$WORK/cat2.db" 2>/dev/null || echo none)
starts_after=$(count_in 'kiosk-session-wrapper: start' "$OUT/session.log")

check "second boot: power cut while QEMU still ran" test "$CUT2" -eq 0
check "second boot: no panic or dosbox-x trap" no_trap "$OUT/serial-2.log"
check "the title ran (DONE.TXT written)" on_data /games/first/DONE.TXT
check "the session ended through the title's exit" in_log 'Guest session ended (Reason: SHELL_EXIT)'
check "the kiosk relaunched into the hub" sh -c \
    'sed -n "/Guest session ended (Reason: SHELL_EXIT)/,\$p" "$1" | grep -aq "skip-countdown active"' _ "$OUT/session.log"
check "the play count is 1 (got $plays)" test "$plays" = 1
check "the session wrapper started once for this boot (no crash respawn)" test "$(( ${starts_after:-0} - ${starts_before:-0} ))" -eq 1
echo "Outputs: $OUT"
exit "$FAIL"
