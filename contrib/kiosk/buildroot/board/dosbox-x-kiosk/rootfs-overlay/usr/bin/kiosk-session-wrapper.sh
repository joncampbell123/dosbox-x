#!/bin/sh
# DOSBox-X Kiosk Appliance Session Wrapper (Buildroot BusyBox / KMSDRM / ALSA)
set -e

export SDL_VIDEODRIVER=kmsdrm
export SDL_AUDIODRIVER=alsa
export SDL_RENDER_VSYNC=1
export XDG_RUNTIME_DIR=/run/user/1000
export MESA_SHADER_CACHE_DIR=/var/lib/dosbox-kiosk/cache/mesa
export DOSBOX_KIOSK_APPLIANCE=1

mkdir -p /run/user/1000/kiosk /run/media/kiosk /var/lib/dosbox-kiosk/config /var/lib/dosbox-kiosk/cache/mesa

# Seed immutable default base config on first boot into the writable data partition without overwriting user edits
if [ ! -f /var/lib/dosbox-kiosk/config/kiosk_base.conf ] && [ -f /etc/dosbox-kiosk/kiosk_base.conf ]; then
    cp /etc/dosbox-kiosk/kiosk_base.conf /var/lib/dosbox-kiosk/config/kiosk_base.conf
fi

rm -f /run/user/1000/kiosk/kiosk_dispatch.img

# DOSBox-X's log goes to the data partition (tty1 is covered by the kiosk UI). The previous
# session's log is kept (its last 4 MB); in-session relaunches re-exec with the same
# descriptors and append. Best effort: if the data partition is read-only (ext4
# errors=remount-ro) or missing, log to the /tmp tmpfs instead, so the kiosk still starts
# (with its in-memory catalog fallback) rather than init respawning this wrapper forever.
LOG_DIR=/var/lib/dosbox-kiosk/logs
LOG=/tmp/dosbox-kiosk-session.log
touch "$LOG" 2>/dev/null || LOG=/dev/null
if mkdir -p "$LOG_DIR" 2>/dev/null; then
    rotated=yes
    if [ -f "$LOG_DIR/session.log" ]; then
        # Drop the old log only once its tail is safely copied. If the copy fails (e.g. a
        # full partition), keep the old log intact and use the /tmp fallback this time.
        { tail -c 4194304 "$LOG_DIR/session.log" > "$LOG_DIR/session.log.1" &&
          rm -f "$LOG_DIR/session.log"; } 2>/dev/null || rotated=no
    fi
    # touch fails on a read-only filesystem (and a failed redirection on exec would exit sh)
    if [ "$rotated" = yes ] && touch "$LOG_DIR/session.log" 2>/dev/null; then
        LOG="$LOG_DIR/session.log"
    fi
fi

# Run from the data partition so cwd-relative output (captures) stays off the tmpfs root.
# (Kiosk mode itself never shows DOSBox-X's "select working folder" prompt.)
cd /var/lib/dosbox-kiosk || true

exec /usr/bin/dosbox-x \
    -kiosk-mode \
    -kiosk-db /var/lib/dosbox-kiosk/catalog.db \
    -kiosk-conf /var/lib/dosbox-kiosk/config/kiosk_base.conf \
    > "$LOG" 2>&1
