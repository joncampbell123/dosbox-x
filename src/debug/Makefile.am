AM_CPPFLAGS = -I$(top_srcdir)/include
if C_KIOSK
# tests/tests.h (included by debug.cpp in C_DEBUG builds) compiles tests/kiosk_tests.cpp
AM_CPPFLAGS += -I$(top_srcdir)/src/kiosk -I$(top_srcdir)/src/libs/sqlite3 -I$(top_srcdir)/src/libs/imgui -I$(top_srcdir)/src/libs/imgui/backends
endif

noinst_LIBRARIES = libdebug.a
libdebug_a_SOURCES = debug.cpp debug_gui.cpp debug_disasm.cpp debug_inc.h disasm_tables.h debug_win32.cpp debug_mcp.cpp debug_mcp.h
