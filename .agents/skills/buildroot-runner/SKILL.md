---
name: buildroot-runner
description: >-
  Builds the DOSBox-X Kiosk Buildroot appliance image in WSL from Windows and boot-tests it
  in QEMU, with filtered output. Use whenever changing or verifying anything under
  contrib/kiosk/buildroot, building the appliance, rebuilding one of its packages, or
  checking that the kiosk compiles with GCC on Linux.
---

# Buildroot Runner

`scripts/buildroot.ps1` runs on Windows and drives `scripts/wsl-buildroot.sh` inside WSL Ubuntu. Run it with `pwsh -File .agents/skills/buildroot-runner/scripts/buildroot.ps1 -Action <Action>`.

## The loop

1. **Sync**: `-Action Sync` mirrors the Windows working tree into `~/kiosk-src` in WSL: it checks out the current commit and applies the uncommitted diff. Untracked files are left out and listed; `git add -N` them first.
2. **Configure**: after editing the defconfig or any `Config.in`, run `-Action Defconfig`. It prints Kconfig problems such as recursive dependencies.
3. **Build**: `-Action Build [-Targets <t1>,<t2>] [-LogName <name>]`. No targets builds the whole image. Prints the exit code, elapsed time, last package stage, and on failure the first errors and the log tail. The full log is `~/br-logs/<name>.log` in WSL.
4. **Boot test**: `-Action BootTest [-Wait 300]` runs `contrib/kiosk/buildroot/qemu-boot-test.sh` (from PR #25) on the image. It prints PASS/FAIL per check and copies `serial.log`, `session.log` and `screen.png` to `-ResultDir`, which defaults to `%TEMP%\kiosk-boot-test`. Read `screen.png` to see the screen.

The step is done when Build exits 0 and every BootTest check passes.

## Which targets after which change

| Changed | Build targets |
|---|---|
| kiosk or DOSBox-X sources | `dosbox-x-kiosk-rebuild,all` (re-syncs the local package's source) |
| `configure.ac`, `Makefile.am` | `dosbox-x-kiosk-reconfigure,all` (re-runs autoreconf) |
| a file deleted or renamed in the source | `dosbox-x-kiosk-dirclean,all` (the re-sync never deletes) |
| rootfs overlay, `post-image.sh`, `genimage.cfg` | none (whole image) |
| `linux-kiosk.fragment` | `linux-reconfigure,all` |
| `busybox-kiosk.fragment` (from PR #25) | `busybox-reconfigure,all` |
| a package's options in the defconfig | Defconfig, then `<pkg>-dirclean,all` |
| a package's options in `external.mk` | `<pkg>-dirclean,all` |

Run full builds in the background: a build from an empty output directory takes about 1.5 hours, mostly LLVM for Mesa. `-Output <dir>` picks another output directory (relative to the WSL home), for example `br-clean` to prove a from-scratch build.

## Gotchas

- **Memory:** keep `-Jobs 4`, the default. LLVM at 13 jobs ran WSL out of memory, and the host then killed the build. If a build is killed for low memory, report it and restart it only when the user asks.
- **New scripts:** the repo has `core.filemode=false`, so a new file is recorded as `100644`. Sync restores `+x` on new files that start with `#!`. Before committing a new script, run `git update-index --chmod=+x <file>`.
- **Sync source:** the Windows repo must be a normal clone. Sync cannot fetch from a linked worktree.
- **Pass targets as one comma list:** `-Targets a,b`. `pwsh -File` passes it as one string, which the script splits.
- **KVM:** the boot test falls back to TCG when the WSL user cannot write `/dev/kvm`. A 300 s wait covers the boot. The kiosk shell's countdown is on screen around 45 s, and DOSBox-X's `Z:\>` follows it.

## One-time setup

`-Action Check` lists anything missing. Installing packages changes the user's system: ask before doing it.

```sh
sudo apt install build-essential git rsync bc cpio unzip file wget python3 libncurses-dev perl patch \
    qemu-system-x86 ovmf mtools e2fsprogs
git clone --branch 2025.02.20 --depth 1 https://gitlab.com/buildroot.org/buildroot.git ~/buildroot
```

`~/kiosk-src` is cloned on the first Sync. The output directory is configured on the first Build.
