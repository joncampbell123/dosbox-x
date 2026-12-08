#!/bin/sh
# WSL side of the buildroot-runner skill. Called by buildroot.ps1; runs inside WSL Ubuntu.
#
# wsl-buildroot.sh check
# wsl-buildroot.sh sync <repo-dir> <patch-file>    mirror the Windows working tree into ~/kiosk-src
# wsl-buildroot.sh defconfig                        (re)load the kiosk defconfig into $BR_OUT
# wsl-buildroot.sh build <log-name> [make targets]  make in $BR_OUT, print a filtered summary
# wsl-buildroot.sh boot-test <out-dir> [seconds]    qemu-boot-test.sh on $BR_OUT/images
#
# Environment: BR_OUT (default ~/br-out), BR_JOBS (default 4), BR_DIR (default ~/buildroot),
# KIOSK_SRC (default ~/kiosk-src).
set -eu

BR_DIR="${BR_DIR:-$HOME/buildroot}"
BR_OUT="${BR_OUT:-$HOME/br-out}"
BR_JOBS="${BR_JOBS:-4}"
KIOSK_SRC="${KIOSK_SRC:-$HOME/kiosk-src}"
case "$BR_OUT" in /*) ;; *) BR_OUT="$HOME/$BR_OUT" ;; esac  # relative = under $HOME
LOG_DIR="$HOME/br-logs"
TOOLS="$HOME/br-tools"

# Buildroot refuses a PATH with spaces (WSL appends the Windows PATH), and rejects
# Ubuntu's uutils `install`: use a clean PATH with GNU install first.
clean_path() {
    mkdir -p "$TOOLS"
    if [ -x /usr/bin/gnuinstall ]; then ln -sf /usr/bin/gnuinstall "$TOOLS/install"; fi
    export PATH="$TOOLS:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
}

cmd_check() {
    missing=""
    for t in make gcc g++ git rsync bc cpio unzip file wget perl patch python3 \
             qemu-system-x86_64 mtools debugfs e2fsck; do
        command -v "$t" >/dev/null 2>&1 || missing="$missing $t"
    done
    # Buildroot needs GNU install: Ubuntu's default is GNU on older releases, uutils (with
    # GNU as gnuinstall) on newer ones
    if ! install --version 2>/dev/null | grep -q GNU && [ ! -x /usr/bin/gnuinstall ]; then
        missing="$missing gnu-install"
    fi
    [ -f /usr/share/ovmf/OVMF.fd ] || missing="$missing ovmf"
    [ -d "$BR_DIR" ] || missing="$missing buildroot-clone($BR_DIR)"
    [ -d "$KIOSK_SRC/.git" ] || missing="$missing kiosk-src-clone($KIOSK_SRC)"
    if [ -n "$missing" ]; then echo "MISSING:$missing"; exit 1; fi
    echo "OK: prerequisites present; BR_OUT=$BR_OUT (.config $( [ -f "$BR_OUT/.config" ] && echo present || echo missing))"
    free -g | sed -n 2p
}

# Check out the Windows repo's HEAD commit in ~/kiosk-src, then apply its uncommitted diff
# (made by Windows git, which normalises CRLF; Linux git on /mnt/c sees every file modified).
cmd_sync() {
    repo="$1"; patch="$2"
    if [ ! -d "$KIOSK_SRC/.git" ]; then git clone -q "$repo" "$KIOSK_SRC"; fi
    cd "$KIOSK_SRC"
    git fetch -q "$repo" HEAD
    git checkout -q -f --detach FETCH_HEAD
    git clean -fdq  # ~/kiosk-src is a sync mirror: never point KIOSK_SRC at a working clone
    if [ -s "$patch" ]; then git apply --whitespace=nowarn "$patch"; fi
    # Files new in the patch arrive 0644 (core.filemode=false on Windows): restore +x on scripts
    git -c core.quotePath=false ls-files --others --exclude-standard | while IFS= read -r f; do
        if [ "$(head -c 2 "$f")" = '#!' ]; then chmod +x "$f"; fi
    done
    echo "SYNCED: $(git log -1 --format='%h %s' | cut -c1-80)"
    git status --short | sed 's/^/  /'
}

cmd_defconfig() {
    clean_path
    cd "$BR_DIR"
    make O="$BR_OUT" BR2_EXTERNAL="$KIOSK_SRC/contrib/kiosk/buildroot" \
        dosbox_x_kiosk_x86_64_defconfig > "$LOG_DIR/defconfig.log" 2>&1 || {
        tail -20 "$LOG_DIR/defconfig.log"; exit 1; }
    # Kconfig problems only (the log also holds host-compiler warnings from building kconfig)
    kconfig_issues='recursive dependency\|Config\.in:[0-9]*:warning\|unmet direct dependencies\|defconfig:[0-9]*:warning'
    if grep -q "$kconfig_issues" "$LOG_DIR/defconfig.log"; then
        grep -A4 "$kconfig_issues" "$LOG_DIR/defconfig.log"
    fi
    echo "DEFCONFIG: loaded into $BR_OUT"
}

cmd_build() {
    name="$1"; shift
    clean_path
    if [ ! -f "$BR_OUT/.config" ]; then cmd_defconfig; fi
    log="$LOG_DIR/$name.log"
    cd "$BR_DIR"
    start=$(date +%s)
    rc=0
    make O="$BR_OUT" BR2_JLEVEL="$BR_JOBS" "$@" > "$log" 2>&1 || rc=$?
    echo "EXIT=$rc ELAPSED=$(( $(date +%s) - start ))s JOBS=$BR_JOBS LOG=$log"
    stage="$(grep '>>>' "$log" | tail -1 | tr -d '\033' | sed 's/\[[0-9;]*m//g')"
    echo "LAST STAGE: ${stage:-(none)}"
    if [ "$rc" -ne 0 ]; then
        echo "FIRST ERRORS:"
        # skip compiler command lines (their flags and file names mention "error")
        grep -n 'error:\|Error [0-9]\|\*\*\*\|No such file' "$log" | grep -v -- ' -c .* -o ' | head -15
        echo "LOG TAIL:"
        tail -15 "$log"
    elif [ -f "$BR_OUT/images/dosbox-x-kiosk-appliance.img" ]; then
        ls -la --time-style=+%T "$BR_OUT/images/dosbox-x-kiosk-appliance.img"
    fi
    return "$rc"
}

cmd_boot_test() {
    out="$1"; wait="${2:-300}"
    script="$KIOSK_SRC/contrib/kiosk/buildroot/qemu-boot-test.sh"
    mkdir -p "$out"
    for f in serial.log session.log screen.png; do
        rm -f "$out/$f"  # never leave a previous run's file looking current
    done
    [ -f "$script" ] || { echo "MISSING: $script (added in PR #25)"; exit 1; }
    work="$HOME/qemu-boot-test"
    rm -rf "$work"
    rc=0
    sh "$script" "$BR_OUT/images" "$work" "$wait" || rc=$?
    copied=""
    for f in serial.log session.log screen.png; do
        if cp "$work/$f" "$out/$f" 2>/dev/null; then copied="$copied $f"; fi
    done
    echo "COPIED:${copied:- nothing} -> $out"
    return "$rc"
}

mkdir -p "$LOG_DIR"
action="${1:?usage: wsl-buildroot.sh check|sync|defconfig|build|boot-test ...}"
shift
case "$action" in
    check) cmd_check ;;
    sync) cmd_sync "$@" ;;
    defconfig) cmd_defconfig ;;
    build) cmd_build "$@" ;;
    boot-test) cmd_boot_test "$@" ;;
    *) echo "unknown action: $action" >&2; exit 2 ;;
esac
