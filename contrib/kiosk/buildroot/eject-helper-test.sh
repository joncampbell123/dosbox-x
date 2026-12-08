#!/bin/sh
# Tests board/dosbox-x-kiosk/rootfs-overlay/usr/libexec/kiosk-eject-helper.sh against a fake
# /run/media/kiosk tree, with a stub umount. Runs unprivileged on any Linux: sh eject-helper-test.sh
set -u

HERE="$(cd "$(dirname "$0")" && pwd)"
HELPER="$HERE/board/dosbox-x-kiosk/rootfs-overlay/usr/libexec/kiosk-eject-helper.sh"
WORK="$(mktemp -d)"
HELPER_PID=
cleanup() {
    if [ -n "$HELPER_PID" ]; then kill "$HELPER_PID" 2>/dev/null; fi
    rm -rf "$WORK"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

BASE="$WORK/media"
mkdir -p "$BASE/.mounts" "$WORK/bin"
# Stub umount: fails for mount points named BUSY*, records the rest
cat > "$WORK/bin/umount" <<'EOF'
#!/bin/sh
case "$1" in */BUSY*) exit 1 ;; esac
echo "$1" >> "$UMOUNT_LOG"
EOF
chmod +x "$WORK/bin/umount"

mount_fake() { # <name> [recorded]: a mount point, recorded in the state dir unless "unrecorded"
    mkdir -p "$BASE/$1"
    if [ "${2:-recorded}" = recorded ]; then echo "$BASE/$1" > "$BASE/.mounts/dev_$1"; fi
}
mount_fake STICK
mount_fake BUSY_STICK
mount_fake STRAY unrecorded

export UMOUNT_LOG="$WORK/umount.log" KIOSK_EJECT_FIFO="$WORK/kiosk-eject" \
       KIOSK_MEDIA_BASE="$BASE" KIOSK_GROUP="$(id -gn)"
: > "$UMOUNT_LOG"
PATH="$WORK/bin:$PATH" sh "$HELPER" 2> "$WORK/helper.log" &
HELPER_PID=$!
i=0
while [ ! -p "$KIOSK_EJECT_FIFO" ] && [ "$i" -lt 50 ]; do sleep 0.1; i=$((i + 1)); done

# All six through one writer: with a writer per request, the helper can see EOF between two of
# them and drop a request written before it reopens the FIFO
printf '%s\n' "$BASE/STICK" "$BASE/BUSY_STICK" "$BASE/STRAY" "$BASE/STICK/../STRAY" "/etc" "$BASE/.mounts" \
    > "$KIOSK_EJECT_FIFO"

FAIL=0
# The FIFO write only confirms delivery: wait (up to 10 s) until the helper has logged all six
handled() { grep -c 'kiosk-eject:' "$WORK/helper.log"; }
i=0
while [ "$(handled)" -lt 6 ] && [ "$i" -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
if [ "$(handled)" -lt 6 ]; then echo "FAIL: the helper handled $(handled) of 6 requests in 10 s"; FAIL=1; fi

check() { # <description> <command...>
    desc="$1"; shift
    if "$@"; then echo "PASS: $desc"; else echo "FAIL: $desc"; FAIL=1; fi
}
check "FIFO is group-writable only (0620)" sh -c 'ls -l "$1" | grep -q "^prw--w----"' _ "$KIOSK_EJECT_FIFO"
check "recorded mount is unmounted" grep -qx "$BASE/STICK" "$UMOUNT_LOG"
check "its mount point is removed" test ! -e "$BASE/STICK"
check "its state record is removed" test ! -e "$BASE/.mounts/dev_STICK"
check "busy mount stays, with its record" test -d "$BASE/BUSY_STICK" -a -f "$BASE/.mounts/dev_BUSY_STICK"
check "unrecorded mount is refused" test -d "$BASE/STRAY"
check "only the recorded mount reached umount" test "$(wc -l < "$UMOUNT_LOG")" -eq 1
check "helper refused the traversal and outside paths" \
    sh -c '[ "$(grep -c refused "$1")" -eq 4 ]' _ "$WORK/helper.log"
check "helper still running" kill -0 "$HELPER_PID"
exit "$FAIL"
