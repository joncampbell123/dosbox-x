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

# The data partition belongs to the kiosk user. Images from before the privilege drop hold
# root-owned files: hand everything over once (marker file), and the top directory every boot.
# Best effort: a read-only or missing data partition must not stop the session.
# Root must never follow a link the kiosk user can plant: -h -P changes links themselves and
# never traverses them. ($DATA is the mount root; its parent is root-owned.)
# The marker is only tested by root (-e/-L: a planted link counts as present) and created by kiosk.
{
    if [ ! -e "$DATA/.kiosk-owned" ] && [ ! -L "$DATA/.kiosk-owned" ]; then
        chown -R -h -P "$KIOSK_USER:$KIOSK_USER" "$DATA" &&
            su -s /bin/sh "$KIOSK_USER" -c "touch '$DATA/.kiosk-owned'"
    fi
    chown -h "$KIOSK_USER:$KIOSK_USER" "$DATA"
} 2>/dev/null || true

# Seed the default base config on first boot without overwriting user edits
if [ ! -f "$DATA/config/kiosk_base.conf" ] && [ -f /etc/dosbox-kiosk/kiosk_base.conf ]; then
    su -s /bin/sh "$KIOSK_USER" -c "mkdir -p '$DATA/config' && cp /etc/dosbox-kiosk/kiosk_base.conf '$DATA/config/'" \
        2>/dev/null || true
fi

# DOSBox-X's output (tty1 is covered by the kiosk UI) goes through svlogd: timestamped, rotated at
# 4 MB, 3 old files kept (logs/current is the live one), so a guest flooding the log cannot fill
# the data partition. svlogd runs as root in a root-owned directory:
# - root may use ext4's reserved blocks, so a data partition the session filled cannot stall
#   svlogd (a stalled svlogd fills the pipe, and DOSBox-X then blocks on every log line);
# - the kiosk user cannot plant links in it for root to follow.
# The directory is made root-owned again on every start (chown -R -h -P follows no links; a link
# or a non-directory in its place is replaced). On a read-only or missing data partition the log
# goes to /run instead.
prepare_log_dir() {
    if [ -L "$1" ] || { [ -e "$1" ] && [ ! -d "$1" ]; }; then rm -f "$1" || return 1; fi
    mkdir -p "$1" && chown -R -h -P root:root "$1" && chmod 0755 "$1" &&
        printf 's4194304\nn3\n' > "$1/config"
}
LOG_DIR="$DATA/logs"
if ! prepare_log_dir "$LOG_DIR" 2>/dev/null; then
    LOG_DIR=/run/dosbox-kiosk-logs
    prepare_log_dir "$LOG_DIR" 2>/dev/null || true # Logging must not stop the session
fi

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
