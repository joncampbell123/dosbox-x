# DOSBox-X Kiosk Edition: User & Manual Testing Guide

How to launch, use and manually test the Kiosk Edition on the desktop (Windows, desktop Linux) and on the Buildroot appliance. It covers everything through Phase 8 plus the Phase 9 hardening:

- **Phases 1–2:** SQLite catalog, hardware archetypes, `.conf` synthesis, the lifecycle state machine, auto-boot countdown and guest shutdown traps
- **Phase 3:** the boot injector for real-HDD guests (MS-DOS, FreeDOS, Windows 3.x, Windows 95/98)
- **Phase 4:** the runtime disk-swap overlay (`F12+D`)
- **Phase 5:** the Big-Picture hub and the New Machine wizard
- **Phase 6:** Scan Software, which finds programs installed on a machine's hard disk image
- **Phase 7:** GOG and Steam import
- **Phase 8:** USB media and Safe Eject, the desktop data folder, the appliance

For why things are built the way they are, see the [architecture decision records](adr/README.md).

---

## 1. Launching

### Windows (x64)
After building `Debug SDL2 | x64` (or `Release SDL2 | x64`):

```powershell
& ".\bin\x64\Debug SDL2\dosbox-x.exe" -kiosk-mode
```

### Command-line flags

| Flag | Description |
|---|---|
| `-kiosk-mode` | Starts the Kiosk Edition: hub, catalog, countdown, overlay, guest shutdown traps. Without it, DOSBox-X behaves as upstream. |
| `-kiosk-db <path>` | Uses this catalog database instead of the default `catalog.db` in the data folder (below). Handy for an isolated test catalog. |
| `-kiosk-conf <path>` | A base `dosbox-x.conf` used beneath every synthesized machine profile, in place of the built-in base (fullscreen, `output = openglpp`, the kiosk mapper file, …). Without it, or if the file is empty or unreadable, the built-in base applies. The appliance passes `/var/lib/dosbox-kiosk/config/kiosk_base.conf`. |
| `-kiosk-skip-countdown` | Skips the auto-boot countdown and opens the hub directly. The kiosk passes it itself when it returns from a session. |
| `-fastlaunch` | Upstream flag: skips the DOSBox-X splash screen. |

### The data folder
The catalog, media pool, machines, imports and icon cache all live under one data folder:

| Host | Data folder |
|---|---|
| Windows | `%LOCALAPPDATA%\DOSBox-Kiosk` (else `%APPDATA%\DOSBox-Kiosk`) |
| Linux (desktop and appliance) | `/var/lib/dosbox-kiosk` whenever it is writable (on the appliance, the data partition); else `$XDG_DATA_HOME/dosbox-kiosk`; else `~/.local/share/dosbox-kiosk` |

Inside it: `catalog.db`, `config/`, `media_pool/`, `machines/`, `os_installers/`, `ingest_staging/` and `cache/icons/`. `-kiosk-db` moves only the database; the other folders stay here.

If the catalog cannot be opened (locked, read-only, corrupt), the kiosk still starts on an empty in-memory catalog and says so in a toast: *"Library unavailable: … Changes won't be saved."*

Session files go to `%TEMP%` on Windows (`kiosk_session.conf`, `kiosk_dispatch.img`) and on Linux to `$XDG_RUNTIME_DIR` with the process id in the name (`kiosk_session_<pid>.conf`), or to a private `0700` directory `/tmp/dosbox-kiosk-<euid>-<pid>` when that is unset. They are removed when the session ends.

### Quick launch examples

```powershell
# Normal start: countdown, then the default boot action
& ".\bin\x64\Debug SDL2\dosbox-x.exe" -kiosk-mode -fastlaunch

# Straight into the hub, on a separate test catalog
& ".\bin\x64\Debug SDL2\dosbox-x.exe" -kiosk-mode -kiosk-skip-countdown -kiosk-db "C:\temp\kiosk_test.db" -fastlaunch
```

---

## 2. Controls

### Countdown (`STATE_COUNTDOWN_IDLE`)

