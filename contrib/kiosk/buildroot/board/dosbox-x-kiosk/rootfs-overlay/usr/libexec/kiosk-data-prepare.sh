#!/bin/sh
# Prepares the KIOSK_DATA partition and mounts it on /var/lib/dosbox-kiosk (inittab sysinit,
# before the session starts; its fstab entry is noauto and documents the mount options).
#
# - The partition is the KIOSK_DATA one on the disk that holds KIOSK_ROOT (where the initramfs
#   found the root), so a second appliance disk plugged in at boot is never touched.
# - First boot on a disk larger than the image: moves the backup GPT to the end of the disk and
#   grows the partition there. Independently, whenever the filesystem is smaller than its
#   partition (also after an interrupted grow), checks it and grows it with resize2fs.
# - Every boot: e2fsck -p. Exit 0-3 mounts (1 means repaired; 2 and 3 only ask for a reboot
#   of a mounted or root filesystem, which this is not). Uncorrected errors (bit 4, "run fsck
#   manually") get one e2fsck -fy, since an appliance has no one to run it: files it cannot
#   save go to lost+found, and $REPAIRED tells the kiosk to say so. An operational error (bit 8:
#   the device cannot be opened or read) gets no -fy, which could make a failing card worse. If
#   the partition still cannot be used, the reason goes to $UNAVAILABLE and the kiosk says that
#   nothing will be saved (the session falls back to the tmpfs root).
DATA=/var/lib/dosbox-kiosk
MOUNT_OPTS=rw,noatime,commit=5,data=ordered,errors=remount-ro
UNAVAILABLE=/run/kiosk-data-unavailable
REPAIRED=/run/kiosk-data-repaired

log() {
    echo "kiosk-data: $*" > /dev/kmsg 2>/dev/null || true
    echo "kiosk-data: $*"
}

# The data partition cannot be used this boot: tell the kiosk why (a short reason)
unavailable() {
    log "data partition unavailable: $1"
    printf '%s\n' "$1" > "$UNAVAILABLE" 2>/dev/null || true
    exit 0
}
rm -f "$UNAVAILABLE" "$REPAIRED"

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
    unavailable "no data partition"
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
    *)
        # Only uncorrected filesystem errors (4), nothing operational (8, 16, 32, 128)
        if [ $(( rc & 4 )) -eq 0 ] || [ $(( rc & 248 )) -ne 0 ]; then
            unavailable "e2fsck exit $rc"
        fi
        log "e2fsck $dev: exit $rc, needs manual repair; repairing with e2fsck -fy"
        e2fsck -fy "$dev" >/dev/null 2>&1
        rc=$?
        if [ "$rc" -lt 4 ]; then
            log "e2fsck $dev: repaired by e2fsck -fy (exit $rc); unsaved files are in lost+found"
            : > "$REPAIRED" 2>/dev/null || true
        else
            unavailable "e2fsck exit $rc"
        fi
        ;;
esac

mkdir -p "$DATA"
if mount -t ext4 -o "$MOUNT_OPTS" "$dev" "$DATA"; then
    log "mounted $dev on $DATA"
else
    log "mounting $dev on $DATA failed"
    unavailable "mount failed"
fi

# The data partition belongs to the kiosk user. Images from before the privilege drop hold
# root-owned files: hand everything over once (marker file), and the top directory every boot.
# This runs before any session (no kiosk process can race it); -h -P follow no links, and a marker
# that exists in any form (including a planted link) is never written through.
if [ ! -e "$DATA/.kiosk-owned" ] && [ ! -L "$DATA/.kiosk-owned" ]; then
    chown -R -h -P kiosk:kiosk "$DATA" && : > "$DATA/.kiosk-owned" && chown kiosk:kiosk "$DATA/.kiosk-owned"
fi
chown -h kiosk:kiosk "$DATA"

# Session logs: svlogd runs as root, so it must never meet a link the kiosk user planted. The kiosk
# user owns $DATA and can rename entries in it at any time, so the directory is fixed up here,
# before any session runs (no race): only regular files are kept, everything is root-owned, and it
# is bind-mounted at /run/kiosk-logs (a root-only path). The mount pins this directory, so
# renaming or replacing $DATA/logs later changes nothing for svlogd, which writes only there.
LOGS="$DATA/logs"
if [ -L "$LOGS" ] || { [ -e "$LOGS" ] && [ ! -d "$LOGS" ]; }; then rm -f "$LOGS"; fi
if mkdir -p "$LOGS" &&
   find "$LOGS" -mindepth 1 -maxdepth 1 ! -type f -exec rm -rf {} \; &&
   chown -R -h -P root:root "$LOGS" && chmod 0755 "$LOGS" &&
   mkdir -p /run/kiosk-logs && mount --bind "$LOGS" /run/kiosk-logs; then
    log "session logs in $LOGS (bound at /run/kiosk-logs)"
else
    log "could not prepare $LOGS; the session logs to /run"
fi
