# DOSBox-X Kiosk Edition — Dual-Target Host Deployment Guide

This directory contains the host-layer packaging for both **Buildroot Old-Laptop Appliances** and **systemd-based Linux Kiosk setups**, complementing **Desktop "Big Picture" Mode** on Windows and Linux.

---

## 1. Desktop "Big Picture" Mode (Windows 10/11 & Desktop Linux)

Launch DOSBox-X directly into the Kiosk Pre-Boot Shell without any daemon or special privileges:

```sh
# Windows
dosbox-x.exe -kiosk-mode

# Desktop Linux
dosbox-x -kiosk-mode
```

- **Data Root:**
  - Windows: `%LOCALAPPDATA%\DOSBox-Kiosk\` (`catalog.db`, `config/`, `media_pool/`, `os_installers/`, `ingest_staging/`, `machines/`, `cache/icons/`)
  - Linux: `$XDG_DATA_HOME/dosbox-kiosk/` or `~/.local/share/dosbox-kiosk/`
- **Removable USB / Optical Media:**
  - Windows automatically detects `DRIVE_REMOVABLE` and `DRIVE_CDROM` via `GetLogicalDrives()` + `GetDriveTypeW()`.
  - Desktop Linux watches `/run/media/$USER/` and `/media/$USER/` via non-blocking `inotify`.
  - Inserted volumes are scanned up to 3 levels deep for disk images (`.img`, `.ima`, `.vfd`, `.iso`, `.cue`) and importable archives (`setup_*.exe`, `.zip`).
- **Clean Exit:** Select **Exit Kiosk** in the header bar or **Settings** tab to return cleanly to the host desktop OS.

---

## 2. Buildroot Old-Laptop Appliance (`BR2_PACKAGE_DOSBOX_X_KIOSK=y`)

Designed for repurposed x86_64 laptops (ThinkPads, netbooks) with zero X11/Wayland/PulseAudio/`udisks2`/`polkit` overhead, direct SDL2 `KMSDRM` + `ALSA`, read-only SquashFS + tmpfs OverlayFS root, and crash-safe Ext4 `/var/lib/dosbox-kiosk/`.

Graphics are desktop OpenGL without X11: Mesa's EGL behind libglvnd's `libOpenGL`, with SDL's KMSDRM backend creating the GL context through EGL (see `buildroot/external.mk`). The kernel drives Intel (i915), virtio-gpu and QEMU std VGA (Bochs) displays, and falls back to `simpledrm` on the firmware framebuffer; AMD and Nouveau GPUs have no kernel driver in the image yet.

### Building the Appliance Image (on Linux / WSL2)

```bash
# 1. Fetch Buildroot 2025.02 LTS (tested with 2025.02.20)
git clone --branch 2025.02.20 --depth 1 https://gitlab.com/buildroot.org/buildroot.git
cd buildroot

# 2. Configure using the DOSBox-X Kiosk BR2_EXTERNAL tree
make O=$HOME/br-out BR2_EXTERNAL=/path/to/dosbox-x-kiosk/contrib/kiosk/buildroot dosbox_x_kiosk_x86_64_defconfig

