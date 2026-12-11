#!/bin/sh
# WSL side of the buildroot-runner skill. Called by buildroot.ps1; runs inside WSL Ubuntu.
#
# wsl-buildroot.sh check
# wsl-buildroot.sh sync <repo-dir> <patch-file>    mirror the Windows working tree into ~/kiosk-src
# wsl-buildroot.sh defconfig                        (re)load the kiosk defconfig into $BR_OUT
# wsl-buildroot.sh build <log-name> [make targets]  make in $BR_OUT, print a filtered summary
# wsl-buildroot.sh boot-test <out-dir> [seconds]    qemu-boot-test.sh on $BR_OUT/images
# wsl-buildroot.sh powercut-test <out-dir> [cycles] qemu-powercut-test.sh on $BR_OUT/images
# wsl-buildroot.sh firstrun-test <out-dir>          qemu-firstrun-test.sh on $BR_OUT/images
# wsl-buildroot.sh native-test <repo-dir> <patch-file> [gtest-filter]
#                                                   native Linux debug build + gtest suite
#
# Environment: BR_OUT (default ~/br-out), BR_JOBS (default 4), BR_DIR (default ~/buildroot),
# KIOSK_SRC (default ~/kiosk-src), KIOSK_NATIVE (default ~/kiosk-native).
set -eu

BR_DIR="${BR_DIR:-$HOME/buildroot}"
BR_OUT="${BR_OUT:-$HOME/br-out}"
BR_JOBS="${BR_JOBS:-4}"
KIOSK_SRC="${KIOSK_SRC:-$HOME/kiosk-src}"
KIOSK_NATIVE="${KIOSK_NATIVE:-$HOME/kiosk-native}"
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
    # Each step fails explicitly: callers may run this where set -e is suspended (if/||), and a
    # failed fetch must not leave the previous FETCH_HEAD to be built as if it were current
    if [ ! -d "$KIOSK_SRC/.git" ]; then git clone -q "$repo" "$KIOSK_SRC" || return 1; fi
    cd "$KIOSK_SRC" || return 1
    git fetch -q "$repo" HEAD || { echo "SYNC: git fetch failed"; return 1; }
    git checkout -q -f --detach FETCH_HEAD || { echo "SYNC: checkout failed"; return 1; }
    git clean -fdq || return 1  # ~/kiosk-src is a sync mirror: never point KIOSK_SRC at a working clone
    if [ -s "$patch" ]; then
        git apply --whitespace=nowarn "$patch" || { echo "SYNC: the working-tree patch did not apply"; return 1; }
    fi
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

cmd_powercut_test() {
    out="$1"; cycles="${2:-10}"
    script="$KIOSK_SRC/contrib/kiosk/buildroot/qemu-powercut-test.sh"
    mkdir -p "$out"
    rm -f "$out"/serial-*.log "$out/session.log" "$out/results.txt"  # no stale results
    [ -f "$script" ] || { echo "MISSING: $script (added in part 23)"; exit 1; }
    work="$HOME/qemu-powercut-test"
    rm -rf "$work"
    rc=0
    CYCLES="$cycles" sh "$script" "$BR_OUT/images" "$work" || rc=$?
    cp "$work"/results.txt "$work"/session.log "$work"/serial-*.log "$out/" 2>/dev/null || true
    echo "COPIED: $(cd "$out" && ls | tr '\n' ' ')-> $out"
    return "$rc"
}

cmd_firstrun_test() {
    out="$1"
    script="$KIOSK_SRC/contrib/kiosk/buildroot/qemu-firstrun-test.sh"
    mkdir -p "$out"
    # No stale results; only this test's files (a BootTest screen.png may share the directory)
    rm -f "$out"/serial-1.log "$out"/serial-2.log "$out/session.log" \
        "$out/countdown.png" "$out/hub.png" "$out/return.png"
    [ -f "$script" ] || { echo "MISSING: $script (added in part 24)"; exit 1; }
    work="$HOME/qemu-firstrun-test"
    rm -rf "$work"
    rc=0
    sh "$script" "$BR_OUT/images" "$work" || rc=$?
    # A file the test did not produce is skipped; one that exists but will not copy is a failure
    copied=""
    for f in serial-1.log serial-2.log session.log countdown.png hub.png return.png; do
        [ -f "$work/$f" ] || continue
        if cp "$work/$f" "$out/"; then copied="$copied$f "; else
            echo "COPY FAILED: $work/$f -> $out"
            [ "$rc" -ne 0 ] || rc=1
        fi
    done
    echo "COPIED: $copied-> $out"
    return "$rc"
}

# Native Linux debug build of the synced tree, then the gtest suite (tests/tests.h is compiled
# into src/debug/debug.cpp in C_DEBUG builds). Its own mirror: build products in ~/kiosk-src
# would be rsynced into Buildroot's package build.
cmd_native_test() {
    repo="$1"; patch="$2"; filter="${3:-Kiosk*}"
    saved_src="$KIOSK_SRC"
    KIOSK_SRC="$KIOSK_NATIVE"
    if ! ( cmd_sync "$repo" "$patch" ) > "$LOG_DIR/native-sync.log" 2>&1; then
        echo "SYNC FAILED:"; cat "$LOG_DIR/native-sync.log"; exit 1
    fi
    KIOSK_SRC="$saved_src"
    head -1 "$LOG_DIR/native-sync.log"
    clean_path
    cd "$KIOSK_NATIVE"
    if [ ! -f Makefile ] || [ configure.ac -nt Makefile ]; then
        { ./autogen.sh && ./configure --enable-sdl2 --enable-kiosk --enable-debug --disable-x11; } \
            > "$LOG_DIR/native-configure.log" 2>&1 || {
            echo "CONFIGURE FAILED: $LOG_DIR/native-configure.log"; tail -15 "$LOG_DIR/native-configure.log"; exit 1; }
    fi
    start=$(date +%s)
    if ! make -j"$(( BR_JOBS + 2 ))" > "$LOG_DIR/native-build.log" 2>&1; then
        echo "BUILD FAILED ($(( $(date +%s) - start ))s): $LOG_DIR/native-build.log"
        grep -n 'error:\|undefined reference' "$LOG_DIR/native-build.log" | head -15
        exit 1
    fi
    echo "BUILT in $(( $(date +%s) - start ))s"
    mkdir -p "$HOME/native-run"
    cd "$HOME/native-run"
    rc=0
    timeout 1200 "$KIOSK_NATIVE/src/dosbox-x" -tests --gtest_filter="$filter" \
        > "$LOG_DIR/native-tests.log" 2>&1 || rc=$?
    grep -E '^\[==========\]|^\[  PASSED  \]|^\[  FAILED  \]|^\[  SKIPPED \]' "$LOG_DIR/native-tests.log" | sort -u
    echo "EXIT=$rc LOG=$LOG_DIR/native-tests.log"
    return "$rc"
}

mkdir -p "$LOG_DIR"
action="${1:?usage: wsl-buildroot.sh check|sync|defconfig|build|boot-test|powercut-test|firstrun-test|native-test ...}"
shift
case "$action" in
    check) cmd_check ;;
    sync) cmd_sync "$@" ;;
    defconfig) cmd_defconfig ;;
    build) cmd_build "$@" ;;
    boot-test) cmd_boot_test "$@" ;;
    powercut-test) cmd_powercut_test "$@" ;;
    firstrun-test) cmd_firstrun_test "$@" ;;
    native-test) cmd_native_test "$@" ;;
    *) echo "unknown action: $action" >&2; exit 2 ;;
esac
