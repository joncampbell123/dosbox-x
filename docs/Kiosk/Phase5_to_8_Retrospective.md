# DOSBox-X Kiosk Edition: Phases 5–8 Retrospective

> **Written:** December 9, 2026 (Phase 9 step 7, part 21), after the Phase 9 hardening work it draws on
> **Scope:** PRs #4–#7: what each phase shipped, what its review found, and which Phase 9 fixes trace back to it
> **Sources:** the merge commits, the 128 review threads on PRs #4–#7, the [Phase 9 plan](./Phase9_Hardening_Plan.md) and the [implementation plan](./DOSBox-X_Kiosk_Implementation_Plan.md)

---

## 1. Summary

| Phase | PR | Merged | Size | Review threads | Fix commits after review | Kiosk tests at merge |
|---|---|---|---|---|---|---|
| 5: pre-boot shell and Big-Picture UI | #4 | 2026-11-25 (`67640fe78`) | +4,640 / −105, 20 files | 26 | 5 | 49 (40 before it) |
| 6: FAT disk crawler and metadata extractor | #5 | 2026-11-26 (`ddeacfcd5`) | +4,467 / −13, 14 files | 32 | 5 | 60 |
| 7: GOG and Steam ingestion | #6 | 2026-11-26 (`625c0c981`) | +6,016 / −6, 11 files | 19 | 2 | 68 |
| 8: dual-target host layer and removable storage | #7 | 2026-11-27 (`9e8aa16ef`) | +3,054 / −95, 48 files | 51 | 6 | 77 |

