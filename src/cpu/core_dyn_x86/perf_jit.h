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

/* Linux perf support for the dynamic x86 core: tells perf which translated
 * block a sample in the code cache belongs to. Off unless the environment
 * variable DOSBOX_X_PERF is set when DOSBox-X starts:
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
 * Block names are "dynx86 CCCC:EEEEEEEE" (CS:EIP where the block starts),
 * with "/16" or "/32" for the code size. The page with the block link stubs
 * (and, on x86-64 hosts, the generated runcode) is "dynx86 runcode+link stubs".
 *
 * scripts/perf-dyn-x86.sh runs a profile with jitdump. */

#ifndef DOSBOX_CORE_DYN_X86_PERF_JIT_H
#define DOSBOX_CORE_DYN_X86_PERF_JIT_H

#if defined(LINUX)

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/syscall.h>

enum { PERF_JIT_UNKNOWN = -1, PERF_JIT_OFF = 0, PERF_JIT_MAP = 1, PERF_JIT_DUMP = 2 };

static int perf_jit_mode = PERF_JIT_UNKNOWN;
static FILE *perf_jit_file = NULL;
static void *perf_jit_marker = NULL;
static size_t perf_jit_marker_size = 0;
static uint64_t perf_jit_index = 0;
static uint16_t perf_jit_cs = 0;	/* CS:EIP of the block being translated */
static uint32_t perf_jit_eip = 0;
static bool perf_jit_big = false;

static uint64_t perf_jit_timestamp(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts); /* what "perf record -k mono" uses */
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void perf_jit_close(void) {
	if (perf_jit_file == NULL) return;
	if (perf_jit_mode == PERF_JIT_DUMP) {
		struct { uint32_t id, total_size; uint64_t timestamp; } rec = { 3 /* JIT_CODE_CLOSE */, 16, perf_jit_timestamp() };
		fwrite(&rec, sizeof(rec), 1, perf_jit_file);
	}
	fclose(perf_jit_file);
	perf_jit_file = NULL;
	if (perf_jit_marker != NULL) {
		munmap(perf_jit_marker, perf_jit_marker_size);
		perf_jit_marker = NULL;
	}
	perf_jit_mode = PERF_JIT_OFF;
}

static void perf_jit_flush(void) {
	if (perf_jit_file != NULL) fflush(perf_jit_file);
}

/* Opens the output on first use. Returns true if records are wanted. */
static bool perf_jit_open(void) {
	if (perf_jit_mode != PERF_JIT_UNKNOWN) return perf_jit_mode != PERF_JIT_OFF;
	perf_jit_mode = PERF_JIT_OFF;

	const char *mode = getenv("DOSBOX_X_PERF");
	if (mode == NULL || *mode == 0) return false;

	char path[1024];
	const int pid = (int)getpid();
	if (!strcmp(mode, "map")) {
		snprintf(path, sizeof(path), "/tmp/perf-%d.map", pid);
		perf_jit_file = fopen(path, "w");
		if (perf_jit_file == NULL) {
			LOG_MSG("DOSBOX_X_PERF: cannot create %s", path);
			return false;
		}
		perf_jit_mode = PERF_JIT_MAP;
	}
	else if (!strcmp(mode, "jitdump")) {
		const char *dir = getenv("DOSBOX_X_PERF_DIR");
		if (dir == NULL || *dir == 0) dir = "/tmp";
		snprintf(path, sizeof(path), "%s/jit-%d.dump", dir, pid);
		const int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0644);
		if (fd < 0) {
			LOG_MSG("DOSBOX_X_PERF: cannot create %s", path);
			return false;
		}
		/* perf finds the dump through this executable mapping of it */
		perf_jit_marker_size = (size_t)sysconf(_SC_PAGESIZE);
		perf_jit_marker = mmap(NULL, perf_jit_marker_size, PROT_READ | PROT_EXEC, MAP_PRIVATE, fd, 0);
		if (perf_jit_marker == MAP_FAILED) {
			perf_jit_marker = NULL;
			close(fd);
			LOG_MSG("DOSBOX_X_PERF: cannot map %s executable (noexec file system?)", path);
			return false;
		}
		perf_jit_file = fdopen(fd, "w");
		if (perf_jit_file == NULL) {
			close(fd);
			return false;
		}
		struct {
			uint32_t magic, version, total_size, elf_mach, pad1, pid;
			uint64_t timestamp, flags;
		} hdr;
		hdr.magic = 0x4A695444; /* "JiTD" */
		hdr.version = 1;
		hdr.total_size = (uint32_t)sizeof(hdr);
#if defined(__x86_64__)
		hdr.elf_mach = 62; /* EM_X86_64 */
#else
		hdr.elf_mach = 3; /* EM_386 */
#endif
		hdr.pad1 = 0;
		hdr.pid = (uint32_t)pid;
		hdr.timestamp = perf_jit_timestamp();
		hdr.flags = 0;
		fwrite(&hdr, sizeof(hdr), 1, perf_jit_file);
		perf_jit_mode = PERF_JIT_DUMP;
	}
	else {
		LOG_MSG("DOSBOX_X_PERF: unknown mode \"%s\" (map or jitdump)", mode);
		return false;
	}
	setvbuf(perf_jit_file, NULL, _IOFBF, 1u << 20);
	atexit(perf_jit_close);
	LOG_MSG("Dynamic x86 core: perf %s output in %s", mode, path);
	return true;
}

