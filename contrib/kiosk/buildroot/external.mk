include $(sort $(wildcard $(BR2_EXTERNAL_DOSBOX_X_KIOSK_PATH)/package/*/*.mk))

ifeq ($(BR2_PACKAGE_DOSBOX_X_KIOSK),y)
# DOSBox-X's output and the kiosk UI need desktop OpenGL. Buildroot only offers SDL2's
# desktop GL with X11 (SDL2_OPENGL depends on XORG7), but SDL's KMSDRM backend creates a
# desktop GL context over EGL itself (eglBindAPI(EGL_OPENGL_API), loading libOpenGL.so.0)
# once SDL_VIDEO_OPENGL is configured. This file is included after every package .mk, and
# CONF_OPTS is expanded at configure time, so this comes after sdl2.mk's
# --disable-video-opengl and wins.
SDL2_CONF_OPTS += --enable-video-opengl

# SDL's and DOSBox-X's configure need GL/gl.h. libglvnd installs the Khronos GL headers, but
# without GLX mesa3d.mk's MESA3D_REMOVE_OPENGL_HEADERS deletes $(STAGING_DIR)/usr/include/GL
# after it. Put glvnd's copies back after that hook (hook lists are expanded at recipe time,
# and sdl2 depends on libgbm, so mesa3d is staged before SDL2 is configured). $(LIBGLVND_DIR)
# is extracted by then because mesa3d.mk adds libglvnd to its own dependencies when glvnd is
# enabled; appending to MESA3D_DEPENDENCIES here would come too late to order anything.
define DOSBOX_X_KIOSK_RESTORE_GL_HEADERS
	$(foreach h,gl.h glext.h glcorearb.h,\
		$(INSTALL) -D -m 0644 $(LIBGLVND_DIR)/include/GL/$(h) \
			$(STAGING_DIR)/usr/include/GL/$(h)$(sep))
endef
MESA3D_POST_INSTALL_STAGING_HOOKS += DOSBOX_X_KIOSK_RESTORE_GL_HEADERS
endif