Four phases, about 18,000 added lines, landed in three days, one PR per phase. All 128 review threads were resolved before each merge. Each phase worked and passed its tests, but the architectural review that opened Phase 9 found structural problems that no single PR review could see: three FAT stacks writing in place, the data layer calling the UI, threads started ad hoc, untrusted import fields reaching `[autoexec]`, and an appliance image that had never been built. Phase 9 spent 20 PRs on them (#8–#28, not counting #26, a tooling PR).

---

## 2. Phase by phase

### 2.1 Phase 5: pre-boot shell and Big-Picture UI (PR #4)

**Shipped.** The hub (`KioskUI`): Games, Applications, Machines, Media Pool, **+ New Machine** and Settings tabs; carousels with context actions; the auto-boot countdown (`view_watchdog.cpp`); the unified input router (keyboard, mouse, game controllers and raw joysticks to one action set); the New Machine wizard (Integrated DOS or real HDD boot, OS installer media, blank or existing HDD image).

**Review (26 threads, 5 fix commits).** Two themes:
- *Input ownership.* One Enter press dispatched confirm to both a focused hub button and the active tab; one Right press moved both the carousel and ImGui focus; held navigation survived a controller disconnect; hat state was shared across joysticks; several actions (Remove, Set as Default Boot) had no controller path. Fixed by giving each direction a single owner and adding the context-actions modal (M / Start).
- *Wizard data safety.* The wizard could truncate an existing HDD image, overwrite an imported image's geometry with the slider value, store an unchecked CHS override, and report success after an installer binding failed.

**Traced from Phase 9.** The UI read and wrote through the core singletons directly, and `view_carousel.cpp` grew into a god file as Phases 6–8 added to it (1,234 lines after Phase 5, 2,844 after Phase 8): split in step 3d-5, and the views moved onto the core they are given in the 3d-6 UI sweep.

### 2.2 Phase 6: FAT disk crawler and metadata extractor (PR #5)

**Shipped.** Scan Software on a machine's HDD (`ImageCrawler`): a read-only FAT12/16/32 walker with LFN, Win3.1 `.GRP` and Win9x `.LNK` discovery, NE/PE icon extraction to PNG, and the DOS-extender fingerprinter (`SignatureMatcher`). Also in this PR: a persistent `catalog.db` by default, and fullscreen toggling in the hub (Alt+Enter, F11).

**Review (32 threads, 5 fix commits).** Nearly all in `image_crawler.cpp`:
- *FAT parsing that trusted the image:* the logical sector size was not checked before reading into a 512-byte buffer, the active FAT was ignored when FAT32 mirroring was off, a free cluster or a failed FAT read was taken as the end of a directory, and an MBR volume's BPB could claim more sectors than its partition.
- *Failures reported as success:* incomplete reads, unchecked `fclose`, partial catalog writes, a failed root-directory read, icons whose PNG never reached disk.
- *Format details:* Win3.1 group header offsets, relative `.LNK` targets, the Unicode shortcut path.
- *Threading:* the scan ran on the render path.

**Traced from Phase 9.**
- The crawler's `FatReadOnlyVfs` was one of the three FAT stacks replaced by `fat_volume` in step 2 ([ADR 0001](adr/0001-single-crash-safe-fat-layer.md)).
- The scan moved to the job worker in step 3d-3, and its catalog inserts into one transaction in step 5 (part 14).
- Still open: the scan files every unsigned DOS program as a game (Phase 9 backlog).

### 2.3 Phase 7: GOG and Steam ingestion (PR #6)

**Shipped.** Import of GOG offline installers (through `innoextract`), Steam DOS/Win9x `.zip` archives and unpacked folders: metadata from `goggame-*.info`, media normalised into the pool (ISO labels, CUE sheets), bundled `dosbox*.conf` translated to caddy bindings and an archetype, and two deployments. *Mode A* builds an Integrated DOS container; *Mode B* injects the game into a real-HDD machine's image. An in-kiosk file and folder picker replaced the OS dialog, so the hub stays fullscreen.

**Review (19 threads, 2 fix commits).**
- One P1: path traversal through Win32-normalised segments in archive entries.
- *Media handling:* collision-safe pool paths, every BIN track a CUE references, shared BINs kept until all sheets are processed, FAT-visible names in HDD launch paths.
- *Recovery:* deployed files and rows left behind when publication failed.
- *Threading:* the carousel owned the import thread, which had to be joined before the database closed and could die on an exception.

**Traced from Phase 9.** Phase 7 code needed the most Phase 9 work:
- the importer's `FatImageWriter` was the second FAT stack (step 2);
- untrusted fields went unescaped into `[autoexec]` and `KIOSKGO.BAT` (step 1, H4);
- `archive_importer.cpp` was 3,755 lines at the Phase 7 merge (~2,900 once step 2 removed its FAT writer; split in step 3d-4);
- moving it surfaced ten further defects in the GOG JSON, ZIP, ICO, CUE and media-pool code (PR #11);
- `innoextract` ran with no timeout or cancel (step 5's subprocess runner);
- Mode B wrote the catalog and the HDD without an ordering between them (two-phase publication in step 5, part 15).

### 2.4 Phase 8: dual-target host layer and removable storage (PR #7)

**Shipped.** The host layer (`KioskHost`: profiles, data root, paths), the removable-storage bridge (`KioskUsbBridge`: Windows drive polling, Linux mounts, Safe Eject, a media-pool entry per image on a stick), the systemd unit and watchdog, and the Buildroot appliance tree (defconfig, initramfs with an overlay root, udev automount, session wrapper).

**Review (51 threads over six rounds).** The longest of the four, and by far the densest: about 17 threads per 1,000 added lines, against 3–7 for the others.
- *The appliance, reviewed by reading only:* the initramfs could not find its root, the kernel lacked the early-root filesystems, no OpenGL provider was installed so the build stopped at configure, and BusyBox's resolver library was missing.
- *USB bridge races:* a volume removed during its scan, forced rescans lost during a scan, changes keyed on drive letter instead of serial, purges after an indeterminate lookup.
- *Containment:* USB image paths and every CUE `FILE` reference checked against the removable root; AUTOEXEC syntax broken by a USB path.
- *Root shell code:* a systemd unit passed `blkid` output to `eval`.

**Traced from Phase 9.**
- The bridge started a new thread on every 500 ms poll (one worker, step 3d-2), and it showed toasts and ejected drives through UI code (step 3d-1, [ADR 0002](adr/0002-layering-core-services-ui-and-one-job-worker.md)).
- The mount scan read a BIN's label before its volume was in the containment list (part 9, PR #16).
- The appliance had never been built: the defconfig was GLES-only while `--enable-kiosk` needs desktop GL (step 6a, [ADR 0003](adr/0003-appliance-desktop-gl-via-glvnd-egl-kmsdrm.md)), DOSBox-X ran as root, two bootloaders were staged, and the data partition had no fsck (step 6b, [ADR 0004](adr/0004-unprivileged-session-with-root-eject-helper.md)).

---

## 3. Lessons

1. **Line review cannot see across phases.** Every PR was reviewed and fixed until clean, but each new feature brought its own FAT reader, its own thread and its own path to the UI. Those duplications only showed up when the architectural review read Phases 0–8 together. Each phase now needs a short structural check (which layers does it call, does it start threads, does it write user data) as well as the PR review.
2. **What is not run is not verified.** The Phase 8 appliance passed six review rounds and had never been built; its first build stopped at configure. A target counts as supported only once a build and boot test exist for it (`contrib/kiosk/buildroot/qemu-boot-test.sh`, step 6a).
3. **"Failed" was often reported as "done".** Phase 6's review found it again and again, and Phases 7 and 8 again (publication, eject results). The Phase 9 code returns failures explicitly and tests them: red first, then green.
4. **Imported data and USB media are untrusted.** Path traversal, CUE references that climb out of a stick, and unescaped fields in `[autoexec]` were all found late. The rule now is to validate at the boundary (`ConfigSynthesizer`, the containment checks) and fail closed.
5. **Big PRs make long reviews.** Three to six thousand lines per PR, merged the same day, gave reviews in up to six rounds, with most comments on point defects inside a few large files. Phase 9 used one PR per step or sub-step, each with a stated scope and a pre-commit review.
6. **Name things once.** "Mode A / Mode B" means the launch kind in Phase 3 (catalog item vs machine-only boot) and the deployment target in Phase 7 (container vs HDD injection). The [user guide](./Kiosk_User_Guide.md) now spells out both; a glossary would stop the next clash.