/* One piece of generated code: xaddr is where it runs, rwaddr where its bytes can be read. */
static void perf_jit_code_load(const void *xaddr, const void *rwaddr, size_t size, const char *name) {
	if (size == 0 || !perf_jit_open()) return;
	if (perf_jit_mode == PERF_JIT_MAP) {
		fprintf(perf_jit_file, "%lx %lx %s\n", (unsigned long)(uintptr_t)xaddr, (unsigned long)size, name);
		return;
	}
	const size_t namelen = strlen(name) + 1;
	struct {
		uint32_t id, total_size;
		uint64_t timestamp;
		uint32_t pid, tid;
		uint64_t vma, code_addr, code_size, code_index;
	} rec;
	rec.id = 0; /* JIT_CODE_LOAD */
	rec.total_size = (uint32_t)(sizeof(rec) + namelen + size);
	rec.timestamp = perf_jit_timestamp();
	rec.pid = (uint32_t)getpid();
	rec.tid = (uint32_t)syscall(SYS_gettid);
	rec.vma = rec.code_addr = (uint64_t)(uintptr_t)xaddr;
	rec.code_size = size;
	rec.code_index = perf_jit_index++;
	fwrite(&rec, sizeof(rec), 1, perf_jit_file);
	fwrite(name, namelen, 1, perf_jit_file);
	fwrite(rwaddr, size, 1, perf_jit_file);
}

/* Called when translation of a block starts, at the guest CS:EIP it starts at */
static inline void perf_jit_block_start(void) {
	if (perf_jit_mode == PERF_JIT_OFF) return;
	perf_jit_cs = (uint16_t)SegValue(cs);
	perf_jit_eip = (uint32_t)reg_eip;
	perf_jit_big = cpu.code.big;
}

/* Called when a block is complete: [rwstart,rwend) are its bytes in the cache, xstart where it runs */
static inline void perf_jit_block_done(const void *xstart, const uint8_t *rwstart, const uint8_t *rwend) {
	if (perf_jit_mode == PERF_JIT_OFF || rwend <= rwstart) return;
	char name[64];
	snprintf(name, sizeof(name), "dynx86 %04X:%08X/%s", (unsigned int)perf_jit_cs, (unsigned int)perf_jit_eip, perf_jit_big ? "32" : "16");
	perf_jit_code_load(xstart, rwstart, (size_t)(rwend - rwstart), name);
}

#else

static inline void perf_jit_block_start(void) { }
static inline void perf_jit_block_done(const void *, const uint8_t *, const uint8_t *) { }
static inline void perf_jit_code_load(const void *, const void *, size_t, const char *) { }
static inline void perf_jit_flush(void) { }

#endif

#endif
