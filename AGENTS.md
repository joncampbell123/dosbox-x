# AGENTS.md — DOSBox-X Kiosk Edition Guidelines

This document outlines workspace-specific rules, toolchain requirements, and standard operating procedures for agents working on the DOSBox-X Kiosk Edition codebase.

---

## 1. Project Overview & Environments
- **Project**: Turn-key retro computing appliance fork of DOSBox-X.
- **Target Host**: Embedded Linux appliance via Buildroot (`BR2_PACKAGE_DOSBOX_X_KIOSK=y`).
- **Development & Verification Host**: Windows (Visual Studio 2022 Community v18, PlatformToolset `v145`, Windows SDK `10.0.26100.0`).
- **Core Toggles**: `C_KIOSK` (C++ preprocessor) and `--enable-kiosk` (Autotools). Requires SDL2.
- **Canonical Roadmap**: [`docs/Kiosk/DOSBox-X_Kiosk_Implementation_Plan.md`](docs/Kiosk/DOSBox-X_Kiosk_Implementation_Plan.md) is the authoritative phase schedule.
- **Decisions**: before changing the FAT layer, the core/services/UI layering or job worker, the appliance's GL stack or its privilege model, read the matching record in [`docs/Kiosk/adr/`](docs/Kiosk/adr/README.md).

---

## 2. Standard Build, Editing & Verification Procedures (Token Conservation)

> [!IMPORTANT]
> Never run unfiltered MSBuild from the command line. Third-party dependencies (such as FluidSynth) emit >1,100 warnings that flood the context window (~50,000 wasted tokens per run). Always use the custom skills below.

### 2.1 Compiling with `msbuild-runner`
Use the custom skill script:
```powershell
powershell -ExecutionPolicy Bypass -File .agents/skills/msbuild-runner/scripts/build.ps1 -Configuration "Debug SDL2" -Platform "x64"
```
- **Clean rebuild**: Add `-Clean` switch.
- **Legacy non-SDL2 regression verification**: Run with `-Configuration "Debug" -Platform "x64"`.
- **Registering new `.cpp`/`.h` files**: Run `.agents/skills/msbuild-runner/scripts/add-source.ps1 -FilePath "src/kiosk/..."`. It inserts lines only (both project files mix CRLF and LF), adds the non-SDL2 guard and the folder's filter; expect additions only in `git diff --numstat`.

### 2.2 Verifying with `dosbox-config-tester`
Use the custom test skill script to run DOSBox-X with redirected I/O:
```powershell
# Runtime CLI & subsystem smoke test
powershell -ExecutionPolicy Bypass -File .agents/skills/dosbox-config-tester/scripts/test-kiosk.ps1

# Google Test suite execution (headless XML output)
powershell -ExecutionPolicy Bypass -File .agents/skills/dosbox-config-tester/scripts/test-kiosk.ps1 -Tests -TestFilter "Kiosk*"
```
- Validates Kiosk CLI flags, SQLite catalog connection, Dear ImGui context, unit test suite, and clean shutdown without window hangs or shell quoting errors.