# 3. Build the 3-partition GPT image (ESP + SquashFS RO + Ext4 Data)
make O=$HOME/br-out BR2_JLEVEL=4
```

The resulting bootable image is written to `$HOME/br-out/images/dosbox-x-kiosk-appliance.img`.

- Mesa pulls in LLVM, the longest and most memory-hungry part of the build. `BR2_JLEVEL=4` keeps it within 15 GB of RAM; raise it on a bigger machine.
- Under WSL, keep the source and output directories on the Linux filesystem (clone the repo into WSL rather than building from `/mnt/c`), and run `make` with a PATH free of Windows entries: Buildroot refuses a PATH containing spaces.

### Boot-Testing the Image in QEMU

```bash
# Needs qemu-system-x86_64, OVMF, mtools, e2fsprogs (debugfs) and python3
/path/to/dosbox-x-kiosk/contrib/kiosk/buildroot/qemu-boot-test.sh $HOME/br-out/images $HOME/qemu-boot-test 300
```

The script boots a copy of the image under UEFI (KVM when `/dev/kvm` is writable, else TCG), takes a screenshot, powers off, and reads the data partition. It passes when the kernel reaches init without a panic, the data partition was checked and mounted, dosbox-x never traps and its wrapper starts exactly once as the `kiosk` user, the catalog and session log are on the data partition, and the log shows a desktop OpenGL context. With `GROW=2G` in the environment it boots a copy enlarged by 2 GB and also checks that the data partition grew to fill it. Outputs: `serial.log`, `screen.png`, `session.log`.

On the appliance:
- **Privileges:** DOSBox-X runs as the unprivileged `kiosk` user (uid 1000; groups `video`, `audio`, `input`). Init starts `kiosk-session-wrapper.sh` as root to prepare directories, and it then switches user. The one root task left, unmounting a USB stick on Safe Eject, goes through `kiosk-eject-helper.sh`, which unmounts only what the automount helper mounted under `/run/media/kiosk`.
- **Data partition:** `kiosk-data-prepare.sh` runs `e2fsck -p` on it every boot. On the first boot from a disk larger than the image, it grows the partition and filesystem to fill the disk.
- **Log:** DOSBox-X's log is `/var/lib/dosbox-kiosk/logs/current`, timestamped and rotated by svlogd at 4 MB, with 3 old files kept.

### Flashing to Internal SSD / USB Stick

```bash
sudo dd if=$HOME/br-out/images/dosbox-x-kiosk-appliance.img of=/dev/sdX bs=4M status=progress conv=fsync
```

---

## 3. Optional `systemd` Profile (Arch / Debian / Ubuntu Appliance)

For full Linux distributions using `systemd`:

1. Build DOSBox-X with `--enable-sdl2 --enable-kiosk`. Optionally install `libsystemd-dev` (Debian/Ubuntu) or `systemd-libs` (Arch) before configuring to enable `HAVE_LIBSYSTEMD=1` (`sd_notify` readiness + watchdog heartbeats), then uncomment `Type=notify` and `WatchdogSec=30` in `dosbox-kiosk.service`.
2. Provision the `kiosk` system group/account, base config, udev automount rules, and systemd unit:
   ```bash
   getent group kiosk >/dev/null || sudo groupadd -r kiosk
   id -u kiosk >/dev/null 2>&1 || sudo useradd -r -g kiosk -m -d /var/lib/dosbox-kiosk -s /usr/sbin/nologin kiosk
   sudo install -d -o kiosk -g kiosk -m 0755 /var/lib/dosbox-kiosk /var/lib/dosbox-kiosk/config
   sudo install -o kiosk -g kiosk -m 0644 contrib/kiosk/buildroot/board/dosbox-x-kiosk/rootfs-overlay/etc/dosbox-kiosk/kiosk_base.conf /var/lib/dosbox-kiosk/config/
   sudo install -m 0644 contrib/kiosk/systemd/dosbox-kiosk.service /etc/systemd/system/
   sudo install -m 0644 contrib/kiosk/systemd/kiosk-usb-mount@.service /etc/systemd/system/
   sudo install -m 0644 contrib/kiosk/systemd/99-kiosk-automount-systemd.rules /etc/udev/rules.d/
   sudo install -m 0755 contrib/kiosk/buildroot/board/dosbox-x-kiosk/rootfs-overlay/usr/libexec/kiosk-usb-mount.sh /usr/libexec/
   # Safe Eject: the kiosk user cannot unmount; this root helper does it on request
   sudo install -m 0755 contrib/kiosk/buildroot/board/dosbox-x-kiosk/rootfs-overlay/usr/libexec/kiosk-eject-helper.sh /usr/libexec/
   sudo install -m 0644 contrib/kiosk/systemd/kiosk-eject-helper.service /etc/systemd/system/
   sudo udevadm control --reload-rules
   sudo udevadm trigger --subsystem-match=block --action=add
   sudo systemctl daemon-reload
   # Mount any already-connected USB partitions immediately (systemd only runs SYSTEMD_WANTS on new device activation)
   for dev in $(lsblk -lnpo NAME,TRAN,FSTYPE | awk '$2=="usb" && $3!="" {sub(/^\/dev\//,"",$1); print $1}'); do
       sudo systemctl start "kiosk-usb-mount@${dev}.service"
   done
   sudo systemctl enable --now kiosk-eject-helper.service dosbox-kiosk.service
   ```
