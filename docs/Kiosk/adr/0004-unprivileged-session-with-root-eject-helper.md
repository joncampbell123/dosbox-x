# The appliance session runs unprivileged; a root helper does the unmounts

**Status:** accepted, Phase 9 step 6b (PR #27, `1bf91a7bd`)

On the Phase 8 appliance, DOSBox-X ran as root under BusyBox init, so a guest program or a crafted import that escaped the emulator would own the machine. We run the session as a `kiosk` user (uid 1000; groups `video`, `audio`, `input`). That user cannot unmount a USB stick (`umount2` returns EPERM), so Safe Eject writes the mount path to `/run/kiosk-eject`, a FIFO read by a root helper (`kiosk-eject-helper.sh`), and waits up to 5 s for the mount point to go. The helper unmounts only a direct child of `/run/media/kiosk` that `kiosk-usb-mount.sh` recorded, and never lazily.

## Considered options

- **Keep running as root.** Rejected: the emulator parses untrusted disk images and archives.
- **udisks2 / polkit.** Rejected: Phase 8 kept them out of the image on purpose.
- *Reconstructed for this record, not discussed at the time:* **`CAP_SYS_ADMIN` for the session** (close to root) and **a setuid unmount binary** (new privileged C code to write and audit). The FIFO helper is a few lines of shell that takes nothing but a path and checks it against its own state.

## Consequences

- Root still runs first: init starts the session wrapper as root, which prepares `/run/user/1000` and then `su`s to `kiosk`. Every root step that touches a kiosk-writable path is a privilege-escalation risk, and review found three (a planted symlink in the `/tmp` log fallback, root writing svlogd's config into a kiosk-owned directory, root touching the migration marker). Root work now happens at boot in `kiosk-data-prepare.sh`, before any session runs.
- svlogd runs as root so a full data partition cannot stall the log pipe and block DOSBox-X; its directory is made root-owned at boot and bind-mounted at the root-only `/run/kiosk-logs`, so a kiosk-renamed `logs` directory cannot redirect it.
- The helper has no reply channel, so the UI waits up to 5 s; a busy stick costs the full wait, and on a desktop Linux build without the helper every eject the user may not do waits too.
- USB sticks with ext2/3/4, btrfs or xfs mount without an ownership mapping, so files not readable by others stay unreadable to the session.
- The systemd profile ships the same helper as `kiosk-eject-helper.service`.
