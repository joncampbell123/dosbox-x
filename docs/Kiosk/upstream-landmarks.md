# Upstream Integration Landmarks (Token-Saving Index)

Kiosk hooks in upstream files, by enclosing function and a grep anchor. Line numbers are approximate as of `1bf91a7bd` and drift with every edit: grep the anchor, then read around the hit instead of scanning the file. Every hook sits inside `#if defined(C_KIOSK)`, and kiosk behaviour is gated at runtime on `-kiosk-mode`.

### 4.1 `src/gui/sdlmain.cpp` (~11,320 lines)
| Where (function) | Grep anchor | ~Line | What the hook does |
|---|---|---|---|
| file scope | `kiosk/kiosk_main.h` | 138 | Kiosk includes: `kiosk_main.h`, `kiosk_db.h`, `kiosk_host.h`, `ingest/usb_bridge.h`, `ui/kiosk_ui.h`, `ui/runtime_overlay.h`, `emu_bridge/kiosk_media_bridge.h` |
| `PauseDOSBoxLoop` | `SDL_WaitEventTimeout` | 1670 | Pings the systemd watchdog while paused |
| `GFX_SetSDLWindowMode` | `ShutdownBackend` / `InitializeBackend` | 1860, 1929, 1991 | Detaches `KioskUI`'s GL backend before `SDL_GL_DeleteContext`, reattaches it after `SDL_GL_CreateContext` |
| `GUI_StartUp` | `output = "openglnb"` | 4143 | Forces an OpenGL output in kiosk mode |
| `Kiosk_RunRuntimeOverlayLoop` (static) | `Kiosk_RunRuntimeOverlayLoop` | 5961 | Modal F12+D runtime overlay: pauses audio, releases the mouse, pumps events to `RuntimeOverlay`/`KioskUI`, polls USB; an abort posts `Kiosk_PostGuestShutdown(USER_OVERLAY_ABORT)`. Opened between CPU slices, never from the event loop |
| `GFX_Events` | `IsOverlayHotkeyEvent`, `HandlePreBootInputEvent` | 6058–6165 | Watchdog ping and `KioskUsbBridge::PollEventsNonBlocking`; the overlay hotkey only *requests* the overlay (`Kiosk_RequestRuntimeOverlay`); pre-boot input and `KioskUI::ProcessEvent` routing |
| `DOSBOX_parse_argv` | `optname == "kiosk-mode"` | 7742 | Parses `-kiosk-mode`, `-kiosk-db`, `-kiosk-conf`, `-kiosk-skip-countdown` (help text ~7670) |
| `main` / `DOSBOX_MainBody` | `RelaunchIntoInteractiveShell` | 8676–8705 | Thin `main()` calls `DOSBOX_MainBody()`, then the POSIX `execv()` relaunch runs only after its `Config` is destroyed (`KioskRelaunchRequest`) |
| `DOSBOX_MainBody` (early init) | `SetKioskModeActive` | 8766–8800 | `SetFrontend`, overlay-runner registration, `SetSkipCountdown`, `KioskManager::Initialize()` |
| `DOSBOX_MainBody` | `RunMainLoop()` | 10065 | Pre-boot hub loop, exit-request teardown, session config load |
| `DOSBOX_MainBody` (run block after `fresh_boot:`) | `KioskGuestShutdownException&` | 10610–10635 | Clears pending requests, `DOSBOX_RunMachine()`, raises a posted guest shutdown, catches `KioskGuestShutdownException` and sets the relaunch flag |
| `DOSBOX_MainBody` (`reboot_machine`) | `BuildInSessionRebootAutoexec` | 10927 | Rebuilds `[autoexec]` from the media bridge's active disks on an in-session reboot |
| `DOSBOX_MainBody` (shutdown) | `KioskManager::GetInstance().Shutdown()` (second hit; the first, ~10068, is the hub-exit teardown) | 11092 | Kiosk teardown |
| `SDL_GL_SwapBuffers` | `CompositeActiveState` | 11239 | Draws the kiosk UI before `SDL_GL_SwapWindow` |
| file scope (end) | `Kiosk_PumpPreBootFrame` | 11250–11310 | Pre-boot fullscreen helpers and frame pump |

### 4.2 `src/ints/bios.cpp` (~13,530 lines)
| Where (function) | Grep anchor | ~Line | What the hook does |
|---|---|---|---|
| file scope | `kiosk/kiosk_main.h` | 60 | Include |
| `bochs_port_8900_write`, `Kiosk_ResetPort8900State` | `PORT_8900_SHUTDOWN` | 1600–1635 | Matches the Bochs `"Shutdown"` sequence and **posts** `Kiosk_PostGuestShutdown`: this handler is reachable from dynamic-core (JIT) code, so it must not throw |
| `ISAPNP_Handler` (function 4, `case 0x41`) | `PNP_POWER_OFF` | 2756 | ISA PnP power-off; throws `KioskGuestShutdownException` |
| `INT15_Handler` (`case 0x53` → `0x07` → `0x03`) | `APM_POWER_OFF` | 7595 | APM power-off; throws `KioskGuestShutdownException` |
| `BIOS::cb_bios_post__func` | `Install(0x8900` | 10376–10415 | Recreates the port 0x8900 handler at every POST |
| `BIOS::~BIOS` | `delete BOCHS_PORT_8900` (second hit; the first is in `cb_bios_post__func`) | 12911 | Cleanup |

### 4.3 Other upstream files with kiosk hooks
| File | Where (function) | Grep anchor | What the hook does |
|---|---|---|---|
| `src/dosbox.cpp` | `Normal_Loop` | `Kiosk_ServiceSliceBoundary` | Between CPU slices: opens a requested overlay and raises posted guest shutdowns (outside the CPU decoder) |
| `src/misc/programs.cpp` | `PROGRAMS_Handler` | `Kiosk_IsHostProgramLocked` | Z:\ lock: refuses host-reaching programs in a locked game session |
| `src/output/output_opengl.cpp` | GL output setup; `OUTPUT_OPENGL_RedrawScreen` | `C_KIOSK` | Same backend detach/reattach around the GL context; restores GL state the UI overlay changed; kiosk redraw |
| `src/hardware/ide.cpp` | ATAPI sense/spin-up; file-scope bridge API | `IDE_Kiosk` | Media-change sense codes; `IDE_KioskFindATAPI`/`SetMedia`/`StartTray`/`RemoveMedia`/`GetSense` for the media bridge |
| `src/hardware/floppy.cpp` | `on_fdc_in_command`, `update_ST3`, `fdc_baseio_r`; file-scope door API | `FDC_NotifyDiskSwap`, `C_KIOSK` | Virtual door, write protect, per-drive DSKCHG |

Smaller blocks: `src/dos/drives.h`, `dos_programs.cpp`, `drive_fat.cpp`, `src/ints/bios_disk.cpp`, `imagedisk_*.cpp`, `src/output/output_opengl.h`, and the headers `include/bios_disk.h`, `include/control.h`, `include/ide.h` (`grep -n C_KIOSK`). `src/dos/drives.cpp` has none: the media manager lives in `src/kiosk/emu_bridge/`.
