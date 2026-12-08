#!/bin/sh
# Root eject helper for the unprivileged kiosk session (started and respawned by inittab).
#
# DOSBox-X runs as the kiosk user and may not unmount. For "Safe Eject" it writes the mount path,
# one per line, to the FIFO below (KioskUsbBridge::SafeUnmountDevice), then waits for the mount
# point to disappear. The helper unmounts only what kiosk-usb-mount.sh mounted: a direct child of
# /run/media/kiosk recorded in its .mounts state. A busy mount is left mounted (no lazy unmount),
# so the app keeps the volume and reports it.
#
# KIOSK_EJECT_FIFO, KIOSK_MEDIA_BASE and KIOSK_GROUP override the defaults (tests).
FIFO="${KIOSK_EJECT_FIFO:-/run/kiosk-eject}"
MOUNT_BASE="${KIOSK_MEDIA_BASE:-/run/media/kiosk}"
GROUP="${KIOSK_GROUP:-kiosk}"
STATE_DIR="$MOUNT_BASE/.mounts"

log() {
    echo "kiosk-eject: $*" > /dev/kmsg 2>/dev/null || echo "kiosk-eject: $*" >&2
}

# The recorded state file for mount point $1, or nothing
state_file_for() {
    for f in "$STATE_DIR"/*; do
        [ -f "$f" ] || continue
        if [ "$(cat "$f" 2>/dev/null)" = "$1" ]; then
            echo "$f"
            return 0
        fi
    done
    return 1
}

eject() {
    path="$1"
    case "$path" in
        "$MOUNT_BASE"/*) name="${path#"$MOUNT_BASE"/}" ;;
        *) log "refused '$path': not under $MOUNT_BASE"; return ;;
    esac
    case "$name" in
        ""|.*|*/*) log "refused '$path': not a direct child of $MOUNT_BASE"; return ;;
    esac
    if ! state="$(state_file_for "$path")"; then
        log "refused '$path': not mounted by kiosk-usb-mount.sh"
        return
    fi
    if umount "$path" 2>/dev/null; then
        rmdir "$path" 2>/dev/null || true
        rm -f "$state"
        log "unmounted '$path'"
    else
        log "'$path' is busy; left mounted"
    fi
}

mkdir -p "$(dirname "$FIFO")"
if [ ! -p "$FIFO" ]; then
    rm -f "$FIFO"
    mkfifo "$FIFO" || { log "cannot create $FIFO"; exit 1; }
fi
chown "root:$GROUP" "$FIFO" 2>/dev/null || true
chmod 0620 "$FIFO"

# Each pass reads until every writer has closed the FIFO, then reopens it for the next request
while true; do
    while IFS= read -r request; do
        [ -n "$request" ] && eject "$request"
    done < "$FIFO"
done
