#!/bin/sh
# Power-loss test for the appliance image (Phase 9 §9.3): cuts the power again and again on one
# disk while the kiosk boots and while a game writes, and checks that nothing already on disk
# is lost: only writes not yet committed when the power went.
#
# Usage: [CYCLES=10] [CUTS="8 15 ..."] qemu-powercut-test.sh <buildroot-images-dir> [out-dir]
#   Needs qemu-system-x86_64, OVMF (override with OVMF=...), mtools, e2fsprogs, python3.
#   Takes about 30 minutes under TCG: run it in the background.
#
# 1. A boot of a copy of the image creates the catalog; the power is cut once it is up.
# 2. On the host, the data partition gets an Integrated DOS machine and an item that boots
#    automatically (default_boot_action SPECIFIC_ITEM, no countdown): GAME.BAT copies a 1 MiB
#    file over two others and appends to LOG.TXT, forever.
# 3. CYCLES times: boot the same disk and cut the power (QEMU's monitor "quit": no shutdown,
#    nothing flushed) after the next delay in CUTS. The delays fall in the kernel, the data
#    partition check and mount, the session start (catalog check and backup), the launch and
#    the game writing. After each cut, on a copy of the data partition:
#      - e2fsck -fp (what the appliance runs at boot, forced) needs nothing beyond the journal
#        replay and routine fixes (exit 0 or 1, never 4+);
#      - catalog.db passes PRAGMA integrity_check and still holds the seeded rows, and no
#        damaged catalog was set aside (catalog.db.damaged-*);
#      - the play count never goes down;
#    and in that boot's serial log: no panic or trap, and once the partition is mounted, the boot
#    check passed without a repair.
# 4. A final boot without a cut until the game writes again.
# 5. The catalog damaged on the data partition: the next start restores its backup.
# 6. A damaged partition (a broken extent header plus the error state, which e2fsck -p will not
#    fix): the boot repairs it with e2fsck -fy, mounts it, and the kiosk says files may be lost.
#
# Limit: cutting QEMU loses the guest's page cache and its writes in flight, not a disk's own
# volatile write cache (the host still writes those). Outputs in <out-dir>: results.txt,
# serial-<n>.log, session.log.
set -eu

IMAGES="${1:?usage: qemu-powercut-test.sh <images-dir> [out-dir]}"
OUT="${2:-$PWD/qemu-powercut-test}"
CYCLES="${CYCLES:-10}"
CUTS="${CUTS:-8 15 25 35 45 60 75 90 120 150}"
SEED_WAIT="${SEED_WAIT:-150}"
FINAL_WAIT="${FINAL_WAIT:-180}"
set -- $CUTS
[ "$CYCLES" -le "$#" ] || { echo "FAIL: CYCLES=$CYCLES but CUTS lists only $# delays"; exit 1; }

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
RESULTS="$OUT/results.txt"
rm -f "$OUT"/serial-*.log "$RESULTS" "$OUT/session.log"
cp "$IMAGES/dosbox-x-kiosk-appliance.img" "$DISK"
ql_patch_grub "$DISK"

FAIL=0
fail() { echo "FAIL: $*" | tee -a "$RESULTS"; FAIL=1; }
note() { echo "$*" | tee -a "$RESULTS"; }

# Boots $DISK, cuts the power after <seconds>; the serial log goes to <log>. A VM that had
# already stopped was not cut: that boot crashed, panicked or rebooted.
boot_and_cut() { # <seconds> <log>
    ql_start "$DISK" "$2"
    sleep "$1"
    ql_power_off || fail "$(basename "$2" .log): QEMU had stopped before the cut at ${1}s (see $2)"
}

catalog_check() { # <dir holding catalog.db (and -wal)>: prints "ok <play_count>" or "BAD <why>"
    python3 - "$1/catalog.db" <<'EOF'
import sqlite3, sys
try:
    con = sqlite3.connect(sys.argv[1])
    res = [r[0] for r in con.execute('PRAGMA integrity_check')]
    if res != ['ok']:
        print('BAD integrity_check: ' + '; '.join(res[:3])); sys.exit(0)
    m = con.execute("SELECT count(*) FROM machines WHERE id = 'mach-stress'").fetchone()[0]
    row = con.execute("SELECT play_count FROM catalog_items WHERE id = 'item-stress'").fetchone()
    cfg = con.execute("SELECT default_boot_action, default_target_uuid FROM kiosk_config WHERE id = 1").fetchone()
    if m != 1 or row is None or cfg != ('SPECIFIC_ITEM', 'item-stress'):
        print('BAD seeded rows missing: machine=%s item=%s config=%s' % (m, row, cfg)); sys.exit(0)
    print('ok %d' % row[0])
except Exception as e:
    print('BAD %s' % e)
EOF
}

