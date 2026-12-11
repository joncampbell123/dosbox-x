# Phase 9 Implementation Plan: Architectural Hardening & Merge Readiness

**Project:** DOSBox-X Kiosk Edition
**Document Status:** Living plan with progress tracking (update the status table as work lands)
**Created:** November 29, 2026 (after PR #8 merged as `38bac82b8`)
**Feature Branches:** `feat/kiosk-phase-9` (part 1, merged via PR #8), `feat/kiosk-phase-9-part2` (step 3c, merged via PR #9), `feat/kiosk-phase-9-part3` (3d-1..3d-3, merged via PR #10), `feat/kiosk-phase-9-part4` (3d-4, 3d-5, merged via PR #11), `feat/kiosk-phase-9-part5` (3d-6 first stage, merged via PR #12), `feat/kiosk-phase-9-part6` (3d-6 ownership, merged via PR #13), `feat/kiosk-phase-9-part7` (3d-6 ingest isolation, merged via PR #14), `feat/kiosk-phase-9-part8` (3d-6 UI sweep, merged via PR #15), `feat/kiosk-phase-9-part9` (USB mount-scan CUE containment, merged via PR #16), `feat/kiosk-phase-9-part10` (KioskManager takes a context, merged via PR #17), `feat/kiosk-phase-9-part11` (subprocess runner, merged via PR #18), `feat/kiosk-phase-9-part12` (schema versions, busy timeout, visible DB fallback, merged via PR #19), `feat/kiosk-phase-9-part13` (one data root, UTF-8 host paths, merged via PR #20), `feat/kiosk-phase-9-part14` (DB transactions, merged via PR #21), `feat/kiosk-phase-9-part15` (Mode B two-phase publication, merged via PR #22), `feat/kiosk-phase-9-part16` (step 4 runtime gates, merged via PR #23), `feat/kiosk-phase-9-part17` (media manager move, merged via PR #24), `feat/kiosk-phase-9-part18` (step 6a, merged via PR #25), `feat/kiosk-phase-9-part19` (step 6b, merged via PR #27), `feat/kiosk-phase-9-part20` (step 7: tooling fixes and AGENTS.md landmarks, merged via PR #28), `feat/kiosk-phase-9-part21` (step 7: Phase 5–8 retrospective, ADRs, user guide, merged via PR #29), `feat/kiosk-phase-9-part22` (§9.4 upstream regression, merged via PR #30), `feat/kiosk-phase-9-part23` (§9.3 power-loss resilience, merged via PR #31), `feat/kiosk-phase-9-part24` (§9.1/§9.2 end-to-end validation, merged via PR #32), `fix/kiosk-scan-classification` (Backlog: software scan classification, in progress)
**Reference Documents:**
- [`DOSBox-X_Kiosk_Implementation_Plan.md` – Phase 9](./DOSBox-X_Kiosk_Implementation_Plan.md#phase-9-end-to-end-verification-hardening--merge-readiness)
- [`kiosk_technical_review.md`](./kiosk_technical_review.md) (Phases 1–3 review)
- [`DOSBox-X Kiosk Launcher Design.md`](./DOSBox-X%20Kiosk%20Launcher%20Design.md)

---

## 1. Why this plan exists

An architectural review of Phases 0–8 found that the product decisions were sound. The implementation, however, had drifted:
- a C++ exception was thrown through dynamic-core JIT frames;
- three independent FAT stacks wrote in place to user disk images;
- the data layer called into the UI, and modules depended on each other in cycles;
- the lifecycle state machine was not enforced;
- untrusted import fields went unescaped into the DOSBox-X `[autoexec]`;
- some upstream behaviour changed for non-kiosk builds;
- the appliance target could not be built.

Phase 8 needed six PR review rounds, a sign that point fixes were patching structural problems.

This plan fixes the structure first. The end-to-end validation items (9.1–9.5 in the implementation plan) come after it.

## 2. Progress tracker

| Step | Scope | Status | Commits / PR |
|---|---|---|---|
| **1** | Safety fixes: JIT-safe guest shutdown (C1), autoexec escaping (H4), relaunch after `Config` teardown (M3) | ✅ Done | `e8b13df80`, `30712b5b9` (PR #8) |
| **1+** | Z:\ host-program lock (`Z:\SYSTEM\KIOSKLCK.COM`), `KIOSKGO.BAT` field validation | ✅ Done, **verified live** | `30712b5b9`, `14d9f1051` (PR #8) |
| **2** | One crash-safe FAT layer (`src/kiosk/fs/fat_volume.*`) replacing 3 FAT stacks (C2); per-image locks; guest-session HDD pin | ✅ Done | `316e3ac22`, `3d925d09a`, `e0177999f`, `14d9f1051`, `939ed52e1` (PR #8) |
| **3a** | Data layer no longer calls the UI or USB bridge (change-generation counter) | ✅ Done | `839e8b91c` (PR #8) |
| **3b** | Lifecycle enforced through one transition table; public `SetState()` removed | ✅ Done | `375cd798b` (PR #8) |
| **3c** | Pure `ConfigSynthesizer` / `BootInjector` (inputs passed in); enums for `boot_mode` / `launch_mechanism` | ✅ Done, **verified live** | PR #9 (`793b514b9`) |
| **3d** | Service layer + single job worker; remove core→UI dependencies; split god files | ✅ Done: core→UI removed (3d-1), one USB scan worker (3d-2), job worker for imports/scans (3d-3), `archive_importer.cpp` split (3d-4), `view_carousel.cpp` split (3d-5), `KioskContext` as a non-owning view (3d-6), `KioskCore` owns the core subsystems (3d-6 ownership), ingest takes its database and USB bridge explicitly (3d-6 ingest isolation), the views use the UI's core (3d-6 UI sweep), the USB mount scan applies CUE containment, `KioskManager` takes a context; both deferred items done in step 5 (scan transaction, part 14; import cancel at shutdown, subprocess runner) | PR #10 (`fcce75432`), PR #11 (`957651009`), PR #12 (`2f81da29b`), PR #13 (`fa60709ea`), PR #14 (`e97cea83f`), PR #15 (`b7fab5ea0`), PR #16 (`a764f4cb7`), PR #17 (`5859d3ed8`) |
| **4** | Upstream footprint: runtime-gate behaviour changes, move media manager out of `drives.cpp`/`ide.cpp` | ✅ Done: kiosk behaviour in upstream files gated on `-kiosk-mode`, unguarded edits gated, whitespace hunks stripped (part 16, PR #23 `a1d231c11`); media manager moved to `src/kiosk/emu_bridge/`, ejected floppies shelved, overlay opened only between CPU slices (part 17, PR #24 `6fb03bed7`) | PR #23, PR #24 |
| **5** | Platform & DB: single data root, schema versioning, `busy_timeout`, subprocess runner | ✅ Done: subprocess runner (timeout, cancel, no inherited handles; PR #18 `f0480dd3e`), schema versions + `busy_timeout` + a visible `:memory:` fallback (PR #19 `375c185ee`), one data root and UTF-8 host paths (PR #20 `88be524f5`), DB transactions (scan, import publication, play count; PR #21 `4228f6595`), Mode B two-phase publication and streamed injection (PR #22 `c9aea1455`) | PR #18–#22 |
| **6** | Appliance: desktop GL, QEMU boot (6a); privilege drop, single bootloader, data fsck/grow (6b) | ✅ Done: desktop GL through libglvnd + EGL on KMSDRM, the image builds and passes the QEMU/UEFI boot test (part 18, PR #25 `b574b521e`); DOSBox-X runs as an unprivileged `kiosk` user with a root eject helper, GRUB only, the data partition checked every boot and grown to fill the disk, size-capped log (part 19, PR #27 `1bf91a7bd`) | PR #25, PR #27 |
| **7** | Docs: AGENTS.md landmarks, Phase 5–8 retrospectives, ADRs, user guide | ✅ Done: tooling fixes and AGENTS.md landmarks (part 20, PR #28 `293156c8a`); [Phase 5–8 retrospective](./Phase5_to_8_Retrospective.md), [ADRs](./adr/README.md) for steps 2, 3, 6a and 6b, and the [user guide](./Kiosk_User_Guide.md) renamed and extended through Phase 8 and the appliance (part 21, PR #29 `d7691bb2c`) | PR #28, PR #29 |
| **9.4** | Upstream regression: non-kiosk builds and a kiosk build without `-kiosk-mode` behave as upstream | ✅ Done: footprint check in the pre-commit hook, baseline-vs-HEAD harness, upstream CI on the fork, and the regressions they found (part 22, PR #30 `414de205b`, [below](#94-upstream-regression-part-22)) | PR #30 |
| **9.3** | Power loss: repeated power cuts on one appliance disk; the catalog and data partition recover | ✅ Done: catalog check and backup restore, data-partition repair and notices, QEMU power-cut test (part 23, PR #31 `724d7d623`, [below](#93-power-loss-resilience-part-23)) | PR #31 |
| **9.1, 9.2** | End-to-end validation: first-run appliance (MS-DOS 6.22 install, GOG import, scan) and populated system (DOS and Win9x titles, return, clean machine boots) | ✅ Done: run on the desktop build with real media, ten defects fixed, QEMU first-run test (part 24, PR #32 `8c243feed`, [below](#91-and-92-end-to-end-validation-part-24)) | PR #32 (`8c243feed`) |
| **9.5** | Appliance items (see implementation plan) | ⬜ Next | — |

Test-suite size: 77 kiosk tests on `master` before Phase 9 → **108** after PR #8 → **110** after step 3c → **113** after 3d-1 → **114** after 3d-2 → **119** after 3d-3 → **122** after the PR #10 review fixes (3d-4/3d-5 are pure moves) → **131** after the PR #11 import-hardening fixes → **132** after 3d-6 → **137** after 3d-6 ownership → **140** after 3d-6 ingest isolation → **141** after the 3d-6 UI sweep → **143** after the USB mount-scan fix → **145** after its second review round → **146** after `KioskManager` takes a context → **153** after the subprocess runner → **159** after schema versions and the busy timeout → **160** after its toast fix → **164** after one data root and UTF-8 host paths → **172** after DB transactions → **175** after its review → **185** after Mode B two-phase publication and streamed injection → **188** after its review → **191** after the step 4 runtime gates → **195** after the media manager move → **198** on Linux after part 19 (three Linux-only eject tests; Windows stays at 195) → **196** (Windows) / **199** (Linux) after the §9.4 Z: gate → **224** / **228** after the §9.3 catalog recovery and data-partition notices (and its PR review) → **228** / **232** after its fourth review round → **233** / **236** after its fifth → **238** / **241** after its sixth → **247** / **250** after the §9.1/§9.2 validation fixes (part 24) → **250** / **253** after its PR #32 review → **251** / **254** after the second round (`--gtest_filter=Kiosk*`). Upstream's own 54 tests run beside them in every `-tests` build.

## 3. What part 1 delivered (PR #8, merged `38bac82b8`)

- **Guest shutdown:**
  - Port `0x8900` and the F12+D "Quit" post a deferred request (`Kiosk_PostGuestShutdown`, `src/kiosk/kiosk_types.h`).
  - `normal_loop()` (`src/dosbox.cpp`) raises it outside the CPU decoder.
  - In kiosk builds `main()` is split into `main()` plus `DOSBOX_MainBody()`, so the POSIX `execv()` relaunch runs after the `Config` destructor.
- **Untrusted import fields:**
  - `ConfigSynthesizer` validates every host path, the CHS override, and the working dir, executable and arguments.
  - Launches use an absolute guest path on drives A–E. A rejected launch exits back to the kiosk.
  - `KIOSKGO.BAT` applies the same validators.
- **Z:\ lock:**
  - `PROGRAMS_Handler` (`src/misc/programs.cpp`) refuses MOUNT, IMGMOUNT, IMGMAKE, VHDMAKE, BOOT, CONFIG, CFGTOOL, START, SERIAL, PARALLEL, ETHNET, IPXNET and LOADROM once `KIOSKLCK.COM` has run.
  - The program name and directory come from one constant pair (`Kiosk_HostProgramLockCommand()`).
- **FAT layer (`src/kiosk/fs/fat_volume.{h,cpp}`):**
  - One partition-selection rule; FAT12/16/32 read and write with LFN; FAT32 mirroring and FSInfo.
  - New data goes only into clusters that were free at mount. Metadata is committed through an fsync'd undo journal, `<canonical image>.kiosk-journal`, format **v4**:
    - it stores the image size, an anchor-sector CRC, and the original and new bytes of each sector;
    - recovery restores torn sectors and quarantines journals that belong to other images (`.bad`);
    - I/O errors keep the journal;
    - the commit point is a durable header invalidation.
  - Per-image shared/exclusive locks.
  - Launches roll back pending journals and pin the HDD for the session (`PinForGuestSession`), so imports cannot write under a mounted guest.
  - Consumers: the boot injector (AUTOEXEC hook), Mode B import (all-or-nothing) and the crawler (`FatReadOnlyVfs` facade).
- **Layering:**
  - `KioskDatabase` exposes `GetChangeGeneration()` / `GetConfigGeneration()`; the UI and the watchdog poll them.
  - `KioskManager::IsLegalTransition()` and `TryTransition()` gate every state change.

## 4. Remaining work (part 2 onwards)

### Step 3c: pure synthesis (done)
- **Synthesizer inputs:** `ConfigSynthesizer::SynthesizeConfig/SynthesizeAutoexec` take an `AutoexecInputs` struct (`src/kiosk/machine/config_synthesizer.h`):
  - `dispatch_image_path` and `boot_installer_media` (previously loose parameters);
  - `escaped_usb_media_ids`: removable-USB media whose file is no longer inside an active USB mount; their caddy bindings are dropped;
  - `usb_containment_checked`: fails closed. A default-constructed struct drops every caddy binding that references pool media, so a new caller cannot skip the USB check by accident;
  - `auto_mount_usb_docs` and `usb_documents_dir` for the INTEGRATED_DOS E: mount.

  `KioskManager::BuildAutoexecInputs(caddy)` gathers them from the DB, the kiosk config and the USB bridge. `config_synthesizer.cpp` no longer includes `kiosk_db.h`, `kiosk_main.h` or `usb_bridge.h`. It still reads the optional base-conf file and asks `ArchetypeManager` for the archetype layer.
- **Session files:** `KioskHost::GetSessionRuntimeDir()`, `GetSessionDispatchImagePath()` and `GetSessionConfPath()` replace `BootInjector::GetDefaultDispatchImagePath()` and `KioskManager::GetDefaultSessionConfPath()`. Windows paths are unchanged. On POSIX without `$XDG_RUNTIME_DIR`, the session conf moves from the predictable `/tmp/kiosk_session.conf` into the private 0700 `/tmp/dosbox-kiosk-<euid>-<pid>` directory. That directory is now checked with `lstat` (it must be ours, with no group/other access), and `RemoveSessionRuntimeDirIfEmpty()` removes it at session teardown.
- **Enums:** `MachineRecord::boot_mode` is a `BootMode` and `CatalogItemRecord::launch_mechanism` a `LaunchMechanism` (also `ImageCrawler::CrawlResult`). `KioskDatabase` converts at the column boundary (`BootModeToString/FromString`, `LaunchMechanismToString/FromString` in `kiosk_types.h`). The TEXT columns and their CHECK constraints are unchanged. An out-of-range enum value maps to `""`, so the CHECK constraint rejects it rather than coercing it.
- **Behaviour change:** `KIOSKGO.BAT` used to fall back to `WIN.COM` when an item had an unknown or empty mechanism string and the machine's `os_id` started with `WIN`. The CHECK constraint makes that unreachable for DB records, so the item's mechanism alone now decides (`IsWindowsLaunchMechanism`).
- **Tests:** the synthesizer tests build `AutoexecInputs` directly. `AutoexecInputsDriveUsbMountsWithoutGlobalState` covers escaped USB bindings, the DOCUMENTS flag and path validation, the dispatch floppy and the installer boot. `SessionFilesShareOneRuntimeDirectory` covers the session paths.

### Step 3d: service layer and threading

**3d-1 (done): the core no longer depends on the UI.**
- `src/kiosk/kiosk_frontend.h` defines the port: `KioskFrontend` (headless init, shutdown, display check, catalog-changed, pre-boot loop begin/end, input-device hotplug, overlay entry) and `KioskNotices`, a thread-safe bounded toast queue that `KioskUI::NewFrame()` drains.
- `sdlmain` installs `KioskUI::GetFrontend()` with `KioskManager::SetFrontend()` (core singleton first, so static teardown destroys the UI before the DB). Without a frontend the manager runs headless. `~KioskManager` detaches the frontend before its `Shutdown()`.
- `kiosk_main.cpp` and `usb_bridge.cpp` include no `ui/` headers. The bridge posts toasts to `KioskNotices` (`KioskUI::ShowToast` is not thread-safe) and ejects drives backed by a removed volume through `DriveManager` directly. The runtime overlay refreshes its drive list, and explains the eject, when the bridge's change revision moves.
- Media inspection moved from `ui/view_disk_caddy.cpp` to core `src/kiosk/ingest/media_inspector.{h,cpp}` (`MediaInspector`).
- `.githooks/pre-commit.ps1` rejects `ui/` includes in core files.

**3d-2 (done): one persistent USB scan worker.** `KioskUsbBridge` used to join and start a new `std::thread` on every 500 ms poll. One worker now starts on first dispatch and waits on a condition variable; `Shutdown()` joins it. A routine poll during a pass is dropped and a forced rescan is queued, as before. Thread-start failures and exceptions in a pass are logged instead of crashing the hub. Verified live: the relaunched hub held a constant thread count while polling.

**3d-3 (done): one background job worker; imports and scans leave the UI.**
- `src/kiosk/services/job_worker.{h,cpp}`: `KioskJobWorker`, one lazily started thread running jobs in submission order. `Shutdown()` (from `KioskManager::Shutdown()`, before the DB closes) finishes MUST_FINISH jobs (imports) and drops queued DROPPABLE ones (scans); its static destructor only joins the running job.
- `src/kiosk/services/library_service.{h,cpp}`: `KioskLibraryService` runs archive imports and machine software scans on the worker (one of each at a time). The carousel starts them and `KioskUI::NewFrame()` picks up results once per frame, so the UI thread never blocks on `ImageCrawler::ScanAndCatalogMachine` and `ViewCarousel` owns no threads.
- A scan's shared lock does not exclude the guest pin, so the scan job refuses a guest-pinned image (`KioskFileSectorDevice::IsPinnedForGuestSession`) and `SynthesizeAndPrepareLaunch` refuses any launch onto an image an in-flight scan targets (`KioskLibraryService::IsScanTargetingImage`, matched by image identity, so two machines sharing one HDD are covered). A catalog item's play count is incremented only once its launch has succeeded.

**3d-4 (done): `archive_importer.cpp` split along its stages.** The ~2.9k-line file now keeps only the pipeline (`ImportArchive`, data root, slug, container machine, ~660 lines). The rest moved to `src/kiosk/ingest/archive/`:
- `import_util.{h,cpp}`: string, path and file helpers, moved from an anonymous namespace into `namespace kiosk_import` (default arguments now live in the header);
- `json_fields.{h,cpp}` (goggame-*.info fields) and `process_runner.{h,cpp}` (`RunProcessCaptured`, innoextract);
- `zip_reader.cpp`, `source_unpack.cpp` (format detection, innoextract discovery, GOG unpack), `metadata_harvest.cpp`, `ico_to_png.cpp`, `media_normalizer.cpp` (ISO labels, CUE sheets, media pool) and `hdd_inject.cpp` (Mode B).

Pure move: the function bodies are unchanged and `archive_importer.h` is untouched. The process-runner and data-root fixes remain in step 5.

**3d-5 (done): `view_carousel.cpp` split along its seams.** `view_carousel.cpp` keeps the singleton, search filter, modal reset and `HandleAction` (~200 lines). The rest moved to `src/kiosk/ui/carousel/`:
- `carousel_jobs.cpp`: `PollBackgroundJobs` and the scan button/toast;
- `carousel_data.cpp`: the pure data helpers (filter/sort, drive compatibility, slot order, add-to-pool). The query cache itself lives in `KioskUI` (`GetCached*`);
- `carousel_grid.cpp`: procedural box art and machine cases, the catalog carousel and the Games/Applications/Machines tabs;
- `carousel_modals.cpp`: context actions, session caddy, delete confirmation and archive import;
- `carousel_media_tab.cpp`: the Media Pool tab with its edit-media, group and rename-group modals;
- `carousel_file_picker.cpp`: the in-kiosk file picker. `carousel_internal.h` shares `ToLowerCopy`.

Pure move; `view_carousel.h` is unchanged. Verified live in an isolated data root: a ZIP import, a machine software scan and the file picker all work from the carousel.

**PR #11 review: import hardening.** CodeRabbit found ten long-standing defects in the code 3d-4 moved. They are fixed in a separate commit, with 9 regression tests (`KioskImportHardeningTest.*`, `ImportFailureAfterMediaStageRemovesPoolFilesAndRows`):
- **GOG metadata:** fields are read from the root JSON object only, and `playTasks` is parsed string-aware (`]` / `}` inside arguments no longer truncate it).
- **ZIP:**
  - the central directory is capped at 64 MiB before allocation;
  - wrapper stripping compares path components exactly, so `Pack/` and `pack/` are no longer merged on POSIX;
  - a directory entry that cannot be created is an error.
- **ICO:** an embedded PNG layer is used only when it would decode (`ArchiveImporter::IsCompletePngStream`):
  - chunk CRCs, IHDR parameters and PLTE rules are checked;
  - the IDAT stream is inflated in 64 KiB pieces to exactly the size the IHDR implies (Adam7-aware, capped at 4 MiB), with a valid filter byte on every scanline;
  - bytes after IEND are dropped;
  - frames are validated once per offset, at most 16 per ICO, so a crafted directory cannot multiply the work.

  Otherwise the next-best layer wins.
- **CUE:** both passes parse `FILE` through one parser, so unquoted operands resolve. The primary-track pre-scan matches the `BINARY` type token, not the whole line.
- **media_pool:**
  - name-suffix exhaustion fails instead of overwriting existing pool media;
  - a CUE stem counts as taken when its extra tracks or audio dir exist;
  - everything a failed import wrote into `media_pool` (files and catalog rows) is removed, including failures after the media stage (`MediaPoolGuard` in `ImportArchive`).

**3d-6 (done, first stage): `KioskContext` as a non-owning view.** Target layering is `host → db → services → ui`.
- `src/kiosk/kiosk_context.h`: a struct of references to the database, library service, job worker, boot injector and USB bridge, listed in construction order. `KioskManager::GetContext()` returns it. It is `KioskManager`'s first member, and `MakeCoreContext()` builds the singletons one statement at a time in the order the constructor used to, so static teardown order is unchanged.
- `KioskLibraryService` takes `KioskDatabase&` in its constructor. The job worker is still reached through `GetInstance()`: it must be constructed after the library so teardown joins it first, and taking it as a constructor argument would build it first.
- `KioskFrontend::InitializeHeadless(const KioskContext&)`; `KioskUI` keeps the context (`GetCoreContext()`), and `kiosk_ui.cpp` loads the catalog cache and saves settings through it. Binding a different context invalidates the catalog cache.
- `KioskManager`'s member functions use `m_ctx`; `MakeCoreContext()` is the only caller of those five `GetInstance()` accessors left in `kiosk_main.cpp`.
- The pre-commit hook rejects `kiosk_main.h` includes from core code outside `kiosk_main.*` and `ui/`. PR #12 review hardened it: it tokenises the whole staged file (line splices first, then comments, string, raw-string and character literals, digit separators, the `%:` digraph) so a comment or continuation cannot hide an include. Macro-named includes and `#include_next` are out of its scope.

The second stage below replaces `MakeCoreContext()` and the construction-order argument above.

**3d-6 (done, ownership): `KioskCore` owns the core subsystems.**
- `src/kiosk/kiosk_core.h/.cpp`: `KioskCore` holds the database, job worker, library service, boot injector and USB bridge by value and hands them out as `Context()`. `~KioskCore()` stops the USB scan thread and joins the job worker before any member is destroyed, so a running job never outlives the core's own library service and database, whatever order things were first used in. A private core does not own the process-wide database that its ingest jobs write to (see the limits below). `KioskManager::Shutdown()` is still the normal exit path; the destructor is the backstop for static teardown.
- `KioskCore::Get()` is the process-wide core (a function-local static). The five `GetInstance()` accessors are defined in `kiosk_core.cpp` and forward to it, so unconverted callers are unchanged. No member constructor may call a `GetInstance()` (that would re-enter `Get()`'s static initialisation).
- Injection: `KioskLibraryService(KioskDatabase&, KioskJobWorker&)` queues imports and scans on the worker it is given (the worker can now be built first, since the core joins it explicitly); `KioskUsbBridge(KioskDatabase&)` records media in the database it is given.
- `KioskManager`'s first member is a reference to `KioskCore::Get().Context()`; `MakeCoreContext()` is gone, and there is one context per process.
- Tests can build a private `KioskCore` and open its database on `:memory:`. Not yet isolated on a private core (listed in `kiosk_core.h`): ingest (`ArchiveImporter`, `ImageCrawler`, `SignatureMatcher`) uses the process-wide database, the USB bridge posts toasts to `KioskNotices` and ejects guest drives through `DriveManager`, and it inspects CUE sheets through `MediaInspector::InspectMediaFile()`, which checks the process-wide bridge's active volumes before reading the referenced BIN's volume label.
- Tests: `KioskCoreTest` checks that `GetInstance()` and `KioskManager` reach the process-wide core, that a private core has its own subsystems and database, that its library queues on its own worker, that its USB bridge records media in its own database, and that teardown lets the running job finish and drops the queue. The last is a smoke test; that the library is alive while the job reads it is only provable under a sanitizer.
- Live: hub catalog, Scan Software, imports of a Steam zip and a GOG installer, a Default DOSBox-X boot, and Exit Kiosk all work through the core. Both imports finished before the exit request was handled, so the mid-job exit ordering is covered by the unit test only.

**3d-6 (done, ingest isolation): import, scan and USB media use the core they run on.**
- `ArchiveImporter::ImportArchive` / `GetOrCreateContainerMachine`, `ImageCrawler::ScanAndCatalogMachine` / `ScanMountedVfs` / `ScanDiskImage` and `SignatureMatcher::MatchSignature` take a required `KioskDatabase&` first parameter; none of `archive_importer.cpp`, `image_crawler.cpp` or `signature_matcher.cpp` calls `KioskDatabase::GetInstance()` any more. There are no defaults or compatibility overloads, so the compiler found every caller. The call chain was three deep (library service → `ScanAndCatalogMachine` → `ScanMountedVfs` → `MatchSignature`), not four.
- `MediaInspector::InspectMediaFile` takes the `const KioskUsbBridge&` whose active volumes decide whether a CUE sheet's BIN label is read. The bridge passes `*this` (it scans a volume outside its lock, so this cannot deadlock). Known gap, predating Phase 9 and not fixed here: the bridge scans a new volume before marking it active, so its own mount scan still reads the label of a BIN outside the volume; the check covers inspections after mount (UI, rescans of new files). (Fixed in part 9; see the 3d-6 follow-up below.)
- `KioskLibraryService` passes its own database to its jobs. UI callers (the change-archetype modal, the media tab, the runtime overlay) and existing tests pass the process-wide instances; the UI sweep below moves the views to the context.
- Tests: `KioskCoreTest` checks that a private core's import of a real zip writes the catalog item and container machine only to its own database, that a scan of a machine known only to the private catalog succeeds and records items there, that signatures come from the database passed in, and that CUE inspection uses the volumes of the bridge passed in. These replace the earlier missing-zip test, which proved only that the job ran on the private worker.
- Live: Scan Software (`discovered=2, duplicates=2`) and a Steam-zip import, then Exit Kiosk, all clean.
- Still not isolated on a private core: the USB bridge's toasts (`KioskNotices`) and guest drive ejects (`DriveManager`), the UI views, filesystem defaults (the data root when `IngestOptions` leaves it empty, the scan icon cache) and the FAT layer's guest-pin and image-lock registries. `ConfigSynthesizer` and `ArchetypeManager` hold no catalog state and stay singletons.

**3d-6 (done, UI sweep): the views use the core the UI was given.**
- `KioskUI::Core()` (`GetInstance().GetCoreContext()`) replaces the 60 `KioskDatabase` / `KioskUsbBridge` / `KioskLibraryService::GetInstance()` calls in the carousel (`view_carousel.cpp`, `carousel/*.cpp`), wizard, watchdog and runtime overlay; no file under `src/kiosk/ui/` calls those accessors any more. In the running app this is the same core as before: `KioskUI` is initialized with `KioskManager`'s context.
- `kiosk_ui.h` includes `kiosk_context.h` (forward declarations only) so the views can use the context's members.
- Test: `KioskCoreTest.ViewsUseTheCoreTheUiWasGiven` initializes the UI with a private core and checks that the carousel's media-pool add and the wizard's `CommitMachine` write only to that core's database, then points the UI back at the process-wide context.
- Live: games carousel, media pool (edit and save a disk), Scan Software (`discovered=2, duplicates=2`), the New Machine wizard, then Exit Kiosk, all clean.
- Switching the UI to another core drops the catalog cache, settings draft and watchdog preview outright. Their staleness checks compare generation sums, which can coincide across two databases. It also closes the carousel's modals and resets the wizard draft, so no id from the old database (delete target, caddy binding, OS, installer media) is applied to the new one (PR #15 review).
- Still process-wide behind the views: `KioskManager` (config, launches, default boot context), which uses `KioskCore::Get()`. What it owns stays on its core: config writes (Settings, "Set as Default Boot") go through `KioskUI::SaveConfig()`, which refuses when the UI is on another core instead of writing where the manager never reads; the watchdog preview and the runtime overlay's launch names read the manager's database, matching what it boots. The runtime overlay's drive swaps use the process-wide `DriveManager`. The fix is for `KioskManager` to take a context (later step). (Done in part 10; see below.)

**3d-6 follow-up (done): the USB mount scan applies CUE containment.** This closes the known gap noted under ingest isolation.
- `KioskUsbBridge::OnVolumeMounted()` lists the volume in `m_scanning_mounts` (under `m_mutex`, by an RAII guard that removes it on every exit) from before `ScanVolumeRecursive()` until the function returns, after the volume is published, so there is no moment it is in neither list. The volume is still published only after the scan, so the `already_tracked` and removal-generation handling is unchanged.
- `MediaInspector::InspectMediaFile` asks `IsOnRemovableMountForInspection()` / `IsPathContainedInRemovableMountForInspection()`, which check the active volumes plus the ones being scanned. The rule is the same as after mount: a CUE sheet on such a volume has its BIN's label read only when the sheet and every file it references resolve inside one (no CUE-in-CUE).
- `IsPathContainedInActiveRemovableMount()` (the launch guard in `KioskManager`) stays active-only: a volume still being scanned has no catalog records to launch. Both checks share one implementation, `IsPathContainedInMounts(path, roots)`, which now resolves each root on Windows too (`GetFinalPathNameByHandleW`, as `realpath` already did on POSIX), so a root under a short 8.3 name, a junction or a SUBST drive compares in the same form as the file; an unresolvable root is used as given. A refused label read is logged.
- Tests: `PrivateCoreCueInspectionUsesItsOwnBridgeVolumes` now checks the record the mount scan inserts. It has no label (`"OUTSIDE_CD"` before the fix, which failed the test on the old code), and after removal the sheet is local media again, so no scanning entry is left behind. `UsbMountScanReadsTheLabelOfABinOnTheVolume` checks that a sheet and BIN both on the volume still get the label at mount.
- A relative CUE `FILE` name can mean two files: DOSBox-X's loader tries it against the working directory first, and the label reader opens it beside the sheet. The containment check now requires every file it can mean to stay inside a root; it used to check only the working-directory reading when that file existed (PR #16 review). `UsbCueContainmentChecksEveryFileTheNameCanMean` puts a decoy on the volume for the working-directory reading while the sheet-relative reading climbs out, and checks both the label and the launch guard.
- Second review round (PR #16):
  - `ExtractCueReferencedFiles` also reads the name the way DOSBox-X's loader does (`LoadCueSheet` / `GetCueString`): lines split on `\n` only (a trailing `\r` kept, as on POSIX), each cut at its first NUL, `FILE` as the first token, then the next token, quoted or not, with an unclosed quote re-read up to the next quote (a name read to the end of a CRLF line is checked with and without its `\r`). It keeps the first quoted string after a `FILE` word, read the way the label reader reads lines, so every name either reader can open is checked. The sheet is refused when a line is 512 bytes or longer (the loader rejects it too), when a quoted segment would overflow the loader's 256-byte buffer, or when the sheet is over 1 MiB. `UsbCueContainmentChecksUnquotedFileNames` covers an unquoted name that climbs out of the volume (passed the launch guard before), unclosed quotes, a NUL that hid a `FILE` line (passed before), and an unquoted name on the volume.
  - The containment check no longer recurses into referenced files. `ResolveFileInMounts()` resolves a file (links followed) and checks it is a regular file inside a root; a referenced file is refused when its name or the file it resolves to is a `.cue`. Before, a `loop.bin` link back to `loop.cue` recursed until the stack ran out, and the mount scan would hit that on insertion.
  - Links to sheets: the sheet's references are checked when either the name or its target ends in `.cue` (the loader parses whatever a `.cue` name leads to), and relative names are checked beside the name as given, where the loader and label reader look, as well as beside the target (new `names_relative_to` parameter of `ExtractCueReferencedFiles`).
  - `UsbCueContainmentRefusesALinkBackToTheSheet` covers the loop, a `.cue` name linked to a `.txt` sheet, and a linked sheet in another folder. It needs symbolic links; this Windows account cannot create them (admin or Developer Mode), so it skips here.
- Live: Windows has no flag for a simulated USB root (the bridge watches removable and CD-ROM drive letters), so the unit tests cover the mount path. A regression run added a local CUE through Inspect & Add, which still reads its label (`LIVE_CUE_CD`), then exited cleanly.

**3d-6 follow-up (done): `KioskManager` takes a context; the UI serves the manager it is attached to.**
- `KioskManager` has a public `explicit KioskManager(const KioskContext&)`. `GetInstance()` is `static KioskManager instance(KioskCore::Get().Context())`: the argument constructs the core first, so it is still destroyed after the manager. Only the process-wide manager may call `Initialize()` and run sessions (systemd notifications, live USB polling, the session runtime directory and files, the guest-session HDD pin, DOSBox-X globals and `RelaunchIntoInteractiveShell()` are process-wide); a second manager serves config and default boot resolution on its own core, which is what tests use. It stays DISABLED, so it refuses launch requests: every `RequestLaunch*` needs a state only `Initialize()` reaches, so launches go through the initialized process-wide manager (PR #17 review). Each manager tracks whether it holds the guest-session pin (`m_holds_guest_pin`, set when `SynthesizeAndPrepareLaunch` pins, cleared by its failure guard and the next launch), and `Shutdown()` releases only a pin it holds, so tearing down another manager never drops the running session's pin (master released it unconditionally). A never-initialized manager's `Shutdown()` no longer removes the shared session runtime directory either.
- The frontend port is `InitializeHeadless(KioskManager&)`; the manager passes `*this`. `KioskUI` keeps a `KioskManager*`: `InitializeContext(KioskManager&)` attaches one; the no-argument form (called by `Initialize()` and `InitializeBackend()`) keeps the manager already attached and attaches `KioskManager::GetInstance()` only when there is none. `Shutdown()` lets go of the manager, so an attached manager must outlive the UI's attachment until the UI is moved or shut down, and a change of manager resets the draft, caches, watchdog preview, modals and wizard as a change of core did. `KioskUI::Manager()` / `GetManager()` sit beside `Core()` / `GetCoreContext()`, which is now the manager's context.
- The views (carousel, wizard, watchdog, runtime overlay, settings) call `KioskUI::Manager()` instead of `KioskManager::GetInstance()`. The part 8 workarounds are gone: `SaveConfig()` writes to its manager's core and reloads that manager (it fails only when the write fails), and the watchdog preview and runtime overlay read `KioskUI::Core().db`. The UI's cached config now comes from its own manager too.
- Still process-wide: the host glue (`sdlmain.cpp`, `bios.cpp`, `output_opengl.cpp`, the hook in `kiosk_main.cpp`), the `KioskUI` singleton itself (one ImGui context), `KioskInputRouter`, the `RuntimeOverlay` instance and `DriveManager`.
- Tests: `PrivateManagerUsesItsOwnCore` (config and default boot target come from its own core; its teardown leaves the process-wide manager's config and a pinned session image alone; the pin check failed against master's unconditional release). `ViewsUseTheCoreTheUiWasGiven` now attaches the UI to a private manager: `SaveConfig()` succeeds, the private manager's default boot target follows, the UI's cached config and the watchdog preview show it, and the process-wide manager's config is unchanged. The fake frontend checks that it is handed the manager itself.
- Live (sandbox data root): the hub loads, Settings → Save Settings shows "Kiosk settings saved.", and Exit Kiosk shuts down cleanly.

**Deferred items (both done in step 5):**
- Deferred from 3d-3 review, moved to step 5:
  - ~~wrap a scan's catalog inserts in one transaction~~ (done in step 5, `feat/kiosk-phase-9-part14`: `KioskDatabase::Transaction` holds the database lock, so main-thread writes wait instead of joining it);
  - ~~a cancel token for long imports at shutdown~~ (done with the subprocess runner in step 5: innoextract is killed once shutdown begins).

### Step 4: upstream footprint
- ~~**Behaviour changes in kiosk builds even without `-kiosk-mode`:**~~ (gated, `feat/kiosk-phase-9-part16`, below)
  - ~~FDC DSKCHG is cleared per drive (`src/hardware/floppy.cpp`, six sites);~~
  - ~~the DIR register's bit 7 changes when no disk is present;~~
  - ~~IDE `common_spinup_response` returns UNIT ATTENTION (`src/hardware/ide.cpp` ~536).~~
- ~~**Unguarded changes:**~~ (part 16)
  - ~~the `GFX_OpenGLRedrawScreen` → `OUTPUT_OPENGL_RedrawScreen` refactor (`src/output/output_opengl.cpp`);~~
  - ~~`glUseProgram`/`glBindTexture` in EndUpdate;~~
  - ~~`set_motor` in `FDC_AssignINT13Disk`;~~
  - `drives.cpp` `UpdateDPB(drive)`, a genuine upstream bug fix to offer upstream (kept unconditional, with a comment).
- **Offer upstream** (fixes the kiosk makes in kiosk mode only, which upstream may want):
  - `UpdateDPB(drive)` in `DriveManager::CycleDisks` (above; the one kept unconditional);
  - the motor sync in `FDC_AssignINT13Disk`: a disk attached while the drive's DOR motor bit is on stays `motor=false` until the guest toggles it (PR #23 review);
  - the shader-aware `OUTPUT_OPENGL_RedrawScreen`: with a GLSL shader, upstream's `GFX_OpenGLRedrawScreen` calls an empty display list, so the SDL menu redraw shows no guest image (PR #23 review);
  - `swapInPrevDisk` (`bios_disk.cpp`): with an empty swap list its backward scan read below `diskSwap[0]` and left `swapPosition` negative. Bounded unconditionally, with a comment, like `UpdateDPB` (PR #24 review).
- ~~**Move the media manager out of upstream files**~~ (done, part 17, below): ~~~440 lines in `src/dos/drives.cpp` and ~210 in `src/hardware/ide.cpp` go to `src/kiosk/emu_bridge/`, leaving accessor hooks behind.~~ Also:
  - ~~fix stale `driveInfos` entries after an eject;~~
  - ~~allow overlay entry only at instruction-slice boundaries.~~
- ~~Strip the CRLF/whitespace-only hunks in `bios.cpp`, `bios_disk.cpp` and the `sdlmain.cpp` re-indents.~~ (part 16)
- **Runtime gates, unguarded edits, whitespace** (done, `feat/kiosk-phase-9-part16`; `kiosk_types.h`, `kiosk_main.*`, `floppy.cpp`, `ide.cpp`, `sdlmain.cpp`, `output_opengl.*`, `drives.cpp`, `bios.cpp`, `bios_disk.cpp`):
  - The gate: `Kiosk_IsModeActive()`, a header-only atomic in `kiosk_types.h` beside the host-program lock. `KioskManager::SetKioskModeActive` sets it (from `-kiosk-mode` in `sdlmain.cpp`), and `Shutdown` clears it. Only the process-wide manager writes it, so tearing down another manager can't turn it off mid-session. Upstream files include only `kiosk_types.h`.
  - Review (code-reviewer): Write Data's write-protect path was not gated (a non-kiosk guest writing a Teledisk image got the kiosk error codes); the DIR helper's first version also counted hard-disk slots of `imageDiskList` as floppies; the door and write-protect state now reads false outside kiosk mode; only the process-wide manager drives the gate; exact ATAPI assertions. Not changed: `KioskUI::ShutdownBackend()` calls in the GL context paths have no mode gate (it does nothing when no backend was initialised).
  - `floppy.cpp`:
    - The six DSKCHG clears keep upstream's line byte for byte, with a kiosk-mode-only branch in front (`if (Kiosk_IsModeActive()) FDC_KioskClearDiskChange(devidx); else`). This also removed the three misindented `#if` blocks.
    - DIR bit 7 comes from `FDC_KioskDirDiskChanged`, which the port and the test accessor `FDC_DebugReadDIR` share. Outside kiosk mode it is upstream's per-controller latch. In kiosk mode it is per drive, and an open door or an empty drive reads as changed. A drive is empty when the FDC device has no image; the accessor, with no controller, uses the floppy slots of `imageDiskList`.
    - The extra `update_ST3()` in Sense Drive Status and `set_motor` in `FDC_AssignINT13Disk` are gated.
    - The virtual door and write protect are kiosk-mode only: `FDC_IsDoorOpen` and `FDC_IsWriteProtected` read false outside it, and Write Data's write-protect handling (ST0 0x40, ST1 NW) is gated too. Upstream reports a refused write as a plain failure, and some upstream images (Teledisk) always refuse.
  - `ide.cpp`: the sense codes in the insertion and spin-up events and the UNIT ATTENTION in `common_spinup_response` are gated. Outside kiosk mode the code is upstream's again; the kiosk edit had also duplicated `if (trigger) has_changed = false;`.
  - OpenGL:
    - `GFX_OpenGLRedrawScreen` has upstream's body back and calls the shader-aware `OUTPUT_OPENGL_RedrawScreen` (now under `C_KIOSK`) only in kiosk mode.
    - The `glUseProgram`/`glBindTexture` GL-state restore in `OUTPUT_OPENGL_EndUpdate` is gated.
  - Whitespace: a script aligned each file with `997f616e0` ignoring whitespace and CR, and restored upstream's bytes on matching lines: 10 lines in `bios.cpp` and 1 in `bios_disk.cpp` (upstream's mixed CRLF), 5 re-indented lines in `sdlmain.cpp`. Every upstream file's raw diff now equals its `-w --ignore-cr-at-eol` diff.
  - Remaining footprint in upstream files (lines added / removed against `997f616e0`):
    - `drives.cpp` 444/1 and `ide.cpp` 217/0: the media manager, part 17;
    - `sdlmain.cpp` 411/0: kiosk wiring, already runtime-gated;
    - `floppy.cpp` 170/3: the kiosk FDC API, the gates, and the door-aware command conditions;
    - `bios.cpp` 74/0: traps, gated on `IsKioskModeActive()`;
    - `output_opengl.cpp` 77/0;
    - small hooks in `dosbox.cpp`, `programs.cpp`, `dos_programs.cpp`, `drive_fat.cpp`, `bios_disk.cpp`, `imagedisk_*`, and in the headers `bios_disk.h`, `control.h`, `ide.h`, `drives.h`, `output_opengl.h`.
  - Tests:
    - `KioskUpstreamGateTest.*`: the gate follows the manager; with the mode off, DIR bit 7 follows the DSKCHG latch and ignores an open door; with the mode off, the ATAPI tray cycle leaves upstream's sense (no BECOMING READY, no UNIT ATTENTION), and with the mode on it gives the kiosk sequence.
    - The two behaviour tests failed before the gates.
    - The kiosk FDC and ATAPI swap tests run under `KioskTestModeGuard`. Port 3F7h itself can't be tested: in the test machine there is no floppy controller and the IDE controller answers it, hence the shared helper.
    - 191/191.
  - Live:
    - without `-kiosk-mode`, DOSBox-X started and exited cleanly with no kiosk activity;
    - in kiosk mode (sandbox), the Doom Rig booted from its HDD into MS-DOS and Eye of the Beholder.
    - Not tested live: the overlay's GL redraw (F12+D from SendKeys does not reach the emulator once the guest runs).
- **Media manager move, ejected floppies, overlay entry** (done, `feat/kiosk-phase-9-part17`; `src/kiosk/emu_bridge/kiosk_media_bridge.*`, `drives.*`, `ide.*`, `dosbox.cpp`, `sdlmain.cpp`, `kiosk_types.h`, the callers):
  - The move: `KioskMediaBridge` (all static) owns hot-swap, eject, write protect and the slot/path queries for A:/B: and the CD-ROM drives.
    - It reaches `DriveManager`'s private swap chain through one `friend class KioskMediaBridge;` in `drives.h`. The seven kiosk statics left `DriveManager`.
    - `ide.cpp` keeps only device-level hooks, because `IDEController` and `IDEATAPICDROMDevice` are local to it: `IDE_KioskFindATAPI` (find, claim or create the device), `IDE_KioskSetMedia`, `IDE_KioskStartTray` (the tray block Mount and Notify used to duplicate), `IDE_KioskRemoveMedia`, `IDE_KioskGetSense`. The MSCDEX lookups, the "empty" interface, `MSCDEX_ReplaceDrive`, the DOS-side sync and the logging moved to the bridge.
    - The moved bodies are unchanged, including the CD-ROM reference counting (code-reviewer compared them with `master`).
    - Callers: `runtime_overlay.cpp`, `usb_bridge.cpp`, `sdlmain.cpp` (in-session reboot), tests.
  - Ejected floppies are shelved.
    - Before: an eject nulled `Drives[]` and `imageDiskList[]` but left the disks in `DriveManager`'s chain and `diskSwap[]`. Upstream's swap-disk action (`swapInNextDisk` → `CycleAllDisks` + `swapInDisks`) or IMGMOUNT's `InitializeDrive` could put an ejected disk back, with `imageDiskList` still empty, the FDC door unchanged and the kiosk reporting the drive as empty (so the USB-removal eject and the in-session reboot ignored it).
    - Now the eject moves the chain and the drive's swap-list entries onto a per-drive shelf, keeping their references. They are not deleted: open DOS files point at the drive objects. Upstream code sees an empty drive.
    - Inserting unshelves first, so re-inserting an ejected image reuses its slot as before; a raw (non-FAT) insert shelves the chain again. The overlay's slot count, current slot and path list read the shelf, so the caddy looks the same.
    - The shelf lives as long as the session process. An in-session reboot of a booted guest discards it (the DOS kernel shut down at BOOT, so no DOS file points at it). The reboot's autoexec already leaves ejected media out.
    - CD-ROM eject is unchanged: the drive keeps its `isoDrive` on the "empty" interface.
  - The overlay opens only between CPU slices.
    - Before: F12+D ran the modal overlay loop inline in `GFX_Events`, which the debugger loop also calls with the CPU suspended mid-slice.
    - Now the hotkey posts `Kiosk_RequestRuntimeOverlay()` (header-only atomic in `kiosk_types.h`) and leaves the rest of the SDL queue for the overlay. `normal_loop()`'s existing kiosk line calls `Kiosk_ServiceSliceBoundary()`: it runs the registered runner (`Kiosk_RunRuntimeOverlayLoop`, registered at `-kiosk-mode`), then raises a pending guest shutdown. Quit to Kiosk Hub therefore unwinds at the same boundary, so the abort path no longer zeroes `CPU_Cycles`.
    - The request is cleared with the pending shutdown at each boot and in the shutdown handler.
  - Footprint (lines added / removed against `997f616e0`): `drives.cpp` 444/1 → 3/1 (the `UpdateDPB` fix), `drives.h` 13 → 6, `ide.cpp` 217 → 136 (hooks plus the part 16 gates), `ide.h` 8 → 12, `dosbox.cpp` 8 (unchanged), `sdlmain.cpp` 411 → 418. Raw and `-w --ignore-cr-at-eol` diffs are still equal.
  - Review (code-reviewer):
    - Critical, fixed: with a booted guest (`dos_kernel_disabled`) the eject left `Drives[A]` pointing at the shelved disk. A guest reboot's `DOS_SetupFiles` → `UnmountDrive` would then free it as an unmanaged drive, leaving the shelf dangling. Shelving now detaches `Drives[]` from the chain.
    - Fixed: `GetCurrentSlot` read the emptied swap list instead of the shelf; the raw-insert path re-shelves the chain; the bridge source is wrapped in `C_KIOSK` like its siblings.
    - Not changed (as on `master`): after an eject the swap list stays bound to the drive (`swapInDisksSpecificDrive`), so the other floppy drive's raw inserts don't join it. The Autotools link of `libkiosk.a` against the new upstream symbols is untested on Linux.
  - PR #24 review (Codex, CodeRabbit), all fixed:
    - An insert that failed after unshelving (missing or empty image) left the ejected disks live again. They are now shelved again on failure.
    - Shelved swap entries that don't fit back into a full list stay on the shelf instead of being released.
    - The caddy lists shelved disks after the live chain, so an ejected image stays selectable after the guest IMGMOUNTs another.
    - `Kiosk_ServiceSliceBoundary` raises an already-posted shutdown before opening the overlay.
    - Upstream's reverse swap scanned below `diskSwap[0]` once the eject emptied the list (bounded, above).
    - The USB removal test discards the shelf in its cleanup.
    - The new assertions failed on the first commit and pass now; 195/195.
  - PR #24 second CodeRabbit pass, fixed: shelving the whole chain on a failed insert also took an image the guest IMGMOUNTed after the eject, unmounting it. A failed insert now restores the exact state from before the unshelve (chain, current slot, swap list, shelf). `IntegratedDosChainIsShelvedAndRestoredOnReinsert` inserts a missing image after the IMGMOUNT and expects the guest's image still in `Drives[0]`; it failed before the fix.
  - Tests:
    - `KioskMediaBridgeTest.EjectedFloppyStaysOutThroughUpstreamSwap`: raw images through A:, eject, upstream's swap action, re-insert. It failed before the shelf (the swap put a disk back in `Drives[0]`).
    - `KioskMediaBridgeTest.ShelvedChainDiskIsNotLeftLiveAfterGuestBoot`: an IMGMOUNTed A: with the kernel disabled. It failed before the review fix (`Drives[0]` still set).
    - `KioskMediaBridgeTest.IntegratedDosChainIsShelvedAndRestoredOnReinsert`: the integrated-DOS chain is shelved, survives upstream's swap, and is restored by re-inserting the first image.
    - `KioskSliceBoundaryTest.OverlayRequestRunsOnceAtTheBoundary`: a request runs the runner once, only at the boundary; an abort posted by the runner unwinds right after; with no runner the request is dropped.
    - 195/195.
  - Live (sandbox Doom Rig, Eye of the Beholder; before the review fixes):
    - F12+D opened the overlay through the posted request;
    - MS-DOS Disk1 inserted into A:, ejected (the caddy still listed it), re-inserted;
    - Esc and F12+D resumed the guest into the EOB menu;
    - Quit to Kiosk Hub ended the session and relaunched the kiosk.
    - The relaunch stopped at DOSBox-X's "select folder" dialog. That predates this change: `RelaunchIntoInteractiveShell` doesn't pass `-fastlaunch`, and the sandbox has no `dosbox-x.conf`.
    - Without `-kiosk-mode`, DOSBox-X started and exited cleanly.

### Step 5: platform and DB
- ~~**Data root:** resolved in five places. Route all of them through `KioskHost`~~ (done, `feat/kiosk-phase-9-part13`, below):
  - ~~`archive_importer.cpp` `GetDefaultKioskDataRoot` (narrow getenv, no XDG)~~;
  - ~~the `image_crawler.cpp` icon cache~~;
  - ~~the `view_wizard.cpp` TEMP fallback~~;
  - ~~the two dispatch-dir copies~~ (merged into `KioskHost::GetSessionRuntimeDir()` in step 3c).

  ~~`archive_importer` also re-implements `KioskHost`'s path helpers.~~ Kept on purpose: `import_util`'s `JoinPath`/`MakeDirRecursive`/`Utf8ToWide` write forward slashes on Windows, the form stored in imported games' catalog rows, and its `Utf8ToWide` falls back to the code page. Merging them would change stored paths.
- **One data root, UTF-8 host paths** (done, `feat/kiosk-phase-9-part13`; `kiosk_host.*`, the ingest stages, `boot_injector`, `config_synthesizer`, `kiosk_main`, `view_wizard`, `runtime_overlay`, the file picker):
  - The bug: three places resolved the data folder themselves, and differently from `KioskHost::GetDataRootDir()`, which the catalog uses. The importer and the scan icon cache used the narrow `getenv`, which on Windows returns the ANSI code page. The importer ignored `XDG_DATA_HOME` and `APPDATA`, the icon cache fell back to `%TEMP%` or `~/.cache`, and the wizard's HDD to `%TEMP%` or `/tmp`. All three now use `KioskHost` (`GetDataRootDir`, `GetIconCacheDir`, `GetMachinesDir`). The importer keeps its forward-slash form (`NormalizeSlashes`).
  - Live with `LOCALAPPDATA` = `...\appdata_Jöns` this showed a wider problem. The paths were now right (UTF-8), but about 15 kiosk file calls used narrow or `*A` APIs, which read a UTF-8 path as ANSI and silently opened a mangled one:
    - the GOG `.conf` read, so the import picked `EOB.EXE` instead of `START.EXE`;
    - the icon writes;
    - the wizard's HDD creation, which put the image in a stray `JÃ¶ns` folder;
    - the HDD probes, the dispatch floppy and the session conf;
    - the file picker's start folder.

    DOSBox-X itself opens host paths in `MOUNT`/`IMGMOUNT` and its config files through the ANSI or DOS code page, never UTF-8. So the imported game exited at once from the `Jöns` root while the same import booted from an ASCII one.
  - Fix:
    - `KioskHost` gains UTF-8 file helpers (`OpenFile`, `RemoveFile`, `RenameFile`, `MoveFileReplacing`, `CreateNewFile`, `ReadFileToString`, `WriteStringToFile`; wide APIs on Windows) and the sites above use them. `GetSessionRuntimeDir` and the file picker read `TEMP`/`USERPROFILE` with `_wgetenv`.
    - Every path handed to DOSBox-X goes through `KioskHost::GetEmulatorPath`, which gives the 8.3 short form (all ASCII) of a non-ASCII Windows path. That covers the synthesizer's `MOUNT`/`IMGMOUNT` lines and the mapper file, the session conf given to `ParseConfigFile`, and the overlay's disk swaps.
    - DOSBox-X then reports mounted paths in that form, so each overlay caddy entry stores its `emulator_path` once, and the render loop compares strings only.
    - ASCII paths, missing paths, volumes with 8.3 names disabled and POSIX pass through unchanged.
  - Not moved: catalog rows keep absolute paths, so icons already in `~/.cache` and HDDs already in `%TEMP%` keep working; only new files go to the root.
  - Tests:
    - `KioskDatabaseFixture.DataRootImportsGoUnderTheHostDataRoot`: `LOCALAPPDATA` is pointed at a non-ASCII folder; the import must land under the host root and take the launch target from the game's conf (`PLAYME.EXE`).
    - `KioskDataRootTest.ScanIconsAndNewHddsGoUnderTheHostDataRoot`: the icon cache and the wizard's HDD path come from the host root, and the image is created at that UTF-8 path.
    - `KioskHostPathTest.Utf8FileHelpersAndEmulatorPaths`: the helpers round-trip in a non-ASCII folder; the emulator form is all ASCII and opens through narrow `fopen`, as DOSBox-X opens it; the synthesizer mounts a non-ASCII container in that form.
    - `KioskHostPathTest.LargeBatNamedImageIsHookedAsADiskImage`: a FAT image named `*.bat` (64 KB or more) is hooked as a disk image.
    - The first two failed before the fix (the paths held `\xF6`, ANSI, where `KioskHost` has `\xC3\xB6`).
  - Review fixes (code-reviewer):
    - `boot_injector` again lets a `.bat` of 64 KB or more fall through to the FAT image path; the first version of the capped read refused it.
    - VHD images opened through upstream `fopen_lock` (narrow) now get the emulator form.
    - The B: dispatch-floppy filters in `BuildInSessionRebootAutoexec` and the USB eject compare against the emulator form DriveManager reports.
    - `GetSessionConfPath` converts outside its lock.
    - `GetEmulatorPath` logs once when a path has no ASCII short form.
    - Tests: a real rename check, a folder named exactly `Jöns`, the forward-slash form, and cleanup of files that land in `/var/lib/dosbox-kiosk` on POSIX.
    - The reviewer suspected a profile folder named exactly `Jöns` would get no ASCII short name. On this NTFS volume it gets `JNS~1` (`Über` gets `BER~1`, `JoséGarcia` gets `JOSGAR~1`). Only letters outside the OEM code page, such as the `ā` in `Dāce`, get none; that case is logged, and DOSBox-X still can't open it.
    - Known cost: the wizard's expanded config preview re-synthesizes every frame, which on a non-ASCII profile now makes a few `GetShortPathNameW` calls per frame.
  - PR #20 review (CodeRabbit):
    - The test suite now passes with `TEMP` itself under a non-ASCII folder (164/164, run directly against the binary; gtest's XML writer is narrow, so the tester's report lands in an ASCII folder). Test scratch files are opened through `KioskTestIfstream`/`KioskTestOfstream`/`KioskTestFstream` (wide paths under MSVC) and removed or renamed through `KioskHost`, with `_w*` directory calls. Tests that drive `DriveManager` directly, or check the synthesized config, use the emulator form the kiosk itself hands DOSBox-X.
    - That run found a production gap: `EjectActiveDrivesUnderMount` compared DOSBox-X's short path against the long USB mount path, so a mount folder with a non-ASCII name never ejected. Windows USB mounts are normally ASCII drive roots. It now compares in the emulator form.
    - The overlay's hot swap refreshes a matched caddy entry's `emulator_path`, which may have been computed before the file existed.
  - Live (sandbox, `LOCALAPPDATA` and `TEMP` both under `Jöns` folders):
    - the catalog, the imported container, its icon and a new wizard HDD all landed under the real `Jöns` root, with no stray folders;
    - the import picked `START.EXE`, as from an ASCII root;
    - the game booted to its menu with `C:` mounted through its 8.3 path, and the session conf was read from the non-ASCII `TEMP`;
    - Exit Kiosk shut down cleanly.

    Not tested live: `IMGMOUNT` of a non-ASCII HDD. The new HDD was blank, so the launch was refused before DOSBox-X ran ("no usable FAT volume"); it uses the same emitted form as the `MOUNT C` that booted. Also not tested: the POSIX build, and a volume with 8.3 names disabled, where non-ASCII paths still can't reach DOSBox-X.
- **DB robustness:**
  - ~~wrap a machine scan's catalog inserts in one transaction~~ (deferred from 3d-3);
  - ~~add `PRAGMA user_version` migrations~~, ~~set `busy_timeout`~~, ~~show a UI warning when the DB falls back to `:memory:`~~ (done, `feat/kiosk-phase-9-part12`, below);
  - ~~make the import publish transactional~~;
  - ~~increment the play count only after a successful launch~~ (these three done, `feat/kiosk-phase-9-part14`, below).
- **DB transactions** (done, `feat/kiosk-phase-9-part14`; `kiosk_db.*`, `ingest/image_crawler.cpp`, `ingest/archive_importer.cpp`, `kiosk_main.*`, `sdlmain.cpp`):
  - `KioskDatabase::Transaction` (RAII): several calls that land together or not at all.
    - It holds the database mutex (now `std::recursive_mutex`) from construction until `Commit()` or destruction. The connection is shared, so other threads' calls wait for it: they never join it and are never rolled back with it.
    - The outermost level is `BEGIN IMMEDIATE`; an inner `Transaction`, or a method with a transaction of its own (`InsertMachineWithBindings`, `AssignMediaGroupBatch`, the two USB media purges), becomes a `SAVEPOINT` (`BeginInternal`/`EndInternal`, `m_tx_depth`, and an epoch that a `Close`/`Open` inside one bumps).
    - If SQLite rolls the whole transaction back after an error (a full disk, an I/O error, `RAISE(ROLLBACK)`), `IsActive()` turns false and every write is refused until the object goes; otherwise a later write would commit on its own, outside the caller's failure path.
    - Rules (in `kiosk_db.h`): keep the body to database calls (no file or disk-image I/O, no waiting on another thread); lock order is `KioskUsbBridge` → `KioskDatabase`, so a body never calls into the bridge; end levels innermost first (an outer `Commit()` while an inner one is open is refused, and the outer one rolls back when it goes).
  - Scan (`ScanAndCatalogMachine`): the FAT lookups run first, then every new title and icon backfill is written in one transaction. The library shows a scan's titles all at once, a scan cut short saves nothing, and the file is synced once. A single title that fails (a constraint) is still counted and skipped. The transaction begins at the first write, so a rescan with nothing new takes no write lock. An icon backfill re-reads the row inside the transaction and changes only `icon_cache_path`; it used to write back a snapshot from before the scan, undoing a favourite set meanwhile.
  - Import (`ImportArchive`): a new Stage 5 publishes the container machine (`GetOrCreateContainerMachine`, moved from Stage 4), the media rows (no longer inserted at Stage 2), the item and its caddy bindings in one transaction. A failure leaves no orphan container machine (the old code left one), and the UI never lists media from an unfinished import. A `ContainerGuard` removes the Mode A container folder if publication fails. A media row that clashes with an existing one is refused at Stage 2, before Mode B writes into a guest disk.
  - Play count: PR #10 had already moved the increment to the end of `SynthesizeAndPrepareLaunch`. It now waits one step longer: the item is recorded as pending, and `KioskManager::OnSessionConfigLoaded(bool)`, called in `sdlmain.cpp` right after `ParseConfigFile(session_conf)`, counts it once, and only if DOSBox-X loaded the config.
  - Tests: `KioskDbTransactionTest.*` (commit and rollback; savepoints, including the methods with their own transactions; another thread's write waits for an open transaction; an automatic rollback is reported and later writes refused; an outer commit with an inner level open is refused; a scan whose second insert takes the transaction down saves nothing; an import whose binding insert fails leaves no item, media rows, container machine or folder), `PlayCountSkipsALaunchWhoseConfigFailedToLoad`, and the updated launch and media-stage tests. The scan and import tests failed on the old code (one of two titles saved; the container machine left behind).
  - Review fixes (code-reviewer): writes refused inside a rolled-back transaction (the importer's container-machine lookup could otherwise publish rows outside it); an out-of-order outer `Commit()` no longer leaves the connection inside a transaction; the media clash check moved before Mode B's disk write; the icon backfill; no write lock for an empty rescan; the lock-order rule documented.
  - Live (sandbox data root): Scan Software on the Doom Rig after removing its two titles saved both (`inserted=2, failed=0`), and a rescan found `duplicates=2` without writing. An Eye of the Beholder GOG import published on the existing container machine (no new machine). Launching an imported EOB booted to its menu, and its play count went from 0 to 1 only then. A second run ended with Exit Kiosk, which shut down cleanly; the first was stopped by its PID because keystrokes did not reach the game.
  - Not tested live: an import with disc media (none of the test sources has any; the unit test covers media rows and bindings), and a config that fails to load (unit test only).
  - PR #21 review (Codex, CodeRabbit; then a second code-reviewer pass):
    - `Commit()` moved the config generation on every commit, so a scan or import finishing reset the unsaved Settings draft. Only a transaction that ran `UpdateConfig` moves it now (on rollback, or a failed commit).
    - A failed `ROLLBACK TO` would have let `RELEASE` merge that level's writes into the outer transaction. It now poisons the transaction: inner commits report failure, new levels and writes are refused, `IsActive()` is false, and the outer level rolls back.
    - `Commit()` releases the lock when the transaction ends, so a caller can then wait on a thread that reads the database. The contract is "writes refused until the transaction ends (`Commit()` or destruction)"; a write after a failed `Commit()` is a transaction of its own.
    - A scan whose transaction failed returns failure even if only icon backfills were pending.
    - The importer refuses a read-only catalog (`IsWritable()`), and, for Mode B, an in-memory fallback, before Stage 1, so nothing is unpacked or written to a guest disk that could not be recorded. `IsWritable()` is best effort: it sees a connection opened read-only, not a read-only folder, a held lock or a full disk.
    - The import's media cleanup keeps all of its files if the catalog lists any of them by then (the in-kiosk file picker can register a pool file while an import runs); a disc's CUE, BINs and audio folder stay together.
    - Tests: `OnlyConfigWritesMoveTheConfigGeneration`, `CommitReleasesTheLock`, `ImportStopsOnAReadOnlyCatalogBeforeDeploying` (skipped when run as root on POSIX, which ignores file modes), and a write after a failed commit. 175/175. The poisoned path and the picker race have no test (both need fault injection or an interleaving).
  - Known costs: the UI thread waits on the database lock for a scan's or import's publication (database calls only, a few milliseconds); `BEGIN IMMEDIATE` can wait up to the 5 s busy timeout if another process holds the file, as single writes already could. ~~Not done: a Mode B import whose publication fails still leaves its files on the guest disk~~ (done in part 15, below).
- **Schema versions, busy timeout, visible fallback** (done, `feat/kiosk-phase-9-part12`; `kiosk_db.*`, `kiosk_main.cpp`):
  - The bug: `sqlite3_open` had no busy timeout, so a file another connection held even briefly failed the schema step with `SQLITE_BUSY`, and `Open` silently switched to `:memory:`. The library came up empty and that session's changes were lost on exit. On Windows a session hand-off starts a new kiosk process with `-kiosk-db` while the old one may still be closing the file.
  - `Open` sets `sqlite3_busy_timeout` (`kBusyTimeoutMs` = 5 s), then migrates in one `BEGIN IMMEDIATE` transaction (SQLite DDL is transactional, so a failed migration leaves the file as it was; `IMMEDIATE` also serialises two processes opening it). `PRAGMA user_version` above `kSchemaVersion` (1) rolls back and leaves the file untouched; below 1 runs the baseline `CREATE ... IF NOT EXISTS` schema and adds `media_pool.media_group` only when `PRAGMA table_info` lacks it (the blind `ALTER TABLE` on every open is gone); then it writes `user_version` = 1. Pre-versioning files read 0 and differ only by that column. `PRAGMA journal_mode = WAL` now runs after the migration, so a file the build will not use is never written. A later schema change adds a `version < N` step and raises `kSchemaVersion`.
  - Review fix: `user_version` is read first, outside any transaction. A file already at v1 opens without a transaction, so it never takes the write lock (no wait behind another process's writer in WAL mode, and a read-only catalog keeps opening); only an older file takes `BEGIN IMMEDIATE`, re-reads the version under the lock and migrates. A file already at v1 is not re-checked, so a table dropped from it stays dropped (master re-ran the `CREATE ... IF NOT EXISTS` baseline on every open). `SQLITE_READONLY`/`SQLITE_PERM` map to `READ_ONLY` and `SQLITE_CANTOPEN` to `CANNOT_OPEN`. The busy timeout applies to every statement, so a write blocked by another program waits up to 5 s (holding the database mutex) instead of failing; the header says so. `SeedDefaultData` still runs one `INSERT OR IGNORE` for the OS distributions on every open, which can wait out the timeout during a hand-off and then continues on the real file.
  - A file that cannot be used still falls back to `:memory:`, but the reason is kept (`KioskDbFallback`: `CANNOT_OPEN`, `READ_ONLY`, `LOCKED`, `NEWER_VERSION`, `SCHEMA_FAILED`; `IsFallbackInMemory`, `GetFallbackReason`, `DescribeFallback`). `KioskManager::Initialize` then posts a 12 s toast, e.g. "Library unavailable: file is locked. Changes won't be saved." Asking for `:memory:` is not a fallback. `InitializeSchema` and `SeedDefaultData` became private (no outside callers).
  - Tests: `KioskSchemaTest.*`: a fresh file gets v1; a v0 file whose `media_pool` lacks `media_group` keeps its row, gains a working column and the missing tables; a v99 file falls back as `NEWER_VERSION` and still reads 99 with nothing created; a file held by `BEGIN EXCLUSIVE` for 500 ms is waited for (with the busy timeout disabled this fails: the open falls back to `:memory:`); an unopenable path is flagged `CANNOT_OPEN` and announced by `KioskManager::Initialize`; a read-only v1 file opens with its data, and a read-only v0 file falls back as `READ_ONLY` and stays at v0 (it was `SCHEMA_FAILED` before the review fix; the read-only v1 case already passed on Windows, where `BEGIN IMMEDIATE` on a read-only file succeeds). The lock holder and the manager are released by guards if an assertion fails.
  - Live (sandbox data root): the sandbox `catalog.db` from earlier live tests (v0, 9 games, 11 media) opened as schema v1 with its library intact, and read `user_version` 1 after Exit Kiosk. With a second process holding `BEGIN EXCLUSIVE` for 30 s the kiosk fell back after the 5 s wait, showed the toast (first wording clipped at the 656 px window, shortened) and left the file at v1 with 9 games.
  - PR #19 review fix (`ui/kiosk_ui.*`): the countdown screen never drew toasts, so an unattended start auto-booted without showing the fallback warning; `RenderCountdownBanner` now draws them too. Notices drained in `NewFrame` now queue (`QueueToast`, in order) instead of the newest replacing the rest, so a USB notice posted just after the warning no longer discards it. The three launch refusals (scan running, disk image busy) are the direct answer to a press, so they use the new `KioskNotices::PostNow`: shown at once by `InterruptToast`, with the interrupted toast resuming afterwards with the time it had left. `QueueToast` skips a message equal to the current toast or the last queued one, so repeated presses don't stack copies (code-reviewer finding). Second CodeRabbit round: the interrupted toast is held in its own slot (`m_suspended_toast`) instead of the front of the ordinary queue, so the queue's trimming can't evict it. Only an ordinary toast is held, so refusals A, B, A don't suspend each other, and an interrupt erases queued copies of its message, so no stale refusal shows later. A direct `ShowToast` (un-favouriting, a settings save) drops the held toast, which it supersedes, so a stale "Added to Favorites" can't come back after "Removed" (code-reviewer finding). The per-frame toast clock (`AdvanceFrameClock`, shared by the shell and the countdown) is capped at 0.25 s, so the first frame after a gap (a game session) no longer expires a toast at once; below 4 fps toasts last longer than stated. Accepted: a later direct-feedback `ShowToast` (a favourite, a settings save) still replaces the fallback warning for good, but by then it has been shown on the countdown or in the shell. Test: `KioskToastQueueTest.StartupNoticesQueueAndShowDuringCountdown` (fallback warning, then a USB notice: the warning shows first, its window is drawn on the countdown screen, then the USB notice; a `PostNow` refusal interrupts a favourites toast that then resumes, and repeated refusals don't stack). Before the fix it failed on all three of its first checks. Live: `-kiosk-db` pointed at a directory showed "Library unavailable: file can't be opened. Changes won't be saved." over the countdown. With the review fix's fast path, a v1 WAL file held by another process's `BEGIN EXCLUSIVE` no longer falls back at all: reads aren't blocked; only the seed `INSERT OR IGNORE` waits out the 5 s.
- **Subprocess runner** (done, `feat/kiosk-phase-9-part11`; `ingest/archive/process_runner.*`):
  - `RunProcessCaptured(exe, args, ProcessOptions)` returns a `ProcessResult` with a status (`EXITED`, `START_FAILED`, `TIMED_OUT`, `CANCELLED`), the exit code and the capped output. `ProcessOptions` has `timeout_ms`, `should_cancel` (polled every 50 ms; a throwing token counts as a cancel) and `max_output` (output past it is read and dropped, so the child never blocks on a full pipe). The program is run as given, with no `PATH` search.
  - POSIX: argv and everything else the child needs is built before `fork`, so the child only makes async-signal-safe calls. The pipes and the null input are close-on-exec (`pipe2` on Linux), lifted above descriptors 0-2 before the fork; the child joins its own process group, clears its signal mask, closes every other descriptor and `execv`s. A close-on-exec status pipe carries `errno` from a failed exec, so a missing program is `START_FAILED`, not exit 127. The parent `poll`s the output in 50 ms slices and reaps with `WNOHANG`; a timeout or cancel sends `SIGKILL` to the group and waits at most 5 s for the child (SIGKILL cannot interrupt uninterruptible I/O, such as a stalled USB stick, and a blocking `waitpid` would bring back the shutdown hang; PR review). After a normal exit the group is killed too, so nothing it started outlives it, as with the Windows job. The child gets default SIGPIPE/SIGINT/SIGQUIT handling.
  - Windows: a `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` names the only handles the child inherits (the pipe's write end and a `NUL` input); the functions are looked up at run time because the build's `_WIN32_WINNT` predates them, and without them the child inherits as before. The child starts suspended inside a kill-on-close job, so a timeout, a cancel or the kiosk dying also kills anything innoextract started. The read loop polls (`PeekNamedPipe`, 50 ms waits on the process) and stops when the child exits, so another holder of the pipe cannot stall it. A failed `ResumeThread` kills the child and reports `START_FAILED`.
  - PR #18 review: on POSIX the wait for the exec status (the status pipe) is polled in slices against the deadline and the token too, since loading the program can stall; the group kill after the child exits now happens before the reap (the exit is seen with `waitid(WNOWAIT)`, so the zombie keeps the group id reserved and `kill(-pid)` cannot reach a group that reused it), and a child reaped by something else (`ECHILD`) is not signalled at all, since its ids may be reused (anything it started is then left running); on Windows a failed process wait kills the child and reports `START_FAILED` with the wait's own error code, not a cancel nobody asked for.
  - Wiring: `IngestOptions::should_cancel` reaches `DetectSourceFormat` (`--info`, 30 s timeout) and `ExtractGogInstaller` (`--extract`, 60 min timeout). `KioskLibraryService::StartImport` sets it to the job worker's `IsStopping()` (or the caller's own token), so shutdown no longer waits for a hung or long unpack. The import then fails with "Import cancelled ..." and its staging sandbox is removed; innoextract writes only there, so nothing is published. The stages after the unpack still run to completion. An import still queued when shutdown begins runs with the token already set: a GOG installer fails at once with "cancelled", a ZIP or folder import still completes. A caller's own token runs on the worker thread, so it must be thread-safe.
  - Tests: `KioskProcessRunnerTest.*` (output and exit code, the output cap, a missing program, timeout, cancel before and during the run, a throwing token, a grandchild still holding the pipe after the child exits) and `ChildInheritsNoOtherHandles`, which holds the only other write end of an inheritable pipe, closes it once the child runs, and expects the pipe to break. With the handle list disabled it fails ("the child inherited a handle it was not given"). `CancelledGogImportLeavesNothingBehind` cancels before innoextract starts and checks the import's error, an empty staging directory (it is created before the run) and an empty catalog.
  - Live (sandbox data root): Import GOG / Steam with the Eye of the Beholder offline installer ran the real innoextract through the runner and imported the game; Exit Kiosk shut down cleanly with no staging left. Not tested: cancelling an unpack at shutdown, live or in a unit test. The live unpack finishes in about a second, and no test drives `StartImport` through `Shutdown()`. The unit tests cover the runner's cancel and the import's cancelled path; the shutdown wiring is the three-line token in `StartImport`.
  - Not covered here: the POSIX path has no test host in this environment (Windows only), so it is checked by review. The 256 MB whole-file reads in `hdd_inject.cpp` remain (not subprocess work). Review notes kept for later: a timed-out `--info` is reported as an unsupported format (rare: the 4 MB marker scan finds real GOG installers first); forking the whole DOSBox-X image can fail under strict overcommit on the appliance (`posix_spawn`/`vfork`, step 6); `close_range` on Linux 5.9+ would replace the close loop.
- ~~**Whole-file reads:** `hdd_inject.cpp` reads each injected file whole (`ReadFileToBytes(..., 256 MB)`); stream it instead.~~ (done, `feat/kiosk-phase-9-part15`, below)
- ~~Mode B: if the DB publish fails after a successful HDD commit, the files stay on the disk. Consider keeping the volume uncommitted until the publish succeeds.~~ (done, `feat/kiosk-phase-9-part15`, below)
- **Mode B two-phase publication, streamed injection** (done, `feat/kiosk-phase-9-part15`; `fs/fat_volume.*`, `ingest/archive_importer.*`, `ingest/archive/hdd_inject.cpp`, `kiosk_db.*`, `kiosk_main.cpp`):
  - The bug: Stage 4 committed the injected files into the guest HDD image (`InjectDirectoryIntoFatImage` called `Commit()`), then Stage 5 published to the catalog. A failed publication left `C:\GAMES\<SLUG>` on the disk with no catalog entry, and the next import of that game got `<SLUG>2`. `KioskFatVolume::Commit()` is disk I/O, so it cannot run inside the `Transaction` body.
  - The decision (plan mode): a two-phase commit through the existing undo journal, with the catalog as the deciding party.
    - `KioskFileSectorDevice` splits `CommitSectorsAtomically`:
      - `PrepareSectorsAtomically(sectors, owner_tag)`: journal + apply + fsync, and the journal stays valid (a crash still rolls back).
      - `FinalizePrepared`: zeroes the header, which is the commit point.
      - `AbortPrepared`: the old rollback, factored into `RestoreJournalAndRollBack`.
      - `CommitSectorsAtomically` is Prepare(untagged) + Finalize, so the boot injector and the other callers behave as before. A failed Finalize of a *tagged* commit restores the journal but does not roll back: the owner may already have committed.
    - `KioskFatVolume` adds `PrepareCommit(tag)`, `FinalizeCommit`, `AbortPreparedCommit` and `AbandonPreparedCommit`. While a commit is prepared, `IsWritable()` is false, so no other write goes in. `Close()` and the destructor abort.
    - Journal v5 adds `u16 tag_len | tag` after the v4 header. v4 journals are still recovered (untagged) rather than quarantined as an older build: they are valid undo logs.
    - Recovery of a tagged journal asks a process-wide resolver (`SetJournalOwnerResolver`). It runs after the image identity checks, with the image's exclusive lock held (lock order image → catalog database).
      - COMMITTED: discard the journal (roll forward; the image was fsync'd before the owner committed).
      - NOT_COMMITTED: roll back.
      - UNKNOWN, or no resolver: keep the journal and fail. Launch, guest pin and writable opens are then refused until it can be settled.
    - `KioskManager::Initialize` registers `KioskCatalogJournalOwnerState` for tags `catalog_item:<id>`, and `Shutdown` clears it. It answers from `KioskDatabase::CatalogItemExists`, a new lookup that tells "absent" from a failed lookup. It returns UNKNOWN for a failed lookup, or for a closed or in-memory fallback catalog.
  - Importer flow:
    - One writable `KioskFatVolume` serves the free-folder probe and the injection. This also closes the gap between the old probe closing and the injector opening. It holds the exclusive image lock until it is finalized or aborted, so no launch, pin, scan or recovery runs in between.
    - `StageDirectoryIntoFatVolume` (formerly `InjectDirectoryIntoFatImage`) stages only and does not commit.
    - `PrepareCommit("catalog_item:<id>")` runs before the transaction, and `FinalizeCommit` after it commits.
    - On a failed publication the importer asks the catalog (after the transaction has ended). If the item is absent it aborts. If the item is present (a COMMIT that reported an I/O error after its commit point) it finalizes and reports success. If it cannot tell, it abandons the prepared commit to recovery.
  - `catalog.db` sets `PRAGMA synchronous = FULL` explicitly. The two-phase commit relies on the catalog commit being durable before Finalize removes the journal.
  - Crash points:
    - Before Prepare: only unreferenced fresh clusters are left.
    - Prepared, before the catalog commit: recovery rolls back.
    - Catalog committed, before Finalize: recovery rolls forward.
    - Catalog unreadable at recovery: the journal is kept and the launch refused ("busy") until it can be read.
  - Streaming:
    - `KioskFatVolume::AddFileFromHost` reads a host file (UTF-8 path, `KioskHost::OpenFile`) one cluster at a time into clusters that were free at mount, so the journal is unchanged.
    - It shares `AddFileFromReader` with the vector `AddFile`, which stays for its other callers.
    - Files of 4 GB or more and chains over the kiosk's 4M-cluster limit get their own errors.
    - A source that grows while being copied fails and poisons the volume, so the caller discards it.
    - The file-data buffer is one cluster, and the 256 MB per-file cap is gone. Memory still grows with the file's cluster chain (4 bytes per cluster) and the staged metadata and its undo journal, so this is not a total peak-memory bound for appliance sizing.
  - Tests (`KioskModeBPublicationTest.*`, 10):
    - Publication refused by a `RAISE(ABORT)` trigger leaves the image metadata byte-identical with the same free space, no journal and no folder. The retry then gets the same folder.
    - A prepared commit is invisible to launch and pin until Finalize, and `Close()` and `AbandonPreparedCommit` behave as specified.
    - A crash between the phases is settled by the resolver (both ways).
    - An unknown owner keeps the journal and the image out of use.
    - A hand-built v4 journal still rolls back.
    - The catalog resolver's answers, including the in-memory fallback.
    - A failed commit point after publication rolls forward.
    - The default (memory) device applies at Finalize and refuses tags.
    - `AddFileFromHost` with an odd tail, an empty file, a missing file and a UTF-8 path.
    - A 256 MB + 3007 byte file injected into a 327 MB FAT16 image. It writes about 600 MB of temporary files, which NTFS does not make sparse, and takes about 5 s.
    - On the old code the publication test failed (metadata changed; the retry landed in `KIOSKDI2`) and the large-file test failed ("Failed to read file for HDD injection"). 185/185.
  - Review fixes (code-reviewer, no critical findings):
    - roll back only once the catalog confirms the item is absent (above);
    - `synchronous = FULL`;
    - the default device refuses owner tags (it is not durable);
    - the resolver runs after the identity checks;
    - a clear error for the chain-length limit.
  - Live (sandbox data root, Doom Rig):
    - With a trigger refusing the Doom Rig's items, a Mode B import of the Eye of the Beholder GOG installer failed with "Failed to insert imported CatalogItemRecord", leaving no journal. With the trigger dropped, the same import published `C:\GAMES\EYEOFTHE` (not `EYEOFTH2`), which booted the rig's MS-DOS to the EOB graphics menu. That session was stopped by its PID, since keystrokes did not reach the game.
    - Repeated on the final build after the review fixes: the failed attempt left nothing, and the retry got `EYEOFTH2` next to the existing `EYEOFTHE`. Exit Kiosk shut down cleanly.
  - PR #22 review (Codex, CodeRabbit):
    - Cross-process image lock (CodeRabbit; the per-image lock was a process-local mutex since step 2, so a second kiosk process could recover, and roll back, a prepared import before its row was published, or write the image alongside this one):
      - `KioskFileSectorDevice::Open`, `RecoverPendingJournal`, `QuarantinePendingJournal` and the guest pin now also take an OS lock, after the in-process one. It is shared for readers and the pin, exclusive for writers and recovery; non-blocking, except that writers wait like the in-process lock.
      - It is `LockFileEx` / `flock` on a sidecar file, `<image>.kiosk-lock`, never on the image. DOSBox-X mounts a writable image through `fopen_lock` (`lockmount`), which opens it unshared and locks every byte on Windows and takes `flock(LOCK_EX)` on POSIX. A kiosk handle on the image during the session would make that mount fall back to read-only (Windows) or fail (POSIX).
      - The sidecar is never deleted (deleting it would race other lockers), so every image the kiosk opened, deleted ones included, keeps a small `.kiosk-lock` next to it. No sidecar is created for a missing image. It must stay in place while images are in use: on Windows a held sidecar cannot be deleted, but on POSIX `flock` does not stop an outside `rm`, after which two processes could lock different files.
      - It fails closed: the lock is skipped only when the sidecar cannot be created because the folder or medium is read-only (nothing can be written or journaled there either). An existing sidecar that can only be read is locked read-only; any other failure (a sharing violation, a sidecar pending deletion, an unreadable one) counts as busy. Held sidecars can't be deleted (no `FILE_SHARE_DELETE`), and links are not followed (`O_NOFOLLOW`, `FILE_FLAG_OPEN_REPARSE_POINT`).
      - Not covered: network filesystems where `flock` is emulated with per-process locks, and two spellings of one image that canonicalise differently (an 8.3 alias, a hard link).
    - Roll-forward checks every journaled sector holds the committed contents; otherwise the journal is set aside (`.bad`) as for a rollback mismatch (Codex).
    - Recovery, a roll-forward and an abort count as done only once the journal file is gone (`RetireJournalFile`); a journal that stays would make every later commit refuse to start.
    - Which catalog settles a journal, in three rounds:
      - The owner tag names the catalog that publishes: `catalog_item:<id>|catalog:<catalog_id>`. Schema v2 adds `kiosk_meta` with a random 128-bit `catalog_id` (`KioskDatabase::GetCatalogId`). Another catalog (another `-kiosk-db`, a new empty one) answers UNKNOWN instead of "not committed". (A first version named the target machine; the second code-reviewer pass found that deleting the machine then left the image refused for good.)
      - CodeRabbit's follow-up: a backup of the same catalog taken before the import has the same id but not the item, so it answered "not committed" and would roll back an import the newer catalog lists. Schema v3 adds **publication receipts** (`kiosk_publications`: tag, `PENDING`/`PUBLISHED`; no foreign keys). The importer commits a `PENDING` receipt on its own before `PrepareCommit` (a failure there stops the import with nothing on the disk), and the publishing transaction marks it `PUBLISHED` (`RecordPublicationIntent`, `MarkPublicationPublished`).
      - The resolver now reads only the receipt (`GetPublicationState`): `PUBLISHED` is COMMITTED (the files stay even if the item or its machine was deleted since, as deleting an item normally leaves its files), `PENDING` is NOT_COMMITTED, and no receipt is UNKNOWN (a copy older than the import, or another catalog), so a stale copy fails closed. This also settles #10's original concern. Receipts are one small row per Mode B import and are never removed.
      - Mode B refuses a catalog without an id. Cost: a read-only v1 or v2 catalog now needs a migration it can't write, so it falls back to memory (`READ_ONLY`), as a read-only v0 file already did; a v3 catalog is `NEWER_VERSION` to earlier builds.
    - `GetPublicationState` fails rather than answer while the connection is inside a transaction (a ROLLBACK that failed leaves its uncommitted rows visible), and on a failed bind.
    - A journal's removal counts only once its folder sync succeeds: if the sync fails, recovery reports failure and, while the journal stays absent, retries only the sync before it counts the image as settled (CodeRabbit follow-up; POSIX only, Windows has no directory sync). That memory is per process; every recovery that finds no journal also makes a best-effort folder sync, so a removal whose sync failed in an earlier run is normally made durable before the image is used. Its failure is not fatal there, since folders on read-only media may refuse a directory fsync.
    - Accepted (third code-reviewer pass): a catalog backup taken in the seconds between the PENDING receipt and its flip to PUBLISHED, then restored after a crash, answers "not committed" and rolls the disk back while the newer catalog lists the item. Receipts are never pruned (one small row per Mode B import). `RecordPublicationIntent` refuses to run inside a transaction, where its row would not yet be durable.
    - With an unknown outcome the import keeps its media files; they may belong to a committed row. If it turns out not to have committed they stay unlisted in the media pool (no sweep yet). Left as found (part 14): the media guard reads a failed `GetAllMedia()` as "nothing listed"; it needs a lookup that reports failure.
    - `PRAGMA synchronous = EXTRA` instead of FULL: if the WAL switch fails the file stays in DELETE mode, where only EXTRA syncs the directory after the rollback journal is unlinked.
    - `AddFileFromHost` treats a read error at the final EOF probe as a failure; the memory device's default `AbandonAfterFailedCommit` drops a buffered prepare; the lock-contention test runs on a second thread (a `std::shared_timed_mutex` must not be re-locked by its owner).
    - First declined, then built for a different reason: a durable "publication receipt" that survives the item's deletion. CodeRabbit withdrew it (deleting an item before the image is reopened just removes its folder too, which is consistent), but its stale-backup follow-up on the catalog id needed exactly such a receipt (above).
    - Tests: `ImageLockSpansProcessesButNotTheGuestMount` (a lock held through another handle, as another process holds it, blocks recovery, the pin and readers; a shared one lets readers and the pin in; while pinned, a DOSBox-X-style unshared, fully locked open of the image still succeeds; a writer here blocks others until it closes; a sidecar that can't be opened reads as busy). It failed with the OS lock disabled. Also a roll-forward onto a changed image, a journal held open (Windows) that can't be retired, the catalog-scoped tag (stable across reopening, differs between catalogs), the receipts (none, pending, published, surviving machine deletion, a published flip rolled back with its transaction, an open transaction), a backup copied before a later import answering UNKNOWN for it, `JournalRemovalCountsOnlyOnceItIsDurable` (a failed folder sync), and `KioskSchemaTest.V1FileGainsACatalogId` (v1 and v2 files to v3). 188/188.
    - Live: the Doom Rig booted from the sandbox with the pin holding the sidecar lock; after the catalog id round the sandbox catalog migrated to v2 and a Mode B import published `C:\GAMES\EYEOFTH3`; on the final build it migrated to v3, a Mode B import published `C:\GAMES\EYEOFTH4` with its receipt `PUBLISHED` and no journal left, and Exit Kiosk shut down cleanly.
  - Not tested:
    - a COMMIT that fails after its commit point (no hook forces it; the decision is the resolver call that is unit-tested);
    - a source file growing during the copy;
    - the POSIX build;
    - a real power cut (the fault hooks simulate one).

### Step 6: appliance
- ~~**GL requirement**~~ (done, 6a, part 18, below): `configure.ac` requires desktop GL for `--enable-kiosk`, but the Buildroot defconfig was GLES/EGL-only (`GLX=n`). Decision: libglvnd desktop GL on KMSDRM (x86 only, no ARM plans), not a GLES2 renderer.
- ~~**Boot test**~~ (done, 6a, part 18): the 9.5 QEMU/UEFI boot test, now `contrib/kiosk/buildroot/qemu-boot-test.sh`.
- ~~**Privileges**~~ (done, 6b, part 19, below): dosbox-x ran as root under BusyBox `inittab`. Drop privileges, and move mount/umount into a small privileged helper. Under the systemd profile (`User=kiosk`) the in-app `umount2` fails.
- ~~**Packaging**~~ (done, 6b, part 19): pick one bootloader (GRUB or systemd-boot were both staged; the ESP boots GRUB), and add fsck/grow for the 1 GB data partition.

#### 6a: desktop GL and the QEMU boot (part 18)
Built in WSL Ubuntu with Buildroot 2025.02.20 (Mesa 24.0.9, libglvnd 1.4.0, SDL 2.30.12, Linux 6.12.117), booted with QEMU q35 + OVMF. Before this part the committed defconfig had never been built.

- **Red baseline:** with the old tree the build reached `dosbox-x-kiosk` and stopped at `configure: error: --enable-kiosk requires OpenGL (C_OPENGL)`.
- **Desktop GL without X11.** Buildroot only offers desktop GL with X11: `BR2_PACKAGE_SDL2_OPENGL` depends on `XORG7`, and libglvnd's libGL needs GLX. Without X11, libglvnd still builds `libOpenGL` (GL without GLX) and Mesa registers as its EGL vendor. SDL's KMSDRM backend creates a desktop GL context through EGL by itself (`eglBindAPI(EGL_OPENGL_API)`, loading `libOpenGL.so.0`) once it is configured with `SDL_VIDEO_OPENGL`. So:
  - `external.mk` adds `--enable-video-opengl` to `SDL2_CONF_OPTS`. It is included after every package `.mk` and options are expanded at configure time, so it wins over `sdl2.mk`'s `--disable-video-opengl`.
  - `external.mk` also adds a Mesa post-staging hook that copies glvnd's `GL/gl.h`, `glext.h` and `glcorearb.h` back. Without GLX, `mesa3d.mk`'s `MESA3D_REMOVE_OPENGL_HEADERS` deletes `staging/usr/include/GL` after glvnd installed them; SDL's configure then silently left desktop GL off. sdl2 depends on `libgbm` (Mesa), so Mesa is staged first.
  - `configure.ac` (upstream, +7 lines): a third GL branch after `gl.pc` and `-lGL` uses `pkg-config opengl` (glvnd's `libOpenGL`). Generic, worth offering upstream.
  - The package depends on (not selects) `BR2_PACKAGE_LIBGLVND`: libglvnd provides libegl, and the package depends on libegl, so a select is a Kconfig loop.
- **Linux compile:** the first GCC build of the kiosk sources needed only the imgui include path in `src/gui` and `src/output` (`Makefile.am`, +3 lines each under `if C_KIOSK`, matching the `.vcxproj`) and `<cstddef>` in `input_router.h`. No kiosk warnings.
- **Appliance bugs the boot found** (each fixed):
  - the kernel's objtool needs host libelf (`BR2_LINUX_KERNEL_NEEDS_HOST_LIBELF`);
  - the initramfs made `lib64` a directory while the target's is a symlink to `lib`, so the loader never found `libresolv.so.2` and init panicked; the initramfs now mirrors the symlinks;
  - BusyBox `mount` had no `LABEL=` support (`busybox-kiosk.fragment`: `CONFIG_FEATURE_MOUNT_LABEL`), and the mount point did not exist before `mount -a` (`inittab`), so the catalog and logs went to the tmpfs overlay;
  - DOSBox-X blocked on a tinyfiledialogs "select working folder" prompt waiting on stdin (`workdiropt=default` with no `dosbox-x.conf` prompts on Linux whatever the cwd). A `-nopromptfolder` in the wrapper fixed the boot, but review found the in-session relaunch after a game re-execs without it. Kiosk mode now sets `opt_promptfolder = 0` itself (`sdlmain.cpp`, +3 lines in the `-kiosk-mode` block); the boot test passes with the flag removed from the wrapper. This also applies on the desktop: a Windows kiosk launch with no `dosbox-x.conf` no longer asks for a working folder;
  - no KMS driver for QEMU's std VGA: `DRM_BOCHS`, plus `SIMPLEDRM` on the firmware framebuffer for GPUs without a driver (`linux-kiosk.fragment`).
- **Session log:** the wrapper sends DOSBox-X's output to `/var/lib/dosbox-kiosk/logs/session.log`, since tty1 is covered by the UI. The previous session's last 4 MB is kept as `session.log.1`. Logging is best effort: on a read-only or missing data partition it falls back to `/tmp`, so the kiosk still starts instead of init respawning the wrapper.
- **Boot test result** (TCG, 300 s, `-cpu max` because the image targets `core2` and TCG's default CPU lacks SSSE3): kernel reaches init with no panic, dosbox-x never traps, the wrapper started once (no `session.log.1` on the fresh copy), `catalog.db` and the session log are on the data partition, and the log shows `OpenGL Version : 4.5 (Compatibility Profile) Mesa 24.0.9` (llvmpipe). The script replays the ext4 journal before reading the partition and kills QEMU on interrupt. At 45 s the screen shows the kiosk shell's auto-boot countdown ([screenshot](images/phase9-part18-qemu-kiosk-shell.png)); after it, DOSBox-X's `Z:\>` (empty catalog).
- **Review (code-reviewer), fixed:** the relaunch prompt above; the wrapper's log handling (respawn loop on a read-only data partition, uncapped rotated log); the boot test (QEMU left running on Ctrl-C, a fixed sleep before reading the screendump, no journal replay, a respawn check that relied on init's console messages); a menuconfig comment for the package's dependencies. PR #25 CodeRabbit pass, fixed: a failed log rotation (e.g. a full partition) truncated the old log, so the wrapper now keeps it and logs to `/tmp`; the GL check accepted `OpenGL Version : (null)` from a failed context, so it now requires a version number; two README paths. Kept: `configure.ac`'s `pkg-config opengl` branch is not gated on `--enable-kiosk` (it matches its neighbours; on a glvnd-without-GLX host it enables GL output, which SDL2 drives over EGL).
- **Build:** from an empty output directory, 96 min with `BR2_JLEVEL=4` (WSL, 12 cores, 15 GB RAM; most of it host and target LLVM for Mesa), 18 GB of output. The image is 2.8 GB (256 MB ESP, 61 MB SquashFS root, 1 GB data partition); the dosbox-x binary is 20 MB. That image passes the boot test too. Running LLVM at the default job count (13 here) ran WSL out of memory.
- **Open, for 6b or later:**
  - Mesa's radeonsi, r600 and nouveau drivers are built, but the kernel has no amdgpu, radeon or nouveau driver (and no firmware), so only Intel, virtio-gpu, Bochs and simpledrm displays work;
  - ~~networking waits 15 s for `eth0`~~ (part 19);
  - ~~the base config asks FluidSynth for PulseAudio and gets no SoundFont path~~ (part 19);
  - ~~within one boot the session log still grows without a cap~~ (part 19);
  - only booted in QEMU, not on hardware.

#### 6b: privilege drop and packaging (part 19)
- **Linux unit tests, for the first time.** `tests/tests.h` is compiled into `src/debug/debug.cpp` in `C_DEBUG` builds, so autotools already builds the gtest suite; only the kiosk include paths were missing (`src/debug/Makefile.am`, +4 under `if C_KIOSK`). A native WSL debug build (`--enable-sdl2 --enable-kiosk --enable-debug`) passed all 195 Kiosk tests on first run. The `buildroot-runner` skill gained a `Test` action (its own `~/kiosk-native` mirror) for this.
- **Privilege drop.** `users.table` adds `kiosk` (uid 1000; groups `video`, `audio`, `input`), and a udev rule gives evdev nodes to `input`. Init still starts `kiosk-session-wrapper.sh` as root; it prepares `/run/user/1000` (0700) and the data root (a one-time `chown -R` for images from before, marker `.kiosk-owned`), then `su`s to `kiosk`. The tty1 session, DRM master (first opener), evdev and ALSA all work unprivileged; the boot test checks `uid=1000(kiosk)`.
- **Safe Eject as non-root.** `umount2` returns EPERM for the kiosk user. `KioskUsbBridge::SafeUnmountDevice` then writes the mount path to `/run/kiosk-eject`, a FIFO owned by a root helper (`kiosk-eject-helper.sh`, inittab `respawn`), and waits up to 5 s for the mount point to go. The helper unmounts only a direct child of `/run/media/kiosk` recorded in `kiosk-usb-mount.sh`'s state, never lazily. Three Linux-only gtests (red first: no request written) cover success, no helper, and a mount left busy; `eject-helper-test.sh` checks the helper's validation against a fake tree. The systemd profile gets the same helper as `kiosk-eject-helper.service`.
- **Data partition.** `kiosk-data-prepare.sh` (inittab `sysinit`, fstab entry now `noauto`) runs `e2fsck -p` every boot (exit 1–3 means repaired and it mounts: 2/3 only ask to reboot a mounted or root filesystem, which this is not; 4+ left it unmounted until part 23, see §9.3) and mounts it. On the first boot from a larger disk it moves the backup GPT, grows the partition with `sfdisk`/`partx` and the filesystem with `resize2fs`: the boot test's `GROW=2G` variant grows 1 GB to 3 GB in under a second.
- **Packaging and cleanups.** GRUB is the only bootloader (systemd-boot needs systemd init; its entry and the dead kernel arguments are gone). No DHCP stanza, so no 15 s wait for an `eth0` that udev renames: the shell is on screen about 11 s sooner. inittab no longer re-mounts `/proc`, `/sys`, `/dev` or starts udev twice.
- **Audio.** `fluid.driver = alsa` in the base config, and `fluid-soundfont` ships `FluidR3_GM.sf2` (SquashFS root 61 MB → 188 MB). Upstream bug fixed on the way (`midi_synth.h`, +1): with no soundfont configured, `Find_SoundFont` also tried the empty name, whose path is the directory itself, which `fopen` opens on POSIX; it returned `/usr/share/soundfonts/`. Worth offering upstream.
- **Log.** svlogd (BusyBox) writes `logs/current`, timestamped, rotated at 4 MB with 3 old files, so the live log is capped too; the wrapper logs one start line per start, which the boot test counts.
- **Boot test result:** all checks pass, now including the data partition check and mount, one wrapper start as the `kiosk` user, and MIDI through FluidSynth with the soundfont ([screenshot as `kiosk`](images/phase9-part19-qemu-kiosk-shell-unprivileged.png)).
- **Review (code-reviewer), fixed:** two ways for the kiosk user to get root through the wrapper's root steps: the `/tmp` fallback log directory (a planted symlink made root chown its target, e.g. `/etc`; now a fresh directory under root-only `/run`) and root writing svlogd's `config` into the kiosk-owned log directory (now written as kiosk). Defence in depth: `fs.protected_*` sysctls and `chown -R -h -P`. The data partition is now the KIOSK_DATA one on the root's disk (a second appliance disk plugged in at boot was a candidate) and is mounted by device; the filesystem resize is decided by comparing its size with the partition's, so an interrupted grow finishes on the next boot. The FIFO write blocks SIGPIPE (a helper exiting mid-request would have killed the session), ENOENT is retried while the helper starts, the eject tests open the reader before ejecting (a 300 ms race) and shut the bridge down on early exit, and the failure toast says the eject failed. Second pass, fixed: root no longer touches the migration marker (a planted link made root create an empty file anywhere); the initramfs records the root device it mounted (`/etc/kiosk-root-dev` on the RAM overlay), since after `switch_root` the SquashFS mount is gone from `/proc/mounts` and the first `KIOSK_ROOT` in sysfs order could be a USB stick enumerated later. Kept: the UI waits up to 5 s for the helper (the helper has no reply channel; a busy stick costs the full wait), and on a desktop Linux build where the user may not unmount, the eject waits the 5 s for a helper that is not there.
- **PR #27 review (Codex, CodeRabbit), fixed:** a data partition the session filled stalled svlogd, whose full pipe would then block DOSBox-X on every log line; svlogd now runs as root (root may use ext4's reserved blocks). Its directory is set up at boot by `kiosk-data-prepare.sh`, before any session runs: links and other non-regular entries are removed, it is made root-owned, and it is bind-mounted at `/run/kiosk-logs`, a root-only path. The kiosk user owns `$DATA` and can rename `logs` at runtime; the second CodeRabbit pass caught that a swapped-in directory with a `current` link would have let root svlogd write anywhere, and the bind mount pins the real one. The one-time ownership migration moved to boot for the same reason. Eject counts only ENOENT/ENOTDIR from `stat` as unmounted (a dead FUSE mount fails with ENOTCONN while still mounted). Filesystem sizes print with `%.0f` (BusyBox awk's `%d` is 32-bit; mawk prints `3.22123e+09`). The boot test also reads svlogd's rotated files; the helper test sends its requests through one writer and fails when the helper does not answer them all; the native-test sync fails loudly. Kept: ext2/3/4, btrfs and xfs USB sticks mount without an ownership mapping, so files not readable by others stay unreadable to the session (default-umask files are fine; idmapped mounts would need util-linux `mount`).
- **Not covered:** audio output, since QEMU's HDA codecs don't probe under TCG (no sound card; tried `ich9-intel-hda`/`hda-output`, `intel-hda`/`hda-duplex` and `enable_msi=0`); a real USB stick and eject (the unit tests and the helper test cover both halves); ext4 USB sticks stay root-owned (writing would mean chowning the user's media); AMD/Nouveau kernel drivers; hardware.

### Step 7: docs
- ~~AGENTS.md §4 line landmarks are stale~~ (part 20): §4 now lists each hook by enclosing function and grep anchor, with approximate lines as of `1bf91a7bd`. Fixed on the way: `GFX_SetSize` was really `GFX_SetSDLWindowMode`; CLI parsing is in `DOSBOX_parse_argv`; port 0x8900 posts a deferred shutdown instead of throwing; `case 0x41` is in `ISAPNP_Handler`; the 0x8900 install is in `cb_bios_post__func`. New rows cover the overlay loop, the `main`/`DOSBOX_MainBody` relaunch split, the reboot autoexec, and the hooks in `dosbox.cpp`, `programs.cpp`, `output_opengl.cpp`, `ide.cpp` and `floppy.cpp` (`drives.cpp` has none left).
- ~~Add Phase 5–8 retrospectives, ADRs for steps 2, 3 and 6, and extend the user guide past Phase 4~~ (part 21):
  - [`Phase5_to_8_Retrospective.md`](./Phase5_to_8_Retrospective.md): per phase (PRs #4–#7) what shipped, what the 128 review threads found, and which Phase 9 fixes trace back to it; lessons at the end.
  - [`adr/`](./adr/README.md): 0001 one crash-safe FAT layer (step 2), 0002 core → services → UI with one job worker (step 3), 0003 desktop GL through glvnd and EGL on KMSDRM (6a), 0004 unprivileged session with a root eject helper (6b). Written after the fact; options not recorded at the time are marked *reconstructed*.
  - [`Kiosk_User_Guide.md`](./Kiosk_User_Guide.md) (was `Kiosk_Phases_1_to_4_User_Guide.md`). Fixed: the data folder and default `catalog.db` replaced the in-memory default, the unavailable-catalog toast, the hub instead of the placeholder launcher, 195 tests. Added: hub controls; walkthroughs for the hub and wizard, Scan Software, GOG/Steam import, USB media and Safe Eject; an appliance section. "Mode A/B" means the launch kind in Phase 3 and the import target in Phase 7; the guide now says which.
  - Found on the way: `KioskHost::GetDefaultBaseConfPath()` (`config/kiosk_base.conf`) has no caller. Without `-kiosk-conf` the synthesizer uses its built-in base config (`GetDefaultBaseConfig()`); the appliance wrapper passes the data partition's `config/kiosk_base.conf` explicitly. On Windows, USB disks reported as fixed (`DRIVE_FIXED`) are not watched; that is deliberate (Phase 8, so external backup drives are not woken and indexed), and opt-in support is an implementation plan §9.5 item.
- ~~`.vcxproj.filters` lists neither `src/kiosk/fs/` nor `src/kiosk/ingest/`~~ (part 20): 45 files and 6 filter folders added with the fixed `add-source.ps1` (153 added lines, none changed).
- ~~`github-pr-review` scripts fail under Windows PowerShell 5~~ (part 20). Cause, reproduced: 5.1 pipes text to native programs in a form gh rejects (`Problems parsing JSON (HTTP 400)`, even for pure ASCII). The payload now goes to gh as a BOM-less UTF-8 file (`scripts/gh-graphql.ps1`), the input JSON is read as UTF-8, and the console output encoding is UTF-8 while a script runs, so gh's output and the script's own output keep non-ASCII text. Also found: under 5.1, `ConvertFrom-Json` returned the whole array as one entry, so a multi-entry file became one request with the thread ids joined by spaces, which failed. `resolve-pr-threads.ps1` now rejects the whole file, before touching any thread, when an entry has an unknown key (e.g. `reply`), no string `threadId`, a non-string `body`, a non-boolean `resolve`, or nothing to do. `fetch-pr-threads.ps1` no longer throws under 5.1 when there is no `origin` remote. An offline test with a fake `gh` (`tests/github-pr-review.Tests.ps1`) passes under both shells; a live fetch of PR #27 works under both.
- ~~`add-source.ps1` rewrites the whole `.vcxproj`~~ (part 20): it now splices new lines into the raw text, copying the indentation and line ending of the item it follows, keeps the BOM state, and derives the filter from the folder. Both files are edited in memory and re-parsed as XML, then written together, so a failure leaves both untouched. `tests/add-source.Tests.ps1` (red first on the BOM and byte-identity checks) passes under both shells.

### §9.4: upstream regression (part 22)
Implementation plan §9.4: standard DOSBox-X builds and legacy options run unaffected when kiosk is compiled out or `-kiosk-mode` is omitted. On Windows `C_KIOSK` follows `C_SDL2` (`vs/config.h`), so every SDL2 build there, upstream CI's included, is a kiosk build that must behave as upstream without the flag. On Linux, MinGW and macOS kiosk is opt-in (`--enable-kiosk`).

**Method.** Three independent checks, plus upstream's own CI:
- **Source: pre-commit Rule 6** (`.githooks/upstream-footprint.ps1`, tests in `.githooks/tests/`).
  - It strips the `C_KIOSK`-false branches from every changed upstream file (any path in `997f616e0`), and the `if C_KIOSK` blocks from `Makefile.am`. It then compares the result with the fork point byte for byte.
  - Whatever differs must be in [`.githooks/upstream-footprint-allow.txt`](../../.githooks/upstream-footprint-allow.txt), each entry with its reason, so that file is the complete non-kiosk footprint:
    - three upstream bug fixes (`UpdateDPB(drive)`, the `swapInPrevDisk` bound, the `Find_SoundFont` empty name);
    - the `vs/config.h` switch;
    - `configure.ac`;
    - `.gitignore`.
  - **Rejected guards:**
    - a guard the checker cannot prove false without `C_KIOSK`: `!`, `||`, `?:`, comparisons around it, a `\` continuation;
    - directive-looking lines inside comments, or continued from the previous line;
    - binary changes;
    - unused allowlist entries.
  - `vs/*.vcxproj*` stay with Rule 3.
- **Behaviour: baseline against HEAD** (`.agents/skills/dosbox-config-tester/scripts/upstream-regression.ps1`, see the skill). A `997f616e0` worktree build (`C:\code\dosbox-x-base`) and a HEAD build of the same configuration run the following, never with `-kiosk-mode`:
  - upstream's 54 gtests (`dos_files`, `drives`, `shell_cmds`, `shell_redirection`);
  - four scripted DOS sessions:
    - floppy: `IMGMAKE`, a two-image `IMGMOUNT` chain, write, copy, `IMGSWAP` both ways, unmount;
    - a FAT hard disk image: tree, copy, delete;
    - the Z: listing, `MOUNT`;
    - `-set`, `-conf`, `CONFIG -get`, `MEM`;
  - a leftover-file check of the profile and work folders, with `LOCALAPPDATA`/`APPDATA`/`TEMP` redirected.

  Outputs are compared as bytes (Latin-1), along with exit codes, timeouts and missing results.
- **Linux kiosk build:** the full suite (`buildroot-runner -Action Test -Filter '*'`), upstream tests included.
- **Upstream CI on the fork:** the Linux, macOS, MinGW 32/64, VS 32/64 and XP workflows, dispatched on the branch (`gh workflow run`). They had never run on the fork. Failures are compared with upstream's own runs for `997f616e0`.

**Regressions found and fixed (part 22):**
- **A kiosk build without `-kiosk-mode` listed `Z:\SYSTEM\KIOSKLCK.COM`** in every session; the harness found it in the Z: listing. `Kiosk_RegisterDosPrograms` now registers it only in kiosk mode, which is set before DOS init. `KioskUpstreamGateTest.LockProgramIsNotAddedToZOutsideKioskMode` covers it. A live kiosk session still lists the program, engages the lock, and refuses `MOUNT` ("This command is disabled in Kiosk game sessions.").
- **`configure.ac` broke autoconf on hosts without `pkg.m4`.** This hit kiosk and non-kiosk builds alike: upstream CI's MinGW32 lowend and UCRT64 jobs failed with `undefined or overquoted macro: AC_MSG_NOTICE`. Reproduced in WSL by running aclocal with the system macros minus `pkg.m4` (upstream clean, HEAD red, fixed green). `PKG_CHECK_MODULES` is now used only when defined.
- **Non-kiosk code differing from upstream outside any guard**, found by Rule 6:
  - **`floppy.cpp`:** three FDC command conditions were rewritten around a `door_closed` flag. They are upstream's lines again; the kiosk door check now nulls the local `image` in front of them, with the same behaviour.
  - **13 blank lines next to kiosk blocks:** moved inside the guards.
  - **A redundant `#include "config.h"` in `bios.cpp`:** removed; `dosbox.h` includes it first.
- **VS project files:** upstream's UTF-8 BOM was gone from both files, and 17 lines had different line endings (left by the old `add-source.ps1`). The raw numstat against `997f616e0` now equals the `-w --ignore-cr-at-eol` one for every upstream file again.

**Results:**

| Check | Configuration | Result |
|---|---|---|
| Rule 6, `-All` | 29 upstream files | OK (allowlist fully used) |
| Harness: 54 upstream gtests | `Debug SDL2` x64 (kiosk build, no flag) / `Debug` x64 | identical to `997f616e0` (both 54/54 pass) |
| Harness: DOS sessions, leftovers | `Debug SDL2` x64 / `Debug` x64 | identical, nothing left behind (before the fix: `KIOSKLCK.COM` on Z:) |
| Windows builds | `Debug SDL2`, `Debug`, `Release`, `Release SDL2` x64; `Debug` Win32 | clean |
| Kiosk tests | Windows / Linux | 196 / 199, plus upstream's 54 (Linux: 253 in one run) |
| Upstream CI, second run (part 22 commits) | VS 32/64-bit (x64, Win32, ARM64; SDL1 and SDL2), XP workflow (VS XP builds and its MinGW lowend job), MinGW32 lowend | pass |
| | Linux SDL1/SDL2, macOS | builds pass; `Unit testing` fails exactly as upstream's own run for `997f616e0` (Linux: `dosbox-x-sdl1 -tests` aborts; macOS: `stoi: no conversion`). macOS ARM was cancelled by the workflow's cancel-previous step |
| | MinGW32 main job | `setup-msys2`: msys2 no longer has `mingw-w64-i686-nasm`. Upstream reworked this workflow on 2026-11-10 ("Build using backed up build environment"), after the fork point; environment drift |
| | MinGW64 UCRT64 | links fail on `slirp_*` in upstream's `ethernet_slirp.cpp` with msys2's current libslirp (GCC 16.2). Upstream changed this workflow on 2026-11-18 ("UCRT64: Locally build libslirp") and 2026-11-20 ("Install pkg-config"); environment drift |
| Upstream CI, first run (branch = master) | MinGW32 lowend, UCRT64, XP workflow's lowend job | `configure.ac` without `pkg.m4`: fixed above, passing in the second run (UCRT64 then reached the slirp link) |

**PR #30 review (Codex, CodeRabbit), fixed:**
- **Rule 6:**
  - The allowlist was read from the working tree, so an unstaged exception could authorise a staged change. The default allowlist is now read from the index, like the files it covers.
  - Directive-looking lines inside a raw string literal (`R"(...)"`; upstream has one in `output_direct3d11.cpp`) counted as guards, so a fake guard could hide a declaration. Raw strings are now tracked across lines.
  - A configured `diff.external` could print nothing for files that differ. The diff now runs with `--no-ext-diff --no-textconv`, and a failed diff or one with no hunks is an error.
  - The line-ending pairing compared lines case-insensitively, so an allowlisted case-only change was reported as churn.
- **Harness:**
  - A relative `-Out` broke the mount and the gtest XML lookup; it is now resolved to an absolute path.
  - Empty leftover folders were not listed.
  - Outputs were compared case-insensitively; the comparison is now ordinal.
- **Second CodeRabbit pass, fixed:**
  - A commit that only edits the allowlist now rechecks every changed upstream file. Before, withdrawing an exception that an unchanged source still needed passed.
  - A failed changed-file query (e.g. a missing `diff.orderFile`) is an error; before, it checked zero files and passed.
  - The comparison runs with `--inter-hunk-context=0`, so a configured `diff.interHunkContext` no longer shifts reported line numbers.
  - The harness uses literal paths throughout, so an `-Out` containing `[ ]` stays itself. It also compares output bytes without BOM detection.

**Not covered:**
- The XP SDL2 binary (a kiosk build) compiles and links, but it was never started on XP. The kiosk code's Vista+ calls (`GetFinalPathNameByHandleW`, the process attribute list) are looked up with `GetProcAddress`, so they should not stop it loading.
- Behaviour that needs a booted guest's FDC/IDE traffic is covered by the part 16 gate tests only (`KioskUpstreamGateTest.*`), not by the harness.
- macOS and ARM64 were compiled only by CI.

### §9.3: power-loss resilience (part 23)
Implementation plan §9.3: an abrupt power cut during game execution and disk writing; the overlay root and ext4 recover, with zero catalog corruption.

Before this part:
- Unit tests covered the FAT journal (`KioskFatVolumeTest`, `KioskModeBPublicationTest`) and DB transactions (`KioskDbTransactionTest`).
- The appliance had only been powered off once per boot test, on a throwaway copy.
- The catalog was never checked at open. A damaged `catalog.db` meant an empty in-memory library on every boot, with the damaged file left in place.
- If `e2fsck -p` gave up, the data partition stayed unmounted, and the kiosk silently ran on a catalog in the RAM overlay.

**Catalog (`src/kiosk/kiosk_db.*`, `kiosk_main.cpp`):**
- **The check.** A file catalog is checked with `PRAGMA quick_check` right after it opens, before any migration or WAL write.
  - Damage means a problem row, `SQLITE_CORRUPT`, or `SQLITE_NOTADB` on a file that was ours: SQLite's header, a zeroed first page, or a backup beside it. Another file passed to `-kiosk-db` is left alone.
  - A lock or an I/O error is not damage.
  - A connection that fails the check closes without checkpointing, so the damaged file keeps its WAL.
- **The backup.** After a clean open of a catalog that was already there, `VACUUM INTO` writes a unique temporary file. It is fsynced, renamed over `catalog.db.bak`, and the directory is fsynced.
  - First, a `generation` in `kiosk_meta` is bumped and committed.
  - A catalog this open created never becomes the backup.
- **Recovery.** In this order, so a cut at any step leaves the next start a recoverable state:
  1. Stage a snapshot of the backup (through SQLite, from the read transaction that checked it, so rows still in its WAL come too). A backup that is damaged, empty, not a full catalog, or another catalog's (when the catalog's own id can still be read) is moved aside with its sidecars, never overwritten. A backup that can't be checked or copied now means nothing is moved.
  2. Move the catalog aside as `catalog.db.damaged-<UTC>`, then its `-wal`/`-shm`.
  3. Place the staged copy and open it (`RESTORED_BACKUP`), or start a new catalog (`RESET`).
- **Two more cases restore the backup:**
  - A missing catalog beside a backup (a cut mid-recovery, or e2fsck moving it to `lost+found`). Leftover `-wal`/`-shm` files are moved aside first, so they are never replayed onto the copy.
  - A sound catalog whose generation is below its backup's: one that lost its WAL, or an empty file.
- **Toasts:** "Library restored from the last backup; recent changes may be lost.", or a reset notice.

**Data partition (`kiosk-data-prepare.sh`, `kiosk_host.*`):**
- **`e2fsck -p` exit 4 or more:** with uncorrected errors only (bit 4, without 8/16/32/128), the script runs one `e2fsck -fy`. It then mounts the partition and writes `/run/kiosk-data-repaired`. The kiosk says "Data partition repaired after damage; some files may be lost.", once per boot (marker in the session runtime directory).
- **Still unusable:** the reason goes to `/run/kiosk-data-unavailable`, and the kiosk says "Data partition unavailable (<reason>); nothing will be saved."
- Corrected here: exit 2/3 never rebooted; the old note said they did.

**Test (`contrib/kiosk/buildroot/qemu-powercut-test.sh`, `buildroot-runner -Action PowerCutTest`; shared `qemu-lib.sh`):**
- **Seeding.** One disk is used throughout. A first boot creates the catalog. The host then seeds an Integrated DOS item that boots itself: `GAME.BAT` copies 1 MiB twice and appends to `LOG.TXT`, forever.
- **The cuts.** Ten power cuts (QEMU monitor `quit`) at 8 to 150 s, then a final boot.
- **After each cut:**
  - `e2fsck -fp` (the boot check, forced) must need nothing beyond the journal replay and routine fixes;
  - the catalog must pass `integrity_check` and keep the seeded rows, with no catalog set aside or restored;
  - the play count must never fall;
  - the serial log must show no panic or trap, and a passing check before the mount.
- **Two more steps:** a catalog damaged on the partition, and a damaged partition (a broken extent header with the error state set, which `e2fsck -p` refuses). Both must recover.
- **`qemu-boot-test.sh`** now also fails if its own hard power-off leaves `e2fsck -fp` exiting 4 or more.

**Results (TCG, Buildroot image of this part):**

| Cut | 8 s | 15 s | 25 s | 35 s | 45 s | 60 s | 75 s | 90 s | 120 s | 150 s |
|---|---|---|---|---|---|---|---|---|---|---|
| Reached | data mounted | launch | launch | launch | launch | writing | writing | writing | writing | writing |
| `e2fsck -fp` | 0 | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 |
| Catalog | ok | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| Play count | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 |
| `LOG.TXT` lines | 0 | 0 | 0 | 0 | 0 | 1,219 | 2,510 | 5,056 | 8,735 | 13,716 |

- **Final boot:** launched again (10 plays); `LOG.TXT` reached 19,950 lines. An earlier run, before the second review's fixes, gave the same picture.
- **Damaged catalog:** restored from the backup, with the seeded rows intact.
- **Damaged partition:** repaired by `-fy`, mounted, announced, catalog intact.
- **Overall:** no cut needed more than a journal replay, and no catalog was damaged, restored or lost.

**Unit tests:**
- **`KioskCatalogRecoveryTest.*`** (20; the PR review added the last six below):
  - the backup is taken only from an existing catalog;
  - damaged → restored;
  - missing → restored, including when the directory sync that confirms the rename fails;
  - a hot WAL moves aside with its file;
  - older than the backup → restored;
  - empty file → restored;
  - a missing catalog's leftover WAL is not replayed;
  - zeroed header with no backup → reset;
  - no backup → reset;
  - damaged backup kept aside;
  - a backup that can't be checked → nothing moved;
  - a file that isn't a catalog is left alone;
  - no backup for memory, read-only or fallback catalogs;
  - announced once;
  - a missing catalog's orphan WAL with no backup is kept, and the reset is announced;
  - a backup that cannot be read now is not overwritten;
  - another catalog's backup (different `catalog_id`) is set aside, not restored;
  - a backup from a newer schema is neither restored nor overwritten;
  - a 0-byte catalog with nothing left over starts silently;
  - (POSIX) the backup and a restored copy are no more readable than the catalog, and a read-only backup still restores.
- **`KioskHostTest.ApplianceDataNotice*`, `DataPartitionRepairIsAnnouncedOncePerBoot`** (the repair is marked announced only when the UI takes the toast).
- **`KioskToastQueueTest.ClaimTravelsWithItsToast`.**
- **Third review round:** `BackupWithoutTheCatalogTablesIsNotRestored`, `RestoreIncludesTheBackupsWal`, `LeftoverRollbackJournalIsSetAside`, `InterruptedRecoveryIsStillAnnounced`, `DamagedCatalogDoesNotTakeAnotherCatalogsBackup`.
- **Fourth review round:** `RecoveryThatCannotBeRecordedMovesNothing`, `UnsyncedRecoveryMarkerWaitsForTheNextStart`, `OlderCatalogKeepsItsBackupWhenRecoveryCannotBeRecorded`, `BackupMissingATableOfItsVersionIsNotRestored`.
- **Fifth review round:** `ExistingRecoveryMarkerIsSyncedBeforeItIsTrusted`, `MalformedGenerationDoesNotReplaceTheCatalog`, `RefreshKeepsTheOldBackupsWalWhenItCannotFoldIt`, `RefreshFoldsOrSetsAsideTheOldBackupsSidecars`, `BackupThatCannotMoveKeepsItsWal` (Windows only).
- **Sixth review round:** `BackupWithAMalformedGenerationIsKept`, `GenerationStopsAtItsLargestReadableValue`, `InterruptedSetAsideFinishesUnderTheSameName`, `StaleSetAsideRecordIsDropped`, `KioskToastQueueTest.AFullQueueKeepsAToastWithAClaim`; `MalformedGenerationDoesNotReplaceTheCatalog` also covers an embedded NUL; `UnconfirmedRestoreStillKeepsTheBackup` is now `UnconfirmedRestoreStillLeavesAGoodBackup` (the backup is refreshed from the restored copy).
- **Totals:** 238 on Windows, 241 on Linux.

**Reviews (code-reviewer, twice).** Fixed:
- an interrupted or failed recovery could let the next start replace the good backup with an empty or older catalog;
- a restore that failed for a passing reason became a reset;
- the QEMU fsck checks could not fail, because `-fy` ran before the check;
- `NOTADB` moved any `-kiosk-db` file aside;
- the check ran after migration writes;
- a lock or I/O error counted as damage;
- the temporary backup name was fixed;
- `-fy` also ran after operational errors;
- a test library variable clobbered the test's loop counter;
- a leftover WAL was replayed onto a restored copy;
- the damaged file's WAL was checkpointed away by the failed check's close.

**PR #31 review (13 threads).** Fixed:
- a backup is inspected in one read transaction (`InspectBackup`: absent, usable, damaged, not a catalog, newer, unreadable), and only a usable one with the same `catalog_id` is compared by generation or restored;
- an unreadable or newer-schema backup is kept as it is; a damaged, foreign or non-catalog one is set aside, never overwritten (a damaged catalog is checked against its backup's `catalog_id` only when its own id can still be read; otherwise any usable backup at its path is restored);
- a missing (or 0-byte) catalog's orphan `-wal`/`-shm` are kept aside even with no backup, and the reset is announced ("Library file was missing"); sidecars are recorded apart from a damaged main file;
- copies of the catalog (backup, staging, restore) take its permission bits on POSIX, with owner read/write;
- macOS syncs with `F_FULLFSYNC`;
- the data-repair notice is marked announced only when the UI takes the toast, and the marker is claimed exclusively;
- the power-cut test fails a cycle whose VM had already stopped before the cut, and a `LOG.TXT` that lost lines already on disk;
- the user guide no longer promises "at most the last few seconds".

Re-verified after the fixes: 218 Windows and 222 Linux Kiosk tests; BootTest; PowerCutTest PASS again (10 cuts, `e2fsck -fp` 0 or 1, play counts 0→9, `LOG.TXT` 1281 → 13652 lines across the cuts with no decrease, 20008 at the final boot; catalog restore and partition repair passed).

**PR #31 second round (5 follow-ups).** Fixed:
- a toast with a claim (the repair notice) is claimed as it is first displayed, not as it is queued, and is shown only if the claim succeeds; the claim travels in the queue entry, so a dropped toast takes its claim with it;
- `F_FULLFSYNC` falls back to `fsync` only where it is unsupported (`ENOTSUP`, `EINVAL`, `ENOTTY`);
- a copy of the catalog is created owner-only and keeps group read only when its group is the catalog's (`fchown` when needed);
- `ql_power_off` treats a QEMU that stopped on its own between the monitor connect and `quit` as no cut.

Re-verified: 219 Windows and 223 Linux Kiosk tests; BootTest; PowerCutTest PASS (`LOG.TXT` 1284 → 13841 lines across the cuts, 20080 at the final boot).

**PR #31 third round (12 threads and one follow-up).** Fixed:
- a backup is restored from a snapshot SQLite takes in the read transaction that passed the checks (rows in the backup's `-wal` included), and only if it has a catalog id and the catalog tables;
- a backup is set aside together with its `-wal`/`-shm`/`-journal`; a refreshed backup never inherits the old one's `-wal`;
- a leftover rollback `-journal` of a lost catalog is moved aside like its WAL, not replayed onto the restored copy;
- a damaged catalog whose id can be read does not take another catalog's backup; a catalog whose generation cannot be read is neither replaced nor backed up;
- a durable `<catalog>.recovering` marker lets the next start finish, and announce, a recovery cut short while the catalog was missing;
- the empty-catalog test reads metadata only (a FIFO at the path no longer blocks the open); a failed text conversion of `catalog_id` is an error, not an empty id;
- the repair toast is claimed only when a frame draws it (a toast replaced before it is drawn stays unclaimed); the test uses its own marker path (`DOSBOX_KIOSK_DATA_REPAIR_MARKER`);
- the boot test fails when its power cut found QEMU already stopped, and `ql_power_off` decides a fallback cut by the kill's result.

Re-verified: 224 Windows and 228 Linux Kiosk tests; BootTest (with the new cut check); PowerCutTest PASS (`LOG.TXT` 1238 → 13640 lines across the cuts, 19713 at the final boot; catalog restore and partition repair passed).

**PR #31 fourth round (4 follow-ups).** Fixed:
- a recovery whose `<catalog>.recovering` marker cannot be written (or its directory sync fails) moves nothing: a damaged or missing catalog falls back to memory for that session, and a catalog older than its backup opens as it is without overwriting the newer backup;
- a backup must have every table of its schema version (v3 adds `kiosk_publications`); a table query that fails leaves the backup unreadable (nothing moves) instead of not-a-catalog;
- `ReadMetaValue` returns the SQLite error itself, and a NULL text conversion with `SQLITE_NOMEM` on the connection is an error even when the value then reads as NULL; the catalog's own generation is read the same way (code-reviewer), so a failed read can no longer make a current catalog look older than its backup;
- the repair-notice test uses per-process paths, since Windows session file names carry no process id.

Re-verified: 228 Windows and 232 Linux Kiosk tests (286 with upstream's); upstream footprint; legacy build; smoke run. The changes are in catalog recovery only, so the appliance tests were not re-run.

**PR #31 fifth round (8 threads).** Fixed:
- a recovery marker left by an earlier start is synced before it is trusted;
- a catalog older than its backup stays open while the backup is staged; if the copy cannot be made (a full disk), the catalog stays in use and the newer backup is kept;
- `quick_check` text that cannot be converted is an error, not damage;
- a malformed stored generation reads as unreadable (-1), never as 0, for the catalog and its backup;
- a backup whose main file cannot be set aside gets back the sidecars already moved;
- a backup refresh first folds the old backup's WAL into it (`journal_mode = DELETE`), and skips the refresh if it cannot, so the old backup stays complete; a `-shm` is never removed (another connection may have it mapped), and leftovers of a backup that is gone are set aside rather than blocking every later backup (code-reviewer);
- a sound older catalog that cannot be moved aside is reopened as it is, not dropped for memory (code-reviewer);
- the repair toast is not claimed on the frame where ImGui creates, and hides, its window;
- the repair test also isolates `DOSBOX_KIOSK_DATA_STATUS`.

Re-verified: 233 Windows and 236 Linux Kiosk tests (290 with upstream's); legacy build; smoke run; upstream footprint. No staging-failure hook exists, so keeping the older catalog open when staging fails is covered only through the marker-failure test, which takes the same branch.

**PR #31 sixth round (5 threads, 3 follow-ups).** Fixed:
- a stored generation is read in full (an embedded NUL no longer truncates it to a number); an unreadable catalog generation leaves both files as they are, and a malformed backup generation (every backup is written with a valid one) sets the backup aside with its rows, so it is never restored over the catalog and backups do not stop (code-reviewer);
- generations stop at their largest readable value (18 digits): a refresh never writes one the next open would reject;
- setting a backup aside records its archive name durably (`<bak>.setting-aside`) before anything moves; if the move can neither finish nor be undone, the record stays (until nothing of the backup is under that name), the backup is not read as one meanwhile, and the next start moves the rest to the same name; a stale record whose archive already exists is dropped, never followed (code-reviewer);
- a full toast queue drops its oldest ordinary toast, never one with a claim (the repair notice); if every waiting toast has a claim, an ordinary newcomer is the one dropped;
- tests: the toast window's visibility on its measuring and drawing frames, and a failed claim never drawn; the orphan archive is cleaned up.

Re-verified: 238 Windows and 241 Linux Kiosk tests (295 with upstream's); legacy build; smoke run; upstream footprint.

**Limits:**
- Killing QEMU loses the guest's page cache and its writes in flight, but not a disk's own volatile write cache. Real hardware with a lying write cache is untested.
- Temporary files left by a cut mid-backup (`catalog.db.bak.tmp-*`, `catalog.db.restore-*`) are not cleaned up yet; the power-cut test reports them.
- `quick_check` does not compare indexes with their tables, and a torn page that is still structurally valid is undetectable without page checksums. One backup generation is kept.
- A desktop catalog shared by two kiosk processes is not handled.

### §9.1 and §9.2: end-to-end validation (part 24)
Implementation plan §9.1: cold boot, 30 s countdown, cancel, New Machine Wizard (386DX), MS-DOS 6.22 three-disk install with the F12+D caddy, GOG import, crawler indexing. §9.2: DOS and Win9x titles launched from the carousel, a clean return when they exit, and a machine boot to a clean prompt or desktop without hooks.

Before this part:
- Only steps 1+ and 3c were recorded as verified live.
- No guest OS had been installed through the kiosk, and no Win9x launch or guest-to-hub return had been run.
- No test boots a guest: the unit tests check synthesized text.

**Method.**
- **Windows desktop build** (`Debug SDL2`), driven as a user would: a scratch data root (`LOCALAPPDATA` pointed at a sandbox, so the real `%LOCALAPPDATA%\DOSBox-Kiosk` was never touched), window screenshots (`PrintWindow`), clicks, and scancode-level keys (`keybd_event`; text typed with `SendKeys` reaches ImGui fields but not the guest). Each step: screenshot, act, then check the `LOG: KIOSK:` lines and the catalog. Processes were stopped by PID only. The driver script is not committed.
- **Media**, used from copies, never committed:
  - MS-DOS 6.22: three 1.44 MB disks.
  - Windows 95 OSR2: a bootable ISO that boots through a floppy-emulation El Torito image.
  - Eye of the Beholder: a GOG `setup_*.exe`; `innoextract` was on `PATH`.
  - Indiana Jones and the Fate of Atlantis: a Steam `.zip`.
- **Appliance (QEMU, TCG):** `contrib/kiosk/buildroot/qemu-firstrun-test.sh` (`buildroot-runner -Action FirstRunTest`) covers what needs no media or mouse:
  - a first boot on an empty data partition, a screenshot during the countdown, Shift through QEMU's monitor (`sendkey`), and a screenshot of the hub;
  - a seeded title (`GAME.BAT` writes `DONE.TXT` and exits) that must return to the hub.
  - `qemu-lib.sh` gained `ql_monitor` and `ql_screendump`.

**Results (Windows desktop build).**
- **§9.1:**
  - **Countdown:** it shows 30 s. Left alone, it boots Default DOSBox-X to `Z:\>`, and `EXIT` relaunches into the hub. A key press cancels it, and the cancel is logged.
  - **Wizard:** 386DX, MS-DOS 6.22, a 250 MB blank disk and Disk 1 bound to A:. **Create & Boot Now** boots Setup from A:.
  - **Install:**
    - Setup partitions the disk, restarts from A:, formats, and copies Disk 1. Disks 2 and 3 go in from the overlay's **[+] Global Media / USB** drawer, with DSKCHG each time (fix 4). The wizard binds only Disk 1.
    - Quitting to the hub mid-install and booting the machine again resumes Setup.
    - After ejecting A: at "Remove disks", the restart boots MS-DOS from C:, and the machine is marked installed (fix 5).
  - **GOG import:** Eye of the Beholder's `.exe` went into the MS-DOS disk (Mode B, `C:\GAMES\EYEOFTHE`), and the Atlantis zip became a container (Mode A).
  - **Scan:** it finds Eye of the Beholder and counts it as the import's duplicate (fix 7). MS-DOS's own utilities are skipped.
- **§9.2:**
  - **Eye of the Beholder from the carousel:** MS-DOS boots, `KIOSKGO.BAT` runs `START.EXE`, and choosing **Exit** runs `KIOSKEXT.COM`. APM powers the guest off, the kiosk relaunches into the carousel, and the play count is 1.
  - **Atlantis (container):** the kiosk side works (C: mounted, Z: locked, game started). The game stops with "Unable to find 'ATLANTIS.000'" (see Findings); the overlay's **Quit to Kiosk Hub** returns.
  - **A `.BAT` title** (seeded): it returns to the hub (fix 10).
  - **MS-DOS machine boot:** a clean `C:\>`. A machine-only boot leaves `AUTOEXEC.BAT` as it was (fix 2). The hook a title launch adds is `@`-prefixed, so it never echoes. `B:\KIOSKEXT` returns to the hub.
  - **Windows 95:**
    - Created with the wizard: Pentium MMX, Windows 95 OSR 2.5, a 1 GB blank disk, and the ISO on D:.
    - Setup boots from the CD (fix 8). It used FAT32 ("large disk support"), took the CD key, copied the files, and restarted to the desktop.
    - The scan indexed 30 Start-menu shortcuts. **Notepad** launched from **Applications** starts Windows with Notepad open (`WIN.COM NOTEPAD.EXE` from `AUTOEXEC.BAT`).
    - Closing Notepad leaves Windows on its desktop (see Findings). **Start → Shut Down** powers off through APM and returns to the hub.
    - A machine boot reaches a clean desktop. A restart with the CD still in D: boots Windows from C: (fix 9).

**Defects found and fixed (each with a failing test first):**
1. **The APM version was ignored.** Archetypes wrote `apmversion`, which DOSBox-X does not have; the `[cpu]` setting is `apmbios version` (`archetypes.cpp`).
2. **A machine-only boot changed the guest disk.** It installed the `AUTOEXEC.BAT` hook, and the hook's `REM`/`IF` lines echoed at every boot of a guest without `@ECHO OFF` (Win9x). Now only a title launch installs the hook. Its lines are `@`-prefixed, and a hook written by an older build is upgraded in place, never doubled (`boot_injector.cpp`, `kiosk_main.cpp`).
3. **The first-run countdown promised a C: drive** ("Integrated DOS Shell with C: Drive") that is not mounted (`view_watchdog.cpp`).
4. **The overlay's media drawer had no height at 720×400.** The shelf kept a fixed 215 px, so Setup's later disks could not be picked. The shelf now takes half of the space left (`RuntimeOverlay::ShelfHeightWithPoolDrawer`).
5. **Setup's restart put the ejected Disk 1 back.**
   - MS-DOS Setup restarts with a `JMP F000:FFF0`, and so does Ctrl+Alt+Del under MS-DOS. In a booted guest that reset runs through the BIOS POST into a new DOS kernel boot, which never reaches sdlmain's `reboot_machine` branch, so the launch's `[autoexec]` mounted Disk 1 and booted A: again.
   - Now a guest OS boot arms a rebuild that the next DOS kernel boot performs (VM events `GUEST_OS_BOOT`/`DOS_BOOT`, `Kiosk_InstallRebootHooks`).
   - The sdlmain reboot block became one call, `Kiosk_PrepareInSessionReboot`.
6. **The rebuilt `[autoexec]` printed `Bad command or filename - "#"`.** It goes straight to the shell, not through the config parser that drops comments; comment and blank lines are now dropped (`BuildInSessionRebootAutoexec`).
7. **A scan duplicated a Mode B import.** The import launches `START.EXE`; the scan picked `EOB.EXE` in the same folder and filed "Eyeofthe". A GOG/Steam import now owns its own folder; subfolders stay scannable, so a compilation imported as one launcher keeps its other games (`ImageCrawler::ScanAndCatalogMachine`).
8. **A Windows 95/98 CD could not boot.** `BOOT -el-torito D:` boots no-emulation images only ("Unable to locate bootable section"). The kiosk now reads the ISO's boot catalog (`MediaInspector::ReadElToritoBootMediaType`); a floppy-emulation image boots with `IMGMOUNT A -bootcd D` and `BOOT -l a` (`AutoexecInputs::cd_boot_floppy_emulation`).
9. **A CD installer's last restart started Setup again.**
   - The El Torito image in A: is invisible to the media bridge and cannot be ejected. With the CD in D: and the OS not yet marked installed, every reboot booted the CD.
   - Now, once the disk holds a DOS/Windows system file (`IO.SYS`, `KERNEL.SYS`, `IBMBIO.COM`), a CD left in D: boots C:, and the machine is marked installed. While mounted, the disk is read through the emulator's own drive, because DOSBox-X holds the image file without sharing on Windows: the old MBR file read had failed silently.
   - A reboot to C: in a session that began as an installer boot also mounts the idle dispatch floppy on B:. With B: empty, a hooked `AUTOEXEC.BAT` stopped at "General failure reading drive B / Abort, Retry, Fail?".
10. **A title launched through a `.BAT` never returned.** DOS chains to a batch file run from another one, so the `EXIT` (Integrated DOS) or `B:\KIOSKEXT.COM` (`KIOSKGO.BAT`) after it never ran. Batch titles, and bare names that may resolve to one, are now `CALL`ed.

**Review (code-reviewer), fixed:**
- **Disk lookup:** the mounted-disk lookup compared names byte for byte. A case, slash or read-only-prefix difference would have fallen back to the locked file and brought back the Setup loop. `KioskMediaBridge::FindMountedHardDisk` now compares paths as the bridge's other lookups do, which also keeps `imageDiskList` out of `kiosk_main.cpp`.
- **Which CD is inspected:** the El Torito check read the first D: binding as stored. It now reads the one the synthesizer boots: the lowest `slot_order`, without rejected USB media.
- **Ownership rule:** narrowed to GOG/Steam imports and their own folder (fix 7).
- **`CALL`:** now also used for a bare executable name (fix 10).
- **`qemu-firstrun-test.sh`:** an empty count no longer aborts it under `set -e`.

Kept:
- Raw `.bin`/`.cue` CD images are not read for El Torito (cooked `.iso` only); such an installer keeps `BOOT -el-torito`.
- A disk that already holds DOS before a Windows CD install boots C: on Setup's first restart.

**PR #32 review (CodeRabbit), fixed:**
- **Installed OS:** a boot signature alone no longer marks a machine installed. A disk that is partitioned but not formatted, rebooted with the installer ejected, still boots C: that once, but the next launch still offers the installer. Only an OS loader in the root of the disk's first FAT volume counts: `IO.SYS`, `KERNEL.SYS`, `IBMBIO.COM`, `NTLDR` or `OS2LDR` (the last two added after code-reviewer noted that an NT or OS/2 install would otherwise go back to Setup at every launch). An OS outside that (NTFS, a second partition) is not detected and there is no "mark installed" control; unbinding the installer media is the way out.
- **El Torito CD choice:** a D: path the synthesizer refuses (`%`, quotes, control characters) no longer decides how the CD boots.
- **Hook upgrade on a full disk:** the `@` upgrade adds two bytes. When it cannot be written (no free cluster), the old hook is kept and the launch goes on; a failed commit still cancels it.
- **Overlay at 720x400:** with the drawer open, the drive cards stay in one row that scrolls sideways, so a fourth card (E:) no longer leaves the drawer no height. The selected caddy card scrolls into view, so its label shows in the shorter shelf; second round: it scrolls again when a narrower window moves it to another row.
- **Test scripts:** FirstRunTest deletes only its own outputs, reports an output that will not copy, rejects `KEY_EVERY=0` (an endless loop), counts an unreadable serial log as a failure, and treats the monitor closing before its prompt as a failure.
- **Docs:** Windows 98's CD folder is `D:\WIN98`.

**Unit tests (new):**
- `KioskArchetypeTest.ApmVersionUsesTheDosboxSettingName`
- `KioskBootInjectorTest.AutoexecHookLinesDoNotEchoAndOldHooksAreUpgraded`
- `KioskBootInjectorTest.BatchTitlesAreCalledSoTheReturnRuns`
- `KioskWatchdogTest.FirstRunPreviewDoesNotPromiseACDrive`
- `KioskRuntimeOverlayLayoutTest.PoolDrawerKeepsRoomInASmallWindow`
- `KioskRebootTest.DosKernelBootAfterAGuestBootRebuildsAutoexecFromLiveDrives`
- `KioskRebootTest.CdInstallerRebootBootsTheHddOnceItHoldsAnOs`
- `KioskCrawlerTest.ScanLeavesAnImportedTitlesFolderToTheImport`
- `KioskDiskCaddyTest.MediaInspectorReadsElToritoBootMediaType`
- PR #32 review: `KioskBootInjectorTest.AHookUpgradeThatDoesNotFitKeepsTheOldHook`, `KioskRuntimeOverlayLayoutTest.DriveCardsStayInOneRowWhileThePoolDrawerIsOpen`, `KioskRuntimeOverlayLayoutTest.SelectedCaddyCardScrollsItsLabelIntoView`, `KioskRuntimeOverlayLayoutTest.SelectedCardThatMovesToAnotherRowScrollsIntoView`

Extended: `RealHddMachineOnlyBootMountsIdleDispatchVolumeWithoutKioskGoBat` (the guest `AUTOEXEC.BAT` is unchanged) and `InSessionRebootRespectsEjectedInstallerFloppyAndMarksOsInstalled` (no comment lines; idle floppy on B:). In the PR #32 review: `CdInstallerRebootBootsTheHddOnceItHoldsAnOs` (a signature-only disk is not marked installed) and `MediaInspectorReadsElToritoBootMediaType` (an unsafe D: path is skipped); the two reboot tests that marked a signature-only disk installed now use a disk holding `IO.SYS`.

**Results (QEMU appliance, TCG, Buildroot image of this part):**
- **FirstRunTest passes.**
  - First boot on an empty data partition: the catalog is created, the countdown is cancelled by Shift from QEMU's monitor, and it never expires. The hub is shown.
  - Seeded title: `GAME.BAT` (now `CALL`ed) wrote `DONE.TXT`, the session ended with `SHELL_EXIT`, and `execv` relaunched into the hub with `--kiosk-skip-countdown`. The play count is 1, there was no wrapper restart, and no panic or trap occurred.
- **First version of the test:** three presses at 50–62 s came before or after the countdown, which TCG had moved, so the test now presses Shift every 3 s from 20 s to 110 s.
- **BootTest passes on the final image.**
- **PowerCutTest was not rerun:** nothing in storage, the catalog or the data-partition scripts changed, and `qemu-lib.sh` only gained functions.

**Findings, not fixed:**
- **No automatic return when a Win9x title exits.** `KIOSKGO.BAT` starts Windows with the program (`WIN.COM <exe>`), and when the program closes Windows stays on its desktop; only **Start → Shut Down** (APM) or the overlay returns. Despite its name, `WIN9X_RUNONCE_HOOK` writes no RunOnce entry. Deferred by the user to its own part (Backlog).
- **The Windows 95 CD install asks for the CD during the first boot.** Windows has no real-mode CD driver at that point, and the IDE CD driver comes later in hardware setup, so several "Insert disk" prompts appeared. Skipping or cancelling them worked, and `D:\WIN95` worked once Windows had its CD driver. The schema's `WIN9X_CAB_PRECOPY` install strategy (copy `\WIN95` to the disk before Setup) is not implemented; it is now in the Backlog for a later part.
- **The El Torito boot image in A: is invisible to the overlay** (A: shows empty) and cannot be ejected, so Windows 95 Setup warns "remove all disks from floppy disk drives". The restart works anyway (fix 9).
- **The Steam release of Atlantis embeds `ATLANTIS.000` in its Windows wrapper `.exe`.** The import succeeds but the game cannot start. The import's title comes from the archive's file name.
- **`innoextract` is not in the appliance image**, so a GOG `.exe` import cannot work there (§9.5).
- **Scanning is manual.** It does not run after an install or a Mode B import.
- **A hooked `AUTOEXEC.BAT` stops on an empty B:.** Booted where B: exists but is empty (outside the kiosk, or a real PC with two floppy drives), it stops at "General failure reading drive B". Inside the kiosk, B: now holds a dispatch floppy whenever C: boots, unless writing the idle dispatch image fails at the reboot (logged as "Could not build the idle dispatch floppy"); then B: is empty and the same stop can happen.
- **Cosmetic:** a long machine name runs under the overlay's View combo, and dispatch floppy files are dated 1980.
- **The Windows relaunch loses its log.** The process relaunched after a session does not inherit the redirected stdout/stderr, so its log was not captured.

**Verified:**
- 247 Windows and 250 Linux Kiosk tests (304 on Linux with upstream's 54); after the PR #32 review, 250 and 253 (307); after its second round, 251 and 254 (308).
- `Debug SDL2` and legacy `Debug` builds, and the smoke run.
- `upstream-footprint.ps1 -All`, and the baseline-vs-HEAD harness (`Debug SDL2` and `Debug`): no differences.
- Appliance Build, BootTest and FirstRunTest.

**Not covered:** the MS-DOS and Windows 95 installs on the appliance (keyboard-only ImGui under TCG was not worth it), Windows 98, Windows 3.x, and the dynamic CPU core on hardware.

### Backlog: functional bugs found during testing (outside the hardening refactor)
Not part of steps 3–7; fix on their own `fix/` branch once the refactor PRs have merged.

- **Software scan files every DOS program as a game** (found testing PR #10, 2026-11-30).
  - *Cause:* the DOS tree walker in `ImageCrawler::ScanDiskImage` (`image_crawler.cpp` ~1867) sets `item_type = "GAME"` for every DOS binary without a `software_signatures` match; only Win16/Win32 binaries default to `APPLICATION`. The seeded signatures are the five `IGNORE_SYSTEM` extenders, so in practice WordPerfect, Lotus 1-2-3, Norton Commander, Turbo Pascal etc. all land under Games.
  - Win9x `.LNK` discovery always says `APPLICATION` (even under a Start Menu "Games" folder); Win3.1 `.GRP` discovery says `GAME` only when the group title contains "GAME".
  - A rescan never changes an existing item's `item_type` (duplicates are skipped), and there is no UI to change it, so a wrong guess is permanent today.
  - *Proposed fix:*
    1. Classify unsigned DOS candidates by a known-application executable list (`WP.EXE`, `123.EXE`, `NC.EXE`, `TURBO.EXE`, `QBASIC.EXE`, `DPAINT.EXE`, …), then by the nearest matching folder name walking up from the executable (`UTILS`, `APPS`, `TOOLS`, `WP51`, `LOTUS`, `NC` → application; `GAMES`, `SIERRA` → game); otherwise keep today's DOS→game / Windows→application default. Consider the `.LNK` Start Menu folder the same way.
    2. Add "Move to Applications" / "Move to Games" to the catalog item context menu (`UpdateCatalogItem`); rescans already preserve it.
    3. Tests: classification table (exe name, folder precedence, defaults) and the manual move surviving a rescan.
- **A Win9x title does not return to the carousel when it exits** (found in part 24, 2026-12-11; deferred by the user to its own part).
  - *Cause:* `KIOSKGO.BAT` starts Windows with the program (`C:\WINDOWS\WIN.COM <exe>`). When the program closes, Windows stays on its desktop, and `B:\KIOSKEXT.COM` never runs because `WIN.COM` returns to DOS only after Windows shuts down. Despite its name, `WIN9X_RUNONCE_HOOK` writes no RunOnce entry, and `C:\WINDOWS` is hard-coded.
  - *Today:* **Start → Shut Down** (APM, trapped) or `F12+D` → **Quit to Kiosk Hub** returns.
  - *Direction:* a guest-side launcher that runs the program, waits for it, then shuts Windows down through APM, placed through the FAT layer as a StartUp-folder entry or a RunOnce registry value. Tests: synthesis, plus a live Windows 95 run.
- **The Win9x pre-copy install strategy is not implemented** (found in part 24, 2026-12-11; planned for a later part).
  - *Cause:* `os_distributions` seeds `WIN95_OSR2` and `WIN98_SE` with `install_strategy = 'WIN9X_CAB_PRECOPY'`, but nothing reads `install_strategy`. Every CD install runs as a bootable CD install, so Windows' source path is the CD. During the first boot Windows has no CD driver yet, and it asks for the CD several times. In part 24 the prompts could be skipped, and the install finished.
  - *Proposed fix:*
    1. Make the New Machine Wizard follow `install_strategy`. For `WIN9X_CAB_PRECOPY`, after the hard disk is created and formatted, copy the CD's setup folder (`\WIN95` or `\WIN98`, found by its `.CAB` files) to `C:\WIN9X` through the FAT layer. The CD is read through the ISO reader, and the copy runs on the job worker with progress.
    2. Run Setup from the hard disk (`C:\WIN9X\SETUP.EXE`), so Windows records `C:\WIN9X` as its source path and later driver installs find the files without the CD. Decide before building between two ways to start it: the integrated DOS shell with the disk mounted as C:, or a boot floppy that leaves C: readable. Check which one Windows 95 OSR2 and 98 SE Setup accept.
    3. Keep the CD bound in D: as a fallback, and drop the El Torito floppy boot for this strategy.
    4. Check that the FAT layer can write enough FAT32 for the recommended disk sizes (1 GB and 2 GB), or fall back to FAT16 under 2 GB.
    5. Tests: the strategy chooses the install path; the copy finds the setup folder on a test ISO and preserves the folder tree; the synthesized Setup command; then a live Windows 95 OSR2 install that shows no CD prompt during the first boot.

## 5. Known limitations and open risks

- **Not verified on hardware:** a real guest using the dynamic CPU core (the case the deferred shutdown exists for), and the Buildroot appliance (booted in QEMU only, step 6a).
- **8.3 names:** the FAT writer adds `~N` only on a collision, so "Ultima Underworld" becomes `ULTIMAUN`, not the Windows-style `ULTIMA~1`. This matches the old importer.
- **Debugger:** in `C_DEBUG` builds a posted guest-shutdown request is raised only after the debugger returns control.
- **Refused launches:** an imported game whose fields contain `%`, `|`, `<`, `>`, `&` or control characters is refused with a message.
- **Z: lock scope:** the lock covers only `INTEGRATED_DOS` catalog launches; a deliberate machine-only DOS prompt is unlocked.

## 6. Working method (keep doing this)

- One step (or sub-step) per commit, on a phase branch. Follow AGENTS.md §5.
- **Verify every commit:**
  - `build.ps1` for `Debug SDL2` and legacy `Debug` x64;
  - `test-kiosk.ps1 -Tests -TestFilter "Kiosk*"`;
  - the `test-kiosk.ps1` smoke test.
- **Live-test guest-visible behaviour, not just synthesized strings.** The Z:\ lock bug passed every unit test.
  - Seed a kiosk DB with an INTEGRATED_DOS machine plus an item, and set `kiosk_config.default_boot_action='SPECIFIC_ITEM'` and `boot_timeout_sec=0`.
  - Run `dosbox-x -kiosk-mode -kiosk-db <db> -fastlaunch -time-limit 20` and grep the `LOG: KIOSK:` lines.
  - `-c` commands are ignored in kiosk mode, and `IF EXIST X:\NUL` is always true. Probe drives with `DIR X:\ > C:\OUT.TXT` instead.
- Run the `code-reviewer` agent before committing, then work the CodeRabbit/Codex threads with the `github-pr-review` scripts (Windows PowerShell 5.1 or `pwsh`).
- Edit CRLF files with the Edit tool or Python (`rb`/`wb`). Never use `sed -i` (Git Bash converts the file to LF). Register new files with `add-source.ps1` (insert-only since part 20); check `git diff --numstat` shows additions only.
