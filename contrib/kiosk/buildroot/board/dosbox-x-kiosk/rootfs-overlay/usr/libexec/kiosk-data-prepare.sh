#!/bin/sh
# Prepares the KIOSK_DATA partition and mounts it on /var/lib/dosbox-kiosk (inittab sysinit,
# before the session starts; fstab marks it noauto).
#
# - First boot on a disk larger than the image: grows the partition to the end of the disk
#   (moving the backup GPT there first) and the ext4 filesystem with it.
# - Every boot: e2fsck -p. Exit 0/1 mounts; 2 (root filesystem changed) reboots; 4 or more leaves
#   it unmounted, and the session falls back to the tmpfs root (in-memory catalog, /tmp logs).
DATA=/var/lib/dosbox-kiosk

log() {
    echo "kiosk-data: $*" > /dev/kmsg 2>/dev/null || true
    echo "kiosk-data: $*"
}

part=""
for uevent in /sys/class/block/*/uevent; do
    if grep -qx 'PARTNAME=KIOSK_DATA' "$uevent" 2>/dev/null; then
        part="$(basename "$(dirname "$uevent")")"
        break
    fi
done
if [ -z "$part" ]; then
    log "no KIOSK_DATA partition found"
    exit 0
fi
dev="/dev/$part"
sys="/sys/class/block/$part"
disk="$(basename "$(readlink -f "$sys/..")")"
partnum="$(cat "$sys/partition")"

# Sectors (512 bytes) past the partition's end. The backup GPT takes the last 33; grow when more
# than 1 MiB besides that is unused.
end=$(( $(cat "$sys/start") + $(cat "$sys/size") ))
spare=$(( $(cat "/sys/class/block/$disk/size") - 33 - end ))
if [ "$spare" -gt 2048 ]; then
    log "growing $dev into $(( spare / 2048 )) MiB of unused disk"
    # --force: other partitions of the disk are in use; partx then updates just this one
    if sfdisk --relocate gpt-bak-std "/dev/$disk" >/dev/null 2>&1 &&
       echo ', +' | sfdisk --force --no-reread --no-tell-kernel -N "$partnum" "/dev/$disk" >/dev/null 2>&1 &&
       partx -u -n "$partnum" "/dev/$disk"; then
        e2fsck -fy "$dev" >/dev/null 2>&1
        if resize2fs "$dev" >/dev/null 2>&1; then
            log "grew $dev to $(( $(cat "$sys/size") / 2048 )) MiB"
        else
            log "resize2fs $dev failed"
        fi
    else
        log "growing the partition table failed; keeping the current size"
    fi
fi

e2fsck -p "$dev" >/dev/null 2>&1
rc=$?
case "$rc" in
    0) log "e2fsck $dev: clean" ;;
    1) log "e2fsck $dev: errors corrected" ;;
    2|3) log "e2fsck $dev: corrected, rebooting"; sync; reboot -f ;;
    *) log "e2fsck $dev: exit $rc, needs manual repair; not mounting $DATA"; exit 0 ;;
esac

mkdir -p "$DATA"
if mount "$DATA"; then
    log "mounted $dev on $DATA"
else
    log "mounting $dev on $DATA failed"
fi