# Copies catalog.db (and its -wal, if any) out of $DATA into <dir>
dump_catalog() { # <dir>
    rm -rf "$1"; mkdir -p "$1"
    debugfs -R "dump /catalog.db $1/catalog.db" "$DATA" >/dev/null 2>&1 || true
    if debugfs -R "stat /catalog.db-wal" "$DATA" 2>/dev/null | grep -q 'Size:'; then
        debugfs -R "dump /catalog.db-wal $1/catalog.db-wal" "$DATA" >/dev/null 2>&1 || true
    fi
}

count_in() { grep -ac "$1" "$2" 2>/dev/null || true; }
log_lines() { debugfs -R 'cat /games/stress/LOG.TXT' "$DATA" 2>/dev/null | grep -ac tick || true; }
on_data() { debugfs -R "stat $1" "$DATA" 2>/dev/null | grep -q 'Size:'; }
damaged_catalogs() { debugfs -R 'ls /' "$DATA" 2>/dev/null | tr -s ' \t' '\n' | grep -c '^catalog\.db\.damaged-' || true; }

# A boot's serial log: no panic or trap; once the partition is mounted, its check passed
# without e2fsck -fy (that is for real damage, which a power cut must not cause)
check_boot() { # <label> <serial-log>
    if grep -q 'Kernel panic\|traps: dosbox-x\|dosbox-x\[[0-9]*\]: segfault' "$2"; then fail "$1: panic or trap (see $2)"; fi
    if grep -q 'kiosk-data: mounted' "$2"; then
        grep -q 'kiosk-data: e2fsck .*: \(clean\|errors corrected\)' "$2" || fail "$1: mounted without a passing check"
    fi
    if grep -q 'kiosk-data: .*\(needs manual repair\|unavailable\)' "$2"; then fail "$1: data partition needed a manual repair"; fi
}

# --- 1. First boot creates the catalog --------------------------------------------------------
note "First boot (${SEED_WAIT}s) to create the catalog"
boot_and_cut "$SEED_WAIT" "$OUT/serial-0.log"
check_boot "first boot" "$OUT/serial-0.log"
ql_extract_data "$DISK" "$DATA"
dump_catalog "$WORK/cat0"
[ -s "$WORK/cat0/catalog.db" ] || { fail "the first boot created no catalog.db"; exit 1; }

# --- 2. Seed the stress game ------------------------------------------------------------------
python3 - "$WORK/cat0/catalog.db" <<'EOF'
import sqlite3, sys
con = sqlite3.connect(sys.argv[1])
con.execute("""INSERT OR REPLACE INTO machines (id, display_name, archetype_id, archetype_tier, boot_mode)
               VALUES ('mach-stress', 'Power-cut rig', 'ARCH_486DX2', 4, 'INTEGRATED_DOS')""")
con.execute("""INSERT OR REPLACE INTO catalog_items
               (id, machine_id, item_type, title, launch_mechanism, host_container_dir,
                guest_working_dir, guest_executable, return_on_exit)
               VALUES ('item-stress', 'mach-stress', 'GAME', 'Power-cut writer', 'INTEGRATED_AUTOEXEC',
                       '/var/lib/dosbox-kiosk/games/stress', 'C:\\', 'GAME.BAT', 0)""")
con.execute("""UPDATE kiosk_config SET default_boot_action = 'SPECIFIC_ITEM',
               default_target_uuid = 'item-stress', boot_timeout_sec = 0 WHERE id = 1""")
con.commit()
con.execute('PRAGMA wal_checkpoint(TRUNCATE)')
con.close()
EOF
printf '@ECHO OFF\r\n:LOOP\r\nCOPY /Y BLOB.DAT OUT1.DAT > NUL\r\nCOPY /Y BLOB.DAT OUT2.DAT > NUL\r\nECHO tick>> LOG.TXT\r\nGOTO LOOP\r\n' > "$WORK/GAME.BAT"
head -c 1048576 /dev/urandom > "$WORK/BLOB.DAT"
{
    echo "rm /catalog.db-wal"
    echo "rm /catalog.db-shm"
    echo "rm /catalog.db"
    echo "write $WORK/cat0/catalog.db /catalog.db"
    echo "sif /catalog.db uid 1000"
    echo "sif /catalog.db gid 1000"
    echo "mkdir /games"
    echo "mkdir /games/stress"
    echo "write $WORK/GAME.BAT /games/stress/GAME.BAT"
    echo "write $WORK/BLOB.DAT /games/stress/BLOB.DAT"
    for p in /games /games/stress /games/stress/GAME.BAT /games/stress/BLOB.DAT; do
        echo "sif $p uid 1000"
        echo "sif $p gid 1000"
    done
} > "$WORK/seed.debugfs"
debugfs -w -f "$WORK/seed.debugfs" "$DATA" >/dev/null 2>&1
# debugfs exits 0 even when a command fails: check the result
on_data /games/stress/GAME.BAT && on_data /games/stress/BLOB.DAT && on_data /catalog.db ||
    { fail "seeding the data partition failed"; exit 1; }