| Input | Action |
|---|---|
| Any key (except the fullscreen keys), mouse click or wheel, mouse movement of 5 px or more, controller button, or a stick pushed past about a quarter of its travel | Stops the countdown and opens the hub. |
| **Boot Now** / **Open Kiosk Menu** / **Exit Kiosk** buttons | Boot the default action now, open the hub, or quit to the host. |

### Hub (`STATE_SHELL_INTERACTIVE`)

| Keyboard | Controller | Action |
|---|---|---|
| Arrow keys or `W` `A` `S` `D` | D-pad | Move |
| `Enter`, keypad `Enter`, `Space` | `A` | Launch / confirm |
| `Esc`, `Backspace` | `B` | Back |
| `Q` / `Page Up`, `E` / `Page Down`, `Shift+Tab` / `Tab` | `LB` / `RB` | Previous / next tab |
| `C` | `X` | Session Caddy for the selected item or machine |
| `V` / `F2` | `Y` | Toggle view (Media Pool) |
| `F` | `Back` | Toggle favorite (Games, Applications) |
| `M` | `Start` | Context actions (favorite, caddy, set as default boot, remove or delete) |
| `Alt+Enter` or `F11` on its own | | Fullscreen / windowed (also the button in the header) |

The mouse works everywhere. The header has the tabs, **Quick DOS** (boot plain DOSBox-X) and **Exit Kiosk**.

### Live emulation (`STATE_EMULATION_RUNNING`)

| Input | Action |
|---|---|
| `F12+D`, `F11+O`, controller `Guide` | Opens the runtime overlay (pauses the CPU and audio, releases the mouse). These always work; `kiosk_config.overlay_hotkey` adds one more chord. |

### Runtime overlay (`STATE_RUNTIME_OVERLAY`)

| Input | Action |
|---|---|
| `V` / `F2` / controller `Y` | Shelf view / list view |
| `Left` / `Right` / D-pad | Move between disks in the session caddy |
| `Enter` / click a card / controller `A` | Insert the disk into its drive now |
| `Esc` / `F12+D` / `F11+O` / controller `B` or `Guide` | Resume the game |

---

## 3. Seeding a test catalog by hand (optional)

The hub creates machines (**+ New Machine**), finds installed programs (**Scan Software**) and imports games (**Import GOG / Steam**), so you no longer need this to get started. It is still useful for a repeatable test catalog, or to test a state the UI cannot reach.

1. Create the schema by launching once:
   ```powershell
   New-Item -ItemType Directory -Force -Path "C:\temp" | Out-Null
   & ".\bin\x64\Debug SDL2\dosbox-x.exe" -kiosk-mode -kiosk-db "C:\temp\kiosk_test.db" -fastlaunch -exit
   ```
