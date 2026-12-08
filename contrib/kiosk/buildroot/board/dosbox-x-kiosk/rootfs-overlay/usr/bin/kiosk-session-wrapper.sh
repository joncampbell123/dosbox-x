#!/bin/sh
# DOSBox-X Kiosk Appliance Session Wrapper (Buildroot BusyBox / KMSDRM / ALSA)
#
# Started (and respawned) by init as root on tty1. Prepares the runtime and data directories, then
# runs DOSBox-X as the unprivileged kiosk user (groups video, audio, input). The only root task left
# at runtime, unmounting a USB stick on "Safe Eject", goes through kiosk-eject-helper.sh.
set -e

KIOSK_USER=kiosk
DATA=/var/lib/dosbox-kiosk
RUNTIME="/run/user/$(id -u "$KIOSK_USER")"

export SDL_VIDEODRIVER=kmsdrm
export SDL_AUDIODRIVER=alsa
export SDL_RENDER_VSYNC=1
export XDG_RUNTIME_DIR="$RUNTIME"
export MESA_SHADER_CACHE_DIR="$DATA/cache/mesa"
export DOSBOX_KIOSK_APPLIANCE=1

# Session files (dispatch images, session configs) live in a private runtime directory
mkdir -p "$RUNTIME" /run/media/kiosk
chown "$KIOSK_USER:$KIOSK_USER" "$RUNTIME"
chmod 0700 "$RUNTIME"

# The data partition's ownership (kiosk) and its logs directory (root) are set up at boot by
# kiosk-data-prepare.sh, before any session runs. This script runs while sessions come and go, so it
# changes nothing the kiosk user owns.

# Seed the default base config on first boot without overwriting user edits
if [ ! -f "$DATA/config/kiosk_base.conf" ] && [ -f /etc/dosbox-kiosk/kiosk_base.conf ]; then
    su -s /bin/sh "$KIOSK_USER" -c "mkdir -p '$DATA/config' && cp /etc/dosbox-kiosk/kiosk_base.conf '$DATA/config/'" \
        2>/dev/null || true
fi

# DOSBox-X's output (tty1 is covered by the kiosk UI) goes through svlogd: timestamped, rotated at
# 4 MB, 3 old files kept (logs/current is the live one), so a guest flooding the log cannot fill
# the data partition. svlogd runs as root (ext4's reserved blocks: a data partition the session
# filled cannot stall svlogd, whose full pipe would then block DOSBox-X on every log line), and
# only in root-controlled directories:
# - /run/kiosk-logs: the data partition's logs directory, cleaned of links and bind-mounted
#   there at boot by kiosk-data-prepare.sh, before any session ran;
# - otherwise (data partition missing or read-only) /run/dosbox-kiosk-logs, recreated each start.
# /run is writable only by root, so the kiosk user can plant nothing on either path.
if grep -q ' /run/kiosk-logs ' /proc/mounts; then
    LOG_DIR=/run/kiosk-logs
else
    LOG_DIR=/run/dosbox-kiosk-logs
    { rm -rf "$LOG_DIR"; mkdir -m 0755 "$LOG_DIR"; } 2>/dev/null || true # Logging must not stop the session
fi
printf 's4194304\nn3\n' > "$LOG_DIR/config" 2>/dev/null || true

# Run from the data partition so cwd-relative output (captures) stays off the tmpfs root.
# (Kiosk mode itself never shows DOSBox-X's "select working folder" prompt.)
cd "$DATA" || true

# su keeps this environment (only HOME, SHELL, USER and LOGNAME change) and the tty1 session.
# The start line, written as the session user, lets the boot test count respawns and check the uid.
su -s /bin/sh "$KIOSK_USER" -c '
    echo "kiosk-session-wrapper: start ($(id))"
    exec /usr/bin/dosbox-x \
        -kiosk-mode \
        -kiosk-db /var/lib/dosbox-kiosk/catalog.db \
        -kiosk-conf /var/lib/dosbox-kiosk/config/kiosk_base.conf' 2>&1 | svlogd -tt "$LOG_DIR"