e2fsck -fn "$DATA" >/dev/null 2>&1 || { fail "the seeded data partition is not clean"; exit 1; }
ql_store_data "$DISK" "$DATA"
note "Seeded the stress game; $CYCLES cuts at: $CUTS"

# --- 3. Cut the power, again and again --------------------------------------------------------
note "cycle  cut(s)  reached     e2fsck  catalog  plays  LOG.TXT"
# How far a boot got: the serial log (kernel, data mounted), a new wrapper start in the session
# log (svlogd can lose its last seconds at a cut), a higher play count (counted at launch), more
# LOG.TXT lines (the game writing). The baselines come from the seeding boot.
ql_session_log "$DATA" "$OUT/session.log"
prev_starts=$(count_in 'kiosk-session-wrapper: start' "$OUT/session.log")
prev_plays=0
prev_lines=0
i=0
for cut in $CUTS; do
    i=$((i + 1))
    [ "$i" -le "$CYCLES" ] || break
    serial="$OUT/serial-$i.log"
    boot_and_cut "$cut" "$serial"
    check_boot "cycle $i" "$serial"

    ql_extract_data "$DISK" "$DATA"
    fsck="$QL_FSCK_RC"
    dump_catalog "$WORK/cat"
    cat_state="$(catalog_check "$WORK/cat")"
    ql_session_log "$DATA" "$OUT/session.log"
    starts=$(count_in 'kiosk-session-wrapper: start' "$OUT/session.log")
    lines=$(log_lines)
    plays="${cat_state#ok }"
    case "$cat_state" in ok*) ;; *) plays="$prev_plays" ;; esac

    reached="none"
    if grep -q 'Run /init\|Freeing unused kernel' "$serial"; then reached="kernel"; fi
    if grep -q 'kiosk-data: mounted' "$serial"; then reached="data"; fi
    if [ "$starts" -gt "$prev_starts" ]; then reached="session"; fi
    if [ "$plays" -gt "$prev_plays" ]; then reached="launch"; fi
    if [ "$lines" -gt "$prev_lines" ]; then reached="writing"; fi
    note "$(printf '%5s  %6s  %-10s  %-6s  %-7s  %5s  %s' "$i" "$cut" "$reached" "$fsck" \
        "$(echo "$cat_state" | cut -c1-7)" "$plays" "$lines")"

    [ "$fsck" -lt 4 ] || fail "cycle $i: e2fsck -fp exit $fsck: the power cut left damage"
    case "$cat_state" in
        ok*) [ "$plays" -ge "$prev_plays" ] || fail "cycle $i: play count went down ($prev_plays -> $plays)"
             prev_plays="$plays" ;;
        *) fail "cycle $i: catalog $cat_state" ;;
    esac
    [ "$(damaged_catalogs)" -eq 0 ] || fail "cycle $i: a start found the catalog damaged and set it aside"
    if grep -aq 'was missing; restored\|Outdated catalog moved' "$OUT/session.log"; then
        fail "cycle $i: a start had to restore the catalog (missing or older than its backup)"
    fi
    temps=$(debugfs -R 'ls /' "$DATA" 2>/dev/null | tr -s ' \t' '\n' | grep -c '^catalog\.db\.\(restore\|bak\.tmp\)-' || true)
    [ "$temps" -eq 0 ] || note "  (cycle $i: $temps temporary catalog file(s) left by a cut mid-backup)"
    # prev_lines was counted on this same disk after the previous cut: those lines were already
    # on disk, so no later cut may take them away (only lines written since, and not yet
    # committed, can be lost)
    [ "$lines" -ge "$prev_lines" ] || fail "cycle $i: LOG.TXT lost $(( prev_lines - lines )) lines that were already on disk"
    prev_starts="$starts"; prev_lines="$lines"
done

