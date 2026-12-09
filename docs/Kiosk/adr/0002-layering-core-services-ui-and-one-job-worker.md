# Core, services and UI in one direction, with one job worker

**Status:** accepted, Phase 9 steps 3a–3d (PRs #8–#17)

By Phase 8 the catalog database called into the UI to invalidate caches, the USB bridge showed toasts and ejected drives through UI code, the carousel started its own import thread, and the USB bridge started a new thread on every 500 ms poll. Lifecycle states could be set from anywhere. We fixed the dependency direction as `host → db → services → ui`, made `KioskCore` own the core subsystems, and run all background work (imports, software scans) on one job worker. The UI learns about changes by polling generation counters and draining a thread-safe notice queue; the core never includes a `ui/` header.

## Considered options

The step 3 record describes what replaced what, not which alternatives were weighed. All three options below are *reconstructed* for this record.

- **Observer callbacks from the database to the UI.** Rejected: the callbacks ran on whatever thread wrote (the import worker, the USB scan), and ImGui is not thread-safe. Polling `GetChangeGeneration()` / `GetConfigGeneration()` once per frame costs nothing and keeps all UI work on the UI thread.
- **A thread per job, or a thread pool.** Rejected: jobs write to one SQLite catalog and to user disk images under exclusive locks, so running them in parallel buys little and adds lock ordering problems. One worker running jobs in submission order makes shutdown simple: MUST_FINISH jobs (imports) complete, DROPPABLE jobs (scans) are dropped.
- **Keep the singletons and only remove the UI includes.** Rejected: tests could not build an isolated core, and construction order decided destruction order by accident.

## Consequences

- `KioskCore` holds the database, job worker, library service, boot injector and USB bridge by value. Its destructor stops the USB scan thread and joins the worker before any member is destroyed, so a running job never outlives the database it writes to. `KioskManager` and `KioskUI` take a `KioskContext` (references), so tests build a private core on `:memory:`.
- The lifecycle has one transition table (`KioskManager::IsLegalTransition()` / `TryTransition()`); the public `SetState()` is gone.
- The core reaches the UI only through the `KioskFrontend` port (`src/kiosk/kiosk_frontend.h`) and `KioskNotices`. Without a frontend the manager runs headless.
- `.githooks/pre-commit.ps1` rejects `ui/` includes and `kiosk_main.h` includes in core files, tokenising the file so a comment or line splice cannot hide one.
- Still process-wide by design: one ImGui context (`KioskUI`), `KioskInputRouter`, `RuntimeOverlay`, `DriveManager` and the host glue in upstream files.
