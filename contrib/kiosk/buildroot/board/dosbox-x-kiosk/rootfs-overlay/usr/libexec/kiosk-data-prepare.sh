#!/bin/sh
# Prepares the KIOSK_DATA partition and mounts it on /var/lib/dosbox-kiosk (inittab sysinit,
# before the session starts; its fstab entry is noauto and documents the mount options).
#
# - The partition is the KIOSK_DATA one on the disk that holds KIOSK_ROOT (where the initramfs
#   found the root), so a second appliance disk plugged in at boot is never touched.
# - First boot on a disk larger than the image: moves the backup GPT to the end of the disk and
#   grows the partition there. Independently, whenever the filesystem is smaller than its
#   partition (also after an interrupted grow), checks it and grows it with resize2fs.
# - Every boot: e2fsck -p. Exit 0-3 mounts (2 and 3 only concern a mounted or root
#   filesystem); 4 or more leaves it unmounted, and the session falls back to the tmpfs root
#   (in-memory catalog, logs under /run).
DATA=/var/lib/dosbox-kiosk
MOUNT_OPTS=rw,noatime,commit=5,data=ordered,errors=remount-ro

log() {
    echo "kiosk-data: $*" > /dev/kmsg 2>/dev/null || true
    echo "kiosk-data: $*"
}

# Partitions (block device names) whose GPT name is $1
partitions_named() {
    for uevent in /sys/class/block/*/uevent; do
        if grep -qx "PARTNAME=$1" "$uevent" 2>/dev/null; then
            basename "$(dirname "$uevent")"
        fi
    done
}
disk_of() { basename "$(readlink -f "/sys/class/block/$1/..")"; }

# The root disk: the one holding the SquashFS root the initramfs mounted (it records the device
# in /etc/kiosk-root-dev), else the only KIOSK_ROOT partition. Two candidates and no record
# (another appliance disk plugged in) is ambiguous: refuse rather than touch the wrong disk.
root_disk=""
lower="$(cat /etc/kiosk-root-dev 2>/dev/null)"
case "$lower" in
    /dev/*) [ -e "/sys/class/block/${lower#/dev/}" ] && root_disk="$(disk_of "${lower#/dev/}")" ;;
esac
if [ -n "$root_disk" ]; then
    log "root disk $root_disk (mounted root $lower)"
else
    roots="$(partitions_named KIOSK_ROOT)"
    if [ "$(echo "$roots" | grep -c .)" -eq 1 ]; then
        root_disk="$(disk_of "$roots")"
        log "root disk $root_disk (the only KIOSK_ROOT partition)"
    fi
fi
part=""
count=0
for p in $(partitions_named KIOSK_DATA); do
    count=$((count + 1))
    if [ -n "$root_disk" ] && [ "$(disk_of "$p")" = "$root_disk" ]; then part="$p"; fi
done
if [ -z "$part" ]; then
    log "no KIOSK_DATA partition on the root disk ($count found); not mounting $DATA"
    exit 0
fi
dev="/dev/$part"
sys="/sys/class/block/$part"
disk="$(disk_of "$part")"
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
        log "partition $dev now $(( $(cat "$sys/size") / 2048 )) MiB"
    else
        log "growing the partition table failed; keeping the current size"
    fi
fi

# Grow the filesystem to its partition when it is more than 1 MiB smaller
fs_bytes="$(dumpe2fs -h "$dev" 2>/dev/null |
    awk -F: '/^Block count/ {c=$2} /^Block size/ {s=$2} END {printf "%.0f", c*s}')"  # %d is 32-bit
part_bytes=$(( $(cat "$sys/size") * 512 ))
if [ "${fs_bytes:-0}" -gt 0 ] && [ $(( part_bytes - fs_bytes )) -gt 1048576 ]; then
    e2fsck -fy "$dev" >/dev/null 2>&1
    rc=$?
    if [ "$rc" -lt 4 ] && resize2fs "$dev" >/dev/null 2>&1; then
        log "grew the filesystem on $dev to $(( part_bytes / 1048576 )) MiB"
    else
        log "growing the filesystem on $dev failed (e2fsck exit $rc); keeping its size"
    fi
fi

e2fsck -p "$dev" >/dev/null 2>&1
rc=$?
case "$rc" in
    0) log "e2fsck $dev: clean" ;;
    1|2|3) log "e2fsck $dev: errors corrected (exit $rc)" ;;
    *) log "e2fsck $dev: exit $rc, needs manual repair; not mounting $DATA"; exit 0 ;;
esac

mkdir -p "$DATA"
if mount -t ext4 -o "$MOUNT_OPTS" "$dev" "$DATA"; then
    log "mounted $dev on $DATA"
else
    log "mounting $dev on $DATA failed"
fi
