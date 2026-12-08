AM_CPPFLAGS = -I$(top_srcdir)/include -I$(top_srcdir)/src
if C_KIOSK
AM_CPPFLAGS += -I$(top_srcdir)/src/libs/imgui
endif

SUBDIRS =

if C_DIRECT3D
SUBDIRS += direct3d
endif

noinst_LIBRARIES = liboutput.a
liboutput_a_SOURCES = output_direct3d.cpp output_opengl.cpp output_surface.cpp output_tools.cpp output_tools_xbrz.cpp output_ttf.cpp output_direct3d11.cpp

if C_GAMELINK
liboutput_a_SOURCES += output_gamelink.cpp
endif

if C_METAL
liboutput_a_SOURCES += output_metal.mm
endif