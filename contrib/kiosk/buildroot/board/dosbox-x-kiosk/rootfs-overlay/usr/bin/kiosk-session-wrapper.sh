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
# the data partition. On a read-only or missing data partition it goes to a tmpfs directory
# instead: under /run, which only root can write, recreated each start (in world-writable /tmp
# the kiosk user could plant a symlink there for root to chown). Root writes nothing inside a
# kiosk-owned directory; svlogd's config is written as kiosk below.
LOG_DIR="$DATA/logs"
if ! su -s /bin/sh "$KIOSK_USER" -c "mkdir -p '$LOG_DIR' && test -w '$LOG_DIR'" 2>/dev/null; then
    LOG_DIR=/run/dosbox-kiosk-logs
    { rm -rf "$LOG_DIR"; mkdir -m 0700 "$LOG_DIR" && chown "$KIOSK_USER:$KIOSK_USER" "$LOG_DIR"; } 2>/dev/null ||
        true # Logging must not stop the session (svlogd then fails, but DOSBox-X starts)
fi
export KIOSK_LOG_DIR="$LOG_DIR"

# Run from the data partition so cwd-relative output (captures) stays off the tmpfs root.
# (Kiosk mode itself never shows DOSBox-X's "select working folder" prompt.)
cd "$DATA" || true

# su keeps this environment (only HOME, SHELL, USER and LOGNAME change) and the tty1 session.
# The start line lets the boot test count respawns.
exec su -s /bin/sh "$KIOSK_USER" -c '
    printf "s4194304\nn3\n" > "$KIOSK_LOG_DIR/config" 2>/dev/null
    {
        echo "kiosk-session-wrapper: start ($(id))"
        exec /usr/bin/dosbox-x \
            -kiosk-mode \
            -kiosk-db /var/lib/dosbox-kiosk/catalog.db \
            -kiosk-conf /var/lib/dosbox-kiosk/config/kiosk_base.conf
    } 2>&1 | svlogd -tt "$KIOSK_LOG_DIR"'