2. Seed machines, media and caddy bindings (replace the paths with real `.img`, `.ima`, `.iso` or `.cue` files):
   ```powershell
   $seedScript = @'
   import sqlite3
   con = sqlite3.connect(r'C:\temp\kiosk_test.db')
   cur = con.cursor()

   # Optional: 10 s countdown, overlay hotkey, default overlay view
   cur.execute("UPDATE kiosk_config SET boot_timeout_sec = 10, overlay_hotkey = 'F12+D', default_caddy_view = 'SKEUOMORPHIC' WHERE id = 1")

   # An Integrated DOS 486DX2 machine
   cur.execute('''INSERT OR REPLACE INTO machines
       (id, display_name, archetype_id, archetype_tier, boot_mode)
       VALUES ('mach-486', '486DX2-66 Sound Blaster 16', 'ARCH_486DX2', 4, 'INTEGRATED_DOS')''')

   # A catalog item (game). host_container_dir is mounted as C:, and guest_executable must exist
   # there (here C:\temp\dosgames\GAME.EXE). With return_on_exit = 1 the kiosk returns to the hub
   # when it exits; a missing executable therefore returns at once.
   cur.execute('''INSERT OR REPLACE INTO catalog_items
       (id, machine_id, item_type, title, launch_mechanism, host_container_dir, guest_working_dir, guest_executable, return_on_exit)
       VALUES ('item-demo', 'mach-486', 'GAME', 'Multi-Disk Demo', 'INTEGRATED_AUTOEXEC', 'C:\\temp\\dosgames', 'C:\\', 'GAME.EXE', 1)''')

   # Floppy and CD-ROM images in the media pool
   cur.execute('''INSERT OR REPLACE INTO media_pool
       (id, file_path, media_type, physical_style, label_title, label_subtitle, is_write_protected)
       VALUES
       ('med-fd1', 'C:\\temp\\disk1.img', 'FLOPPY_35_1440K', 'BEIGE_35', 'Install Disk 1', '3.5" 1.44MB HD', 0),
       ('med-fd2', 'C:\\temp\\disk2.img', 'FLOPPY_35_1440K', 'BLUE_35',  'Install Disk 2', '3.5" 1.44MB HD', 1),
       ('med-cd1', 'C:\\temp\\game.iso',  'CDROM_ISO',       'JEWEL_CD', 'Game Data CD',   'CD-ROM ISO9660', 1)''')

   # Bind the media to the item's session caddy
   cur.execute("DELETE FROM caddy_bindings WHERE catalog_item_id = 'item-demo'")
   cur.execute('''INSERT INTO caddy_bindings (catalog_item_id, media_id, target_drive, slot_order) VALUES
       ('item-demo', 'med-fd1', 'A', 1),
       ('item-demo', 'med-fd2', 'A', 2),
       ('item-demo', 'med-cd1', 'D', 1)''')

   con.commit()
   con.close()
   print(r'Seeded C:\temp\kiosk_test.db successfully.')
   '@
   $seedScript | python -
   ```

---

## 4. Manual test walkthroughs

### Phase 1: catalog and config synthesis
1. **Unavailable catalog:** run `dosbox-x.exe -kiosk-mode -kiosk-db "Z:\nonexistent\bad.db" -fastlaunch`. The kiosk starts, the hub is empty, and a toast says the library is unavailable and changes won't be saved.
2. **Archetypes:** create machines with each built-in archetype (`ARCH_XT_8088`, `ARCH_AT_286`, `ARCH_386DX`, `ARCH_486DX2`, `ARCH_PENTIUM_3DFX`), launch one, and while it runs read `%TEMP%\kiosk_session.conf`: the `[cpu]`, `[dosbox]`, `[sblaster]`, `[voodoo]`, `[ide, secondary]` and `[autoexec]` sections match the archetype.

### Phase 2: countdown, hub and returning from a session
1. **Countdown:** launch without `-kiosk-skip-countdown`. The banner counts down.
   - **Timeout:** touch nothing; at 0 the kiosk boots `default_boot_action` (`DEFAULT_DOSBOX`, `LAST_PLAYED`, `SPECIFIC_MACHINE` or `SPECIFIC_ITEM`).
   - **Cancel:** relaunch and press a key or move the mouse 5 px; the hub opens.
2. **Return to the hub:** in an `INTEGRATED_DOS` session type `EXIT`, or open the overlay and choose **Quit to Kiosk Hub**. The kiosk relaunches straight into the hub, without the countdown.
3. **Guest shutdown traps (`REAL_HDD_BOOT`):** in a booted MS-DOS or Windows 9x guest, shut down (Windows 95/98 **Shut Down** uses APM `INT 15h AX=5307h`; `B:\KIOSKEXT.COM` tries APM, then writes `Shutdown` to the Bochs port `0x8900`). The kiosk returns to the hub instead of stopping at "It is now safe to turn off your computer".
   - A Windows 9x title does not return by itself: when the program closes, Windows stays on its desktop. Use **Start → Shut Down** or the overlay's **Quit to Kiosk Hub** (verified with Windows 95 OSR2, part 24).
   - A DOS title returns when it exits, including one started through a `.BAT` file.

### Phase 3: boot injector (`REAL_HDD_BOOT`)
Use a machine with `boot_mode = 'REAL_HDD_BOOT'` and a bootable FAT12/16/32 hard disk image. Keep a backup copy of the image.

"Mode A" and "Mode B" here are the two **launch kinds**. They are not the import modes of Phase 7.

