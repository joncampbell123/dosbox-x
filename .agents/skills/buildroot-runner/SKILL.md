---
name: buildroot-runner
description: >-
  Builds the DOSBox-X Kiosk Buildroot appliance image in WSL from Windows and boot-tests it
  in QEMU, with filtered output. Use whenever changing or verifying anything under
  contrib/kiosk/buildroot, building the appliance, rebuilding one of its packages, or
  checking the kiosk on Linux: GCC build and the Kiosk* unit tests.
---

# Buildroot Runner

`scripts/buildroot.ps1` runs on Windows and drives `scripts/wsl-buildroot.sh` inside WSL Ubuntu. Run it with `pwsh -File .agents/skills/buildroot-runner/scripts/buildroot.ps1 -Action <Action>`.

## The loop

1. **Sync**: `-Action Sync` mirrors the Windows working tree into `~/kiosk-src` in WSL: it checks out the current commit and applies the uncommitted diff. Untracked files are left out and listed; `git add -N` them first.
2. **Configure**: after editing the defconfig or any `Config.in`, run `-Action Defconfig`. It prints Kconfig problems such as recursive dependencies.
3. **Build**: `-Action Build [-Targets <t1>,<t2>] [-LogName <name>]`. No targets builds the whole image. Prints the exit code, elapsed time, last package stage, and on failure the first errors and the log tail. The full log is `~/br-logs/<name>.log` in WSL.
4. **Boot test**: `-Action BootTest [-Wait 300]` runs `contrib/kiosk/buildroot/qemu-boot-test.sh` on the image. It prints PASS/FAIL per check and copies `serial.log`, `session.log` and `screen.png` to `-ResultDir`, which defaults to `%TEMP%\kiosk-boot-test`. Read `screen.png` to see the screen.
5. **Power-cut test** (after changes to storage, the catalog or the data-partition scripts): `-Action PowerCutTest [-Cycles 10]` runs `qemu-powercut-test.sh`. It seeds a game that writes forever, cuts the power on the same disk at spread-out moments, and checks e2fsck, the catalog and the next boot each time. Then it does a final boot and a damaged-partition repair. It takes about 30 minutes under TCG, longer than a foreground shell call may run: start it in the background. It copies `results.txt` (one line per cut: how far the boot got, e2fsck, catalog, play count, game writes), `session.log` and `serial-<n>.log` to `-ResultDir`, which defaults to `%TEMP%\kiosk-powercut-test`.
6. **First-run test** (after changes to the countdown, launches or the return to the hub): `-Action FirstRunTest` runs `qemu-firstrun-test.sh`, about 7 minutes under TCG. A first boot on an empty data partition gets Shift through QEMU's monitor (`sendkey`) during the countdown, which must cancel it. Then a seeded Integrated DOS title that exits must run and return to the hub, with a play count of 1 and no wrapper restart. It copies `serial-1.log`, `serial-2.log`, `session.log`, `countdown.png`, `hub.png` and `return.png` to `-ResultDir`, which defaults to `%TEMP%\kiosk-firstrun-test`. `qemu-lib.sh` has `ql_monitor` (any monitor command) and `ql_screendump` for new tests.

The step is done when Build exits 0 and every BootTest check passes.

## Linux unit tests

`-Action Test [-Filter 'Kiosk*']` syncs the tree into its own mirror, `~/kiosk-native`, does a native debug build (`--enable-debug --enable-kiosk`; incremental after the first), and runs `dosbox-x -tests --gtest_filter=<Filter>`. It prints the gtest summary and the failed tests; the log is `~/br-logs/native-tests.log`. Use it for any kiosk code with a POSIX or Linux branch: the Windows suite never compiles those. `#if defined(__linux__)` tests run only here.

It needs the native build deps once: `libsdl2-dev libasound2-dev libfluidsynth-dev libpng-dev zlib1g-dev libncurses-dev autoconf automake libtool pkg-config`.

`contrib/kiosk/buildroot/eject-helper-test.sh` tests the root eject helper's validation against a fake mount tree; run it in WSL with `sh`.

## Which targets after which change

| Changed | Build targets |
|---|---|
| kiosk or DOSBox-X sources | `dosbox-x-kiosk-rebuild,all` (re-syncs the local package's source) |
| `configure.ac`, `Makefile.am` | `dosbox-x-kiosk-reconfigure,all` (re-runs autoreconf) |
| a file deleted or renamed in the source | `dosbox-x-kiosk-dirclean`, then `all` (the re-sync never deletes) |
| rootfs overlay, `post-image.sh`, `genimage.cfg` | none (whole image) |
| `linux-kiosk.fragment` | `linux-reconfigure,all` |
| `busybox-kiosk.fragment` | `busybox-reconfigure,all` |
| a package's options in the defconfig (including turning on a sub-option of a package already built, e.g. util-linux binaries) | Defconfig, then `<pkg>-dirclean`, then `all` |
| a package's options in `external.mk` | `<pkg>-dirclean`, then `all` |

Run full builds in the background: a build from an empty output directory takes about 1.5 hours, mostly LLVM for Mesa. `-Output <dir>` picks another output directory (relative to the WSL home), for example `br-clean` to prove a from-scratch build.

## Gotchas

- **Memory:** keep `-Jobs 4`, the default. LLVM at 13 jobs ran WSL out of memory, and the host then killed the build. If a build is killed for low memory, report it and restart it only when the user asks.
- **New scripts:** the repo has `core.filemode=false`, so a new file is recorded as `100644`. Sync restores `+x` on new files that start with `#!`. Before committing a new script, run `git update-index --chmod=+x <file>`.
- **Sync source:** the Windows repo must be a normal clone. Sync cannot fetch from a linked worktree.
- **Clean in its own Build:** run `<pkg>-dirclean` targets in one Build and `all` in the next. In a single make run, `all` can treat a package it already saw as up to date and skip rebuilding it (part 19: `e2fsprogs-dirclean,all` left e2fsprogs out of the image). `-rebuild` and `-reconfigure` are safe to combine with `all`.
- **Pass targets as one comma list:** `-Targets a,b`. `pwsh -File` passes it as one string, which the script splits.
- **KVM:** the boot test falls back to TCG when the WSL user cannot write `/dev/kvm`. A 300 s wait covers the boot. The kiosk shell's countdown is on screen around 45 s, and DOSBox-X's `Z:\>` follows it.

## One-time setup

`-Action Check` lists anything missing. Installing packages changes the user's system: ask before doing it.

```sh
sudo apt install build-essential git rsync bc cpio unzip file wget python3 libncurses-dev perl patch \
    qemu-system-x86 ovmf mtools e2fsprogs
git clone --branch 2025.02.20 --depth 1 https://gitlab.com/buildroot.org/buildroot.git ~/buildroot
```

`~/kiosk-src` is cloned on the first Sync, and `~/kiosk-native` on the first Test. The output directory is configured on the first Build.