# --- 4. A final boot runs the game again ------------------------------------------------------
note "Final boot (${FINAL_WAIT}s, no cut until the end)"
boot_and_cut "$FINAL_WAIT" "$OUT/serial-final.log"
check_boot "final boot" "$OUT/serial-final.log"
grep -q 'kiosk-data: mounted' "$OUT/serial-final.log" || fail "final boot: the data partition was not mounted"
ql_extract_data "$DISK" "$DATA"
[ "$QL_FSCK_RC" -lt 4 ] || fail "final boot: e2fsck -fp exit $QL_FSCK_RC"
ql_session_log "$DATA" "$OUT/session.log"
dump_catalog "$WORK/cat"
final_state="$(catalog_check "$WORK/cat")"
final_lines=$(log_lines)
final_plays="${final_state#ok }"
case "$final_state" in ok*) [ "$final_plays" -gt "$prev_plays" ] || fail "the final boot did not launch the game (play count $prev_plays -> $final_plays)" ;; esac
[ "$final_lines" -gt "$prev_lines" ] || fail "the game did not write after the final boot ($prev_lines -> $final_lines lines)"
[ "$(damaged_catalogs)" -eq 0 ] || fail "final boot: a start found the catalog damaged"
on_data /catalog.db.bak || fail "no catalog backup after the clean starts"
if grep -aq 'Falling back to in-memory' "$OUT/session.log"; then fail "a session fell back to an in-memory catalog"; fi
case "$final_state" in ok*) note "final: catalog $final_state plays, LOG.TXT $final_lines lines" ;; *) fail "final: catalog $final_state" ;; esac

# --- 5. A damaged catalog is restored from its backup -----------------------------------------
dump_catalog "$WORK/catd"
rm -f "$WORK/catd/catalog.db-wal"
python3 - "$WORK/catd/catalog.db" <<'EOF'
import sys
p = sys.argv[1]
with open(p, 'r+b') as f:
    hdr = f.read(18)
    size = int.from_bytes(hdr[16:18], 'big') or 65536
    f.seek(size)
    f.write(b'\xa5' * 256)  # a torn b-tree page
EOF
printf 'rm /catalog.db-wal\nrm /catalog.db-shm\nrm /catalog.db\nwrite %s /catalog.db\nsif /catalog.db uid 1000\nsif /catalog.db gid 1000\n' \
    "$WORK/catd/catalog.db" > "$WORK/catd.debugfs"
debugfs -w -f "$WORK/catd.debugfs" "$DATA" >/dev/null 2>&1
ql_store_data "$DISK" "$DATA"
boot_and_cut 150 "$OUT/serial-catalog.log"
check_boot "damaged catalog" "$OUT/serial-catalog.log"
ql_extract_data "$DISK" "$DATA"
ql_session_log "$DATA" "$OUT/session.log"
grep -aq 'Damaged catalog moved to .*restored the last backup' "$OUT/session.log" ||
    fail "the damaged catalog was not restored from its backup"
[ "$(damaged_catalogs)" -ge 1 ] || fail "the damaged catalog was not kept beside the restored one"
dump_catalog "$WORK/cat"
case "$(catalog_check "$WORK/cat")" in ok*) note "damaged catalog: restored from the backup, seeded rows intact" ;;
    *) fail "damaged catalog: $(catalog_check "$WORK/cat")" ;; esac

# --- 6. A damaged partition is repaired at boot -----------------------------------------------
# A broken extent header, and the error state the kernel records when it meets one (e2fsck -p
# skips a filesystem marked clean)
printf 'sif /games/stress/BLOB.DAT block[0] 0\nssv state 2\n' > "$WORK/damage.debugfs"
debugfs -w -f "$WORK/damage.debugfs" "$DATA" >/dev/null 2>&1
cp "$DATA" "$WORK/probe.ext4"
probe_rc=0
e2fsck -p "$WORK/probe.ext4" >/dev/null 2>&1 || probe_rc=$?
rm -f "$WORK/probe.ext4"
if [ "$probe_rc" -lt 4 ]; then
    fail "could not damage the partition so that e2fsck -p gives up (exit $probe_rc)"
else
    ql_store_data "$DISK" "$DATA"
    boot_and_cut 150 "$OUT/serial-damaged.log"
    grep -q 'kiosk-data: e2fsck .*: repaired by e2fsck -fy' "$OUT/serial-damaged.log" ||
        fail "the damaged partition was not repaired at boot (e2fsck -p exit $probe_rc)"
    grep -q 'kiosk-data: mounted' "$OUT/serial-damaged.log" || fail "the repaired partition was not mounted"
    ql_extract_data "$DISK" "$DATA"
    ql_session_log "$DATA" "$OUT/session.log"
    grep -aq 'data partition was repaired at boot' "$OUT/session.log" || fail "the kiosk did not say the partition was repaired"
    dump_catalog "$WORK/cat"
    case "$(catalog_check "$WORK/cat")" in ok*) note "damaged partition: repaired, mounted, announced, catalog intact" ;;
        *) fail "damaged partition: catalog $(catalog_check "$WORK/cat")" ;; esac
fi

if [ "$FAIL" -eq 0 ]; then note "PASS: all power cuts recovered"; fi
echo "Outputs: $OUT"
exit "$FAIL"
