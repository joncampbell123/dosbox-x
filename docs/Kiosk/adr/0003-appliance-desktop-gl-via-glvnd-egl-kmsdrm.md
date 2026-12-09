# The appliance renders with desktop OpenGL through libglvnd and EGL on KMSDRM

**Status:** accepted, Phase 9 step 6a (PR #25, `b574b521e`)

`--enable-kiosk` requires desktop OpenGL, because DOSBox-X's OpenGL output (`src/output/output_opengl.cpp`) uses the fixed-function pipeline (`glBegin(GL_QUADS)`, `glMatrixMode`), which GLES2 does not have. The Phase 8 Buildroot defconfig was GLES/EGL only, and had never been built. We kept desktop GL and got it without X11: libglvnd builds `libOpenGL` (GL without GLX), Mesa registers as its EGL vendor, and SDL's KMSDRM backend creates a desktop GL context through EGL once SDL is configured with `SDL_VIDEO_OPENGL`.

## Considered options

The plan records the choice as "libglvnd desktop GL on KMSDRM (x86 only, no ARM plans), not a GLES2 renderer", without the reasons. The reasons below, and the X11 option, are *reconstructed* for this record.

- **A GLES2 renderer.** Rejected: it means rewriting the upstream OpenGL output (a large upstream diff that would never be accepted back and would conflict with every rebase) or adding a second kiosk-only output path. The kiosk UI itself would not care: ImGui's OpenGL3 backend detects GLSL for desktop GL and GLES alike.
- **X11 or Wayland on the appliance.** Rejected: Buildroot only offers desktop GL to SDL with X11 (`BR2_PACKAGE_SDL2_OPENGL` depends on `XORG7`), and a display server is the bloat Phase 8 set out to avoid.

## Consequences

- The target is x86 with a Mesa driver; there are no ARM plans. Mesa runs llvmpipe where no GPU driver exists, so QEMU's std VGA (`DRM_BOCHS`) and firmware framebuffers (`SIMPLEDRM`) still boot.
- `contrib/kiosk/buildroot/external.mk` forces `--enable-video-opengl` into SDL2's configure options and restores glvnd's `GL/` headers after Mesa's staging step deletes them. Both depend on Buildroot internals and need checking on each Buildroot upgrade.
- `configure.ac` gained a third GL probe, `pkg-config opengl`, after `gl.pc` and `-lGL` (+7 upstream lines, worth offering upstream).
- Building Mesa needs host and target LLVM: about 96 minutes and 18 GB of output from empty, and WSL runs out of memory at the default job count, so builds use `BR2_JLEVEL=4`.