1. **Launching a catalog item (Mode A) adds a hook:** the kiosk adds a `REM` marker and `IF EXIST B:\KIOSKGO.BAT CALL B:\KIOSKGO.BAT` to `C:\AUTOEXEC.BAT` in the image (before a `WIN` line, if there is one), once; later launches do not add it again. The write goes through the journaled FAT layer, so a power cut mid-write leaves the image as it was ([ADR 0001](adr/0001-single-crash-safe-fat-layer.md)).
2. **Dispatch floppy:** while the session runs, `%TEMP%\kiosk_dispatch.img` is mounted on `B:` with `KIOSKGO.BAT` and `KIOSKEXT.COM`. When the program exits (`return_on_exit = 1`), `KIOSKGO.BAT` runs `KIOSKEXT.COM`, which powers the guest off and returns to the hub. The image is deleted at session end.
3. **Machine-only boot (Mode B):** boot the machine from the **Machines** tab. The guest boots to its own prompt or desktop; `B:` has only `KIOSKEXT.COM` (unless a user floppy is bound to `B:`).

### Phase 4: runtime overlay and disk swaps
1. **Opening:** in a running game (ideally with sound and a captured mouse) press `F12+D`. Audio pauses with no buzz, the mouse is released, and the paused frame stays visible behind a dimmed backdrop.
2. **Shelf view:** 5.25" floppies show as charcoal jackets, 3.5" disks as beige, blue or black shells, CDs as jewel cases (with an `AUDIO` badge when the `.cue` has audio tracks). FAT volume labels and ISO9660 labels appear on the stickers.
3. **List view:** `V`, `F2` or controller `Y` switches between shelf and list.
4. **Floppy swap:** pick another floppy and press `Enter`. The `IN DRIVE A:` badge moves and the footer shows `FDC 0x3F7 DSKCHG 100ms`. Toggle **WP: Writable / WP: LOCKED** and check that `ECHO TEST > A:\TEST.TXT` fails only when locked. **Eject Door** makes `DIR A:` report not ready until a disk is inserted again. During a `REAL_HDD_BOOT` item launch, `B:` shows **SYSTEM DISPATCH - LOCKED**.
5. **CD swap:** insert another `.iso` / `.cue` on `D:` (from the caddy, or **[+] Global Media / USB**). The footer shows `ATAPI Unit Attention 0x06/0x28`, and after resuming `DIR D:` (or Explorer in Win9x) shows the new disc. The **CD Vol** slider changes CD audio volume live.
6. **Footer:** **Send Ctrl+Alt+Del Reboot** warm-reboots the guest; **Quit to Kiosk Hub** ends the session.

### Phase 5: the hub and the New Machine wizard
1. **Navigation:** start with `-kiosk-skip-countdown`. Move through **Games**, **Applications**, **Machines**, **Media Pool**, **+ New Machine** and **Settings** with the keyboard, then with a controller only (D-pad, `A`, `B`, `LB`/`RB`), then with the mouse. Each input moves the selection once; nothing moves twice.
2. **Context actions:** select a game and press `M` (or `Start`). **Toggle Favorite**, **Session Media Caddy**, **Set as Default Boot** and **Remove from Catalog...** all work, and **Cancel [Esc/B]** closes the menu.
3. **Session caddy:** press `C` on a game or machine, bind floppies or CDs to drives, and check the order in which they appear in the runtime overlay.
4. **New Machine wizard:**
   - **Integrated DOS:** choose an archetype, then **Create Machine**. It appears under **Machines**, and **Boot Machine** reaches a DOS prompt.
   - **Real hard disk boot:** choose **Create New Blank HDD Image** with an OS installer, or **Use Existing HDD Image**. **Create & Boot Now** boots the installer media for a blank disk.
     - Add the installer disks to the **Media Pool** first: the wizard lists only pool media, and binds one floppy (A:) and one CD (D:).
     - **Floppy sets (MS-DOS 6.22):** when Setup asks for disk 2 or 3, press `F12+D`, open **[+] Global Media / USB** and **Insert A:** the next disk. At "Remove disks", **Eject Door** on A: before the restart; the machine then boots C: and is marked installed.
     - **Windows 95/98 CDs** boot through their El Torito floppy image (`IMGMOUNT A -bootcd D`). The CD can stay in D: for Setup's last restart: once the disk holds `IO.SYS`, a restart boots C:. During Windows' first boot it asks for the CD before its CD driver is loaded: skip or cancel those prompts, or give the CD's setup folder once Windows can read the CD: `D:\WIN95` for Windows 95, `D:\WIN98` for Windows 98.
     - Run **Scan Disk for Software** after the install; scans are not automatic.
   - **Data safety:** point **Use Existing HDD Image** at an image you care about and create the machine. The image is not truncated, and its geometry is kept.