### 2.3 Editing CRLF Upstream Files (`edit_file` vs `patch-lines.ps1`)
- Upstream DOSBox-X files with kiosk hooks (§4) and the kiosk sources are CRLF (`\r\n`) in the working copy, except `src/ints/bios.cpp` and `src/ints/bios_disk.cpp` (mixed CRLF/LF: keep each line's own ending) and `src/kiosk/machine/kioskext_bin.h` (LF); `sdlmain.cpp` and `bios.cpp` exceed 10,000 lines. Edit them with a line-ending-preserving tool (the native edit tool, or Python reading and writing bytes); `sed -i` from Git Bash rewrites the file as LF. `contrib/kiosk/**` and `.agents/**/*.sh` are LF.
- Prefer native `edit_file` for scoped edits on CRLF files: it runs in the host process (unaffected by read-only Windows sandbox ACLs) and preserves CRLF line endings cleanly when given a unique multi-line `Target`.
- Reserve `.agents/skills/msbuild-runner/scripts/patch-lines.ps1` (bounded by `-StartLine` and `-EndLine`) for very large bulk line-range replacements or when a `Target` appears multiple times in the file:
```powershell
powershell -ExecutionPolicy Bypass -File .agents/skills/msbuild-runner/scripts/patch-lines.ps1 -FilePath "src/gui/sdlmain.cpp" -StartLine 10940 -EndLine 10965 -ReplaceEntireRange -ReplacementFile "patch.txt"
```

### 2.4 Triaging & Resolving PR Comments with `github-pr-review`
Use the custom skill scripts (`.agents/skills/github-pr-review/`) instead of raw `gh api graphql` shell one-liners to avoid truncated dumps and Windows PowerShell quoting issues:
```powershell
# Fetch only unresolved review threads in compact format
powershell -ExecutionPolicy Bypass -File .agents/skills/github-pr-review/scripts/fetch-pr-threads.ps1 -Pr 3 -UnresolvedOnly

# Batch reply and resolve threads from a UTF-8 JSON file
powershell -ExecutionPolicy Bypass -File .agents/skills/github-pr-review/scripts/resolve-pr-threads.ps1 -InputJson "actions.json"
```
- Both scripts run under Windows PowerShell 5.1 and `pwsh`.
- Each entry in `actions.json` is `{"threadId", "body", "resolve"}`; the reply text goes in `body`. Any other key fails the whole file before a thread is touched.

### 2.5 Building & Boot-Testing the Buildroot Appliance with `buildroot-runner`
For any change under `contrib/kiosk/buildroot`, or to check the Linux (GCC) build, read [`.agents/skills/buildroot-runner/SKILL.md`](.agents/skills/buildroot-runner/SKILL.md): it syncs the working tree into WSL, builds the image with filtered output, and boot-tests it in QEMU.

### 2.6 Specialized Custom Subagents
Two dedicated subagents are configured to isolate heavy context operations:
- **`build-verifier`** ([spec](.agents/agents/build-verifier.md)): Runs MSBuild and runtime testing in an isolated subagent context, shielding the primary conversation from token-heavy compiler logs.
- **`code-reviewer`** ([spec](.agents/agents/code-reviewer.md)): Conducts pre-commit adversarial reviews against the architecture constraints below.
  - **IMPORTANT (Windows Sandbox ACL Rule)**: Because `code-reviewer` and `research` run with `EnableWriteTools: false` (read-only sandbox), invoking them with `Workspace: inherit` downgrades the shared Windows AppContainer SID ACL on the workspace directory to read-only for subsequent `run_command` calls in the same session. Always run `build.ps1` and `test-kiosk.ps1` **before** invoking `code-reviewer`, or use native `edit_file` / `write_file` tools (which run in the host process) after a read-only subagent completes.

---

## 3. Architecture & Code Quality Constraints

1. **Upstream & Non-SDL2 Backward Compatibility**:
   - Never break non-kiosk or non-SDL2 configurations (`Debug|Win32`, `Release|x64`).
   - Guard all kiosk code with `#if defined(C_KIOSK)` (optionally `&& other terms`; no `!`, `||` or `\` continuation), and gate kiosk behaviour on `Kiosk_IsModeActive()`. Upstream files (those in `997f616e0`) may differ from upstream only inside those guards: pre-commit Rule 6 (`.githooks/upstream-footprint.ps1`) enforces it, and anything else must go in `.githooks/upstream-footprint-allow.txt` with its reason.
   - After changing an upstream file, run the baseline-vs-HEAD harness (`dosbox-config-tester` skill, "Upstream regression check").
   - In `vs/dosbox-x.vcxproj`, ensure any kiosk/imgui compilation units include:
     `<ExcludedFromBuild Condition="!$(Configuration.Contains('SDL2'))">true</ExcludedFromBuild>`.
2. **Two-Phase GUI Initialization**:
   - `KioskUI` must maintain clean separation between headless context setup (`InitializeContext()`) and backend window/GL attachment (`InitializeBackend()` / `ShutdownBackend()`).
   - Pass `nullptr` to `ImGui_ImplOpenGL3_Init(nullptr)` to enable GLSL auto-detection across desktop OpenGL and GLES.
3. **Database Fault Tolerance & Caching**:
   - All SQLite database file openings must handle file lock / permission errors and fall back gracefully to in-memory databases (`:memory:`).
   - Use prepared statements and parameterized bindings for all dynamic queries.
   - Never execute SQLite queries per-frame inside 60 Hz ImGui render loops; cache query results and invalidate on state/catalog mutation.
4. **Header Discipline**:
   - Always include `"config.h"` at the very top of `.cpp` files before any DOSBox-X or kiosk headers.
   - Guard against C++17/C++20 feature creep; maintain clean compatibility with MSVC and GCC/Clang C++14 standards.

---

## 4. Upstream Integration Landmarks
Before editing an upstream file with kiosk hooks (`sdlmain.cpp`, `bios.cpp`, `dosbox.cpp`, `programs.cpp`, `output_opengl.cpp`, `ide.cpp`, `floppy.cpp`, ...), read [`docs/Kiosk/upstream-landmarks.md`](docs/Kiosk/upstream-landmarks.md): each hook by enclosing function and grep anchor. Every hook sits inside `#if defined(C_KIOSK)`.

---

## 5. Phase Branching, Verification & Commit Lifecycle
1. **Isolated Feature Branch per Phase**:
   - Every phase must be developed on its own dedicated feature branch (e.g., `feat/kiosk-phase-N`) branched directly off `master`.
   - **Never stack phases**: Wait for the current phase to be completely verified, reviewed, and merged back to `master` before creating the branch for or starting work on the next phase.
2. **Build & Runtime Verification**: Before committing changes at each phase milestone, invoke `build-verifier` (or run `build.ps1` and `test-kiosk.ps1`).
3. **Pre-Commit Code Review**: Stage new files or mark them intent-to-add (`git add -N <files>`) so they appear in `git diff master`, then invoke `code-reviewer` to perform an adversarial review of `git diff master` (which must reflect only the current phase's changes).
4. **Remediation**: Remediate all critical, portability, and concurrency findings, then re-run the build and tests (`build.ps1` and `test-kiosk.ps1`) after any source-code remediation and before committing—earlier results do not verify later edits (if the current session's Windows sandbox is read-only after running `code-reviewer`, perform the re-verification in a separate session).
5. **Commit & Merge**: Use Conventional Commits (`feat(kiosk): ...`, `fix(kiosk): ...`) and ensure the feature branch is merged back to `master` upon phase completion before advancing.
