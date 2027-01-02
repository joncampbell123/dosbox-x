SUBDIRS = core_full core_normal
AM_CPPFLAGS = -I$(top_srcdir)/include -I$(top_srcdir)/src

noinst_LIBRARIES = libcpu.a
libcpu_a_SOURCES = amd3dnow.cpp callback.cpp core_kvm.cpp core_long.cpp core_long/arith.h core_long/dyn.h core_long/dyn_emit.h core_long/dyn_translate.h core_long/fpu_sse.h core_long/opcodes.h core_long/run.h core_long/system.h cpu.cpp cpu_state.cpp flags.cpp modrm.cpp modrm.h instructions.h	\
		   paging.cpp lazyflags.h core_normal.cpp core_normal_8086.cpp core_normal_286.cpp core_prefetch.cpp \
		   core_dyn_x86.cpp core_dynrec.cpp perf_jit.cpp perf_jit.h dyn_idle.h mmx.cpp sse_fp.cpp weitek.cpp sse4.cpp media_insn.cpp core_prefetch_286.cpp core_prefetch_8086.cpp \
		   core_v20.cpp core_z80.cpp

if !EMSCRIPTEN
libcpu_a_SOURCES += core_full.cpp core_simple.cpp
endif

