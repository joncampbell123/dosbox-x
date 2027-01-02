/*
 *  Copyright (C) 2026  The DOSBox-X Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

/* Linux perf support for the dynamic cores (dynamic_x86 and dynamic_rec): tells perf
 * which translated block a sample in the code cache belongs to. Off unless the
 * environment variable DOSBOX_X_PERF is set when DOSBox-X starts:
 *
 *   DOSBOX_X_PERF=map      /tmp/perf-<pid>.map, read by perf report directly.
 *                          Simple, but the code cache reuses addresses when
 *                          blocks are freed, so a reused address keeps the
 *                          name of one of the blocks that had it.
 *   DOSBOX_X_PERF=jitdump  jit-<pid>.dump in DOSBOX_X_PERF_DIR (default /tmp),
 *                          timestamped records with the code bytes. Record
 *                          with "perf record -k mono", then
 *                          "perf inject --jit -i perf.data -o perf.jit.data".
 *                          Correct after address reuse, and perf annotate
 *                          can disassemble the translated code.
 *
 * Block names are "dynx86 CCCC:EEEEEEEE" or "dynrec CCCC:EEEEEEEE" (CS:EIP where
 * the block starts), with "/16" or "/32" for the code size. The page with the
 * block link stubs (and the generated run code) is "<core> runcode+link stubs".
 * Both cores write to the same file, so switching cores during a run is fine.
 *
 * scripts/perf-dyn-x86.sh runs a profile with jitdump (any dynamic core). */

#ifndef DOSBOX_CPU_PERF_JIT_H
#define DOSBOX_CPU_PERF_JIT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#if defined(LINUX)

#include "cpu.h"
#include "regs.h"

enum { PERF_JIT_UNKNOWN = -1, PERF_JIT_OFF = 0, PERF_JIT_MAP = 1, PERF_JIT_DUMP = 2 };

extern int perf_jit_mode;

/* One piece of generated code: xaddr is where it runs, rwaddr where its bytes can be read. */
void perf_jit_code_load(const void *xaddr, const void *rwaddr, size_t size, const char *name);
void perf_jit_flush(void);

/* The guest CS:EIP of the block being translated, kept per core (each core's
 * translation unit has its own copy). */
static uint16_t perf_jit_cs = 0;
static uint32_t perf_jit_eip = 0;
static bool perf_jit_big = false;

/* Called when translation of a block starts, at the guest CS:EIP it starts at */
static inline void perf_jit_block_start(void) {
	if (perf_jit_mode == PERF_JIT_OFF) return;
	perf_jit_cs = (uint16_t)SegValue(cs);
	perf_jit_eip = (uint32_t)reg_eip;
	perf_jit_big = cpu.code.big;
}

/* Called when a block is complete: [rwstart,rwend) are its bytes in the cache, xstart where
 * it runs; core is the name prefix ("dynx86", "dynrec") */
static inline void perf_jit_block_done(const char *core, const void *xstart, const uint8_t *rwstart, const uint8_t *rwend) {
	if (perf_jit_mode == PERF_JIT_OFF || rwend <= rwstart) return;
	char name[64];
	snprintf(name, sizeof(name), "%s %04X:%08X/%s", core, (unsigned int)perf_jit_cs, (unsigned int)perf_jit_eip, perf_jit_big ? "32" : "16");
	perf_jit_code_load(xstart, rwstart, (size_t)(rwend - rwstart), name);
}

#else

static inline void perf_jit_block_start(void) { }
static inline void perf_jit_block_done(const char *, const void *, const uint8_t *, const uint8_t *) { }
static inline void perf_jit_code_load(const void *, const void *, size_t, const char *) { }
static inline void perf_jit_flush(void) { }

#endif

#endif