5. **Default boot:** **Set as Default Boot** on a game, then restart without `-kiosk-skip-countdown`; the countdown boots that game.
6. **Fullscreen:** `Alt+Enter`, `F11`, or the header button switch between fullscreen and a window.
7. **Remove:** **Remove** on a game asks for confirmation and removes only the catalog entry; disk image files are left alone.

### Phase 6: Scan Software
1. On **Machines**, select a real-HDD machine whose image has DOS or Windows programs installed, and press **Scan Software**. The scan runs in the background: the hub stays responsive, and the button is disabled until it finishes.
2. A toast reports how many new titles and icons were found (or, when nothing is new, how many were already in the catalog). New titles appear under **Games** or **Applications**, Windows programs with their icons.
3. Scan again: nothing is added twice.
4. While the scan runs, launching that machine is refused, and a running guest's image is not scanned.
5. Known issue: every DOS program without a signature match is filed under **Games**, including word processors and utilities ([Phase 9 backlog](./Phase9_Hardening_Plan.md#backlog-functional-bugs-found-during-testing-outside-the-hardening-refactor)).

### Phase 7: GOG and Steam import
"Mode A" and "Mode B" here are the two **import targets**. They are not the Phase 3 launch kinds.

1. On **Games** (or **Media Pool**) press **Import GOG / Steam**. The source can be a GOG offline installer (`setup_*.exe`, needs `innoextract`), a Steam DOS/Win9x `.zip`, or an unpacked game folder. **Browse...** opens the kiosk's own file picker, so the hub stays fullscreen.
2. **Mode A: Appliance Container** creates an Integrated DOS machine for the game. **Start Import** runs in the background; when it finishes, the game is under **Games** with its cover icon, and its CDs and floppies are in the media pool and bound to its caddy.
3. **Mode B: Inject into Machine HDD** copies the game into an existing real-HDD machine's image (create one with **+ New Machine** first). Launch the game: it runs from `C:` inside that guest.
4. **Failure leaves nothing behind:** import a damaged archive. No half-imported game, pool file or catalog row remains, and a Mode B target image is unchanged. Exiting the kiosk during a GOG installer import stops `innoextract`, with the same result.
5. Launch an imported game whose title or folder contains unusual characters. The launch either works or is refused with a message; it never runs a mangled command.

### Phase 8: USB media, Safe Eject and exiting
1. **USB media:** plug in a USB stick (or insert a CD) with disk images on it. A toast announces the volume. **Media Pool** lists it under **Removable USB / Optical Drives**, and its images join the pool with a **USB** badge; **Import USB Archive** imports an archive straight from the stick. On Windows the kiosk watches removable and CD-ROM drive letters only: a USB hard disk or SSD that Windows reports as a fixed disk is not detected.
2. **Use from the stick:** bind an image from the stick to a caddy and launch it.
3. **Safe Eject:** in **Media Pool**, press **Safe Eject** for the volume. When the OS confirms, a toast says *"Removable drive '<label>' disconnected."* and its images leave the pool. With a file on the stick open elsewhere, the eject fails and says so.
4. **Unplug without ejecting:** pull the stick during a session; the guest drives that used it are ejected. **Rescan Drives** picks up changes made outside the kiosk.
5. **Exit:** **Exit Kiosk** (header), **Exit Kiosk to Host OS** (**Settings**) or **Exit Kiosk** on the countdown quits to the desktop.

---

## 5. The appliance

The appliance is a Buildroot image for old x86 laptops and PCs: it boots straight into the kiosk, with no desktop. Building and flashing are in [`contrib/kiosk/README.md`](../../contrib/kiosk/README.md). The [`buildroot-runner` skill](../../.agents/skills/buildroot-runner/SKILL.md) drives the build and the QEMU boot test from Windows through WSL.

- **Image:** a GPT disk with a 256 MB EFI partition (GRUB), a read-only SquashFS root with a RAM overlay, and an ext4 data partition (1 GB in the image).
- **Boot:** GRUB → initramfs (mounts the root by its `KIOSK_ROOT` label) → BusyBox init → `kiosk-data-prepare.sh` → the session wrapper → `dosbox-x -kiosk-mode` on KMSDRM.
- **Data partition:** mounted at `/var/lib/dosbox-kiosk`. `e2fsck -p` checks it every boot. On the first boot from a bigger disk it grows to fill the disk. The catalog and everything imported live here, so the root stays read-only.
- **After a power cut:**
  - The next boot replays the data partition's journal and carries on. What was already on disk is kept. Writes still on their way (buffered by the game, DOSBox-X or the system, or held in the drive's own cache) can be lost; how much depends on the program and the storage hardware.
  - If the check finds damage it cannot fix by itself, the appliance runs a full repair (`e2fsck -fy`). The kiosk then says *"Data partition repaired after damage; some files may be lost"*; such files end up in `lost+found`.
  - If the partition still can't be used, the kiosk says *"Data partition unavailable (…); nothing will be saved"* and runs from memory.
- **A damaged library:**
  - The catalog is checked every time the kiosk starts. After each clean start it is copied to `catalog.db.bak`.
  - A damaged catalog is moved aside as `catalog.db.damaged-<time>` and the backup is restored. The kiosk shows *"Library restored from the last backup; recent changes may be lost."*
  - Without a usable backup it starts an empty library and says so; the damaged file is kept for repair by hand.
  - The same applies on the desktop.
- **The `kiosk` user:** DOSBox-X runs as `kiosk` (uid 1000, groups `video`, `audio`, `input`), not root. Safe Eject asks a small root helper to unmount the stick ([ADR 0004](adr/0004-unprivileged-session-with-root-eject-helper.md)). USB sticks are mounted at `/run/media/kiosk/<LABEL>`.
- **Display:** desktop OpenGL through Mesa on KMSDRM, with no X11 ([ADR 0003](adr/0003-appliance-desktop-gl-via-glvnd-egl-kmsdrm.md)). Intel, virtio-gpu, Bochs (QEMU) and firmware framebuffers work; AMD and NVIDIA have no kernel driver in the image yet.
- **Audio:** ALSA, with FluidSynth and the FluidR3 General MIDI soundfont for MIDI.
- **Logs:** `/var/lib/dosbox-kiosk/logs/current`, timestamped and rotated at 4 MB with three old files kept.
- **Boot test:** `contrib/kiosk/buildroot/qemu-boot-test.sh` (or `buildroot.ps1 -Action BootTest`) boots the image in QEMU with UEFI and checks the kernel, the data partition, the `kiosk` user, the session log, OpenGL and the screen.

The appliance has been booted in QEMU only, not yet on real hardware.

---

## 6. Automated verification (developers and QA)

From the repository root:

```powershell
# All 195 Kiosk Google Tests (Windows; three more Linux-only tests run under buildroot-runner -Action Test)
powershell -ExecutionPolicy Bypass -File .agents/skills/dosbox-config-tester/scripts/test-kiosk.ps1 -Tests -TestFilter "Kiosk*"

# One area, e.g. the disk caddy and runtime swap tests
powershell -ExecutionPolicy Bypass -File .agents/skills/dosbox-config-tester/scripts/test-kiosk.ps1 -Tests -TestFilter "KioskDiskCaddyTest*:KioskRuntimeSwapTest*"

# CLI and subsystem smoke test
powershell -ExecutionPolicy Bypass -File .agents/skills/dosbox-config-tester/scripts/test-kiosk.ps1
```
