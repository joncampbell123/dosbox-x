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

/* Win32 functions for HX DOS builds made with mingw-w64.
 *
 * The HX DOS extender emulates the Win32 API of Windows 9x/NT 4 and has no
 * Vista functions. The C++ runtime of mingw-w64 GCC 13 and later ("win32"
 * thread model, libgcc gthr-win32) imports some anyway: condition variables
 * for the guard of function-local statics and std::locale (libstdc++ guard.o
 * and locale.o, linked by every iostream user), and GetThreadId for comparing
 * thread handles. The HX loader refuses an EXE with an import it cannot find.
 *
 * Defining the import pointers (__imp__Name@N) here makes the linker take
 * these functions instead of the KERNEL32 imports. They only need to be
 * correct for what the runtime does with them:
 *
 * - A condition variable wait may return early (a spurious wakeup), and every
 *   caller waits in a loop that checks its condition again. So a wait gives
 *   up the lock, sleeps for a moment and takes the lock back, and the wake
 *   functions have nothing to do.
 * - GetThreadId is used to compare two thread handles. The pseudo-handle of
 *   the current thread gets the current thread ID; any other handle stands
 *   for itself.
 *
 * The same goes for three C runtime functions that the MSVCRT.DLL shipped
 * with HX (an old one) does not have: _strtoi64 and _strtoui64 (strtoll and
 * strtoull, which the mingw-w64 import library maps to them) and _fstat64.
 * strtoll and strtoull are implemented here, _fstat64 is made from the old
 * _fstati64.
 *
 * The original MinGW (mingw.org) that make-mingw-hx-dos.sh asks for does not
 * import these, so this is for mingw-w64 only. HX_DOS_LinkImports() is called
 * from main() so that this file is always linked: the imports are needed by
 * libraries that come later in the link. */

#include "config.h"

#if defined(HX_DOS) && defined(__MINGW64_VERSION_MAJOR)

#include <windows.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>

extern "C" {

static VOID WINAPI HX_InitializeConditionVariable(PVOID cv) {
	*(PVOID*)cv = NULL;
}

static BOOL WINAPI HX_SleepConditionVariableCS(PVOID cv, PCRITICAL_SECTION cs, DWORD ms) {
	(void)cv;
	LeaveCriticalSection(cs);
	Sleep(ms == 0 ? 0 : 1);
	EnterCriticalSection(cs);
	if (ms == 0) {
		SetLastError(ERROR_TIMEOUT);
		return FALSE;
	}
	return TRUE; /* a wakeup, perhaps spurious: the caller checks its condition again */
}

static VOID WINAPI HX_WakeConditionVariable(PVOID cv) {
	(void)cv;
}

static VOID WINAPI HX_WakeAllConditionVariable(PVOID cv) {
	(void)cv;
}

static DWORD WINAPI HX_GetThreadId(HANDLE thread) {
	if (thread == GetCurrentThread()) return GetCurrentThreadId();
	return (DWORD)(uintptr_t)thread;
}

/* strtoll/strtoull: optional white space and sign, then digits in base 2 to 36
 * (base 0: 0x for hex, 0 for octal, else decimal; base 16 allows 0x) */
static unsigned long long HX_StrToU64(const char *str, char **end, int base, bool &neg, bool &overflow) {
	const char *p = str;
	neg = false;
	overflow = false;
	if (end) *end = (char*)str;
	if (base < 0 || base == 1 || base > 36) {
		errno = EINVAL;
		return 0;
	}
	while (isspace((unsigned char)*p)) p++;
	if (*p == '+' || *p == '-') neg = (*p++ == '-');
	if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && isxdigit((unsigned char)p[2])) {
		p += 2;
		base = 16;
	}
	else if (base == 0) {
		base = (*p == '0') ? 8 : 10;
	}
	unsigned long long v = 0;
	const char *digits = p;
	for (;;) {
		const int c = (unsigned char)*p;
		int d;
		if (c >= '0' && c <= '9') d = c - '0';
		else if (c >= 'a' && c <= 'z') d = c - 'a' + 10;
		else if (c >= 'A' && c <= 'Z') d = c - 'A' + 10;
		else break;
		if (d >= base) break;
		if (v > (ULLONG_MAX - (unsigned long long)d) / (unsigned long long)base) overflow = true;
		else v = v * (unsigned long long)base + (unsigned long long)d;
		p++;
	}
	if (p == digits) return 0; /* no number: *end stays at the start */
	if (end) *end = (char*)p;
	return v;
}

long long __cdecl HX_strtoll(const char *str, char **end, int base) __asm__("_strtoll");
unsigned long long __cdecl HX_strtoull(const char *str, char **end, int base) __asm__("_strtoull");

long long __cdecl HX_strtoll(const char *str, char **end, int base) {
	bool neg, overflow;
	const unsigned long long v = HX_StrToU64(str, end, base, neg, overflow);
	if (!neg && (overflow || v > (unsigned long long)LLONG_MAX)) {
		errno = ERANGE;
		return LLONG_MAX;
	}
	if (neg && (overflow || v > (unsigned long long)LLONG_MAX + 1ull)) {
		errno = ERANGE;
		return LLONG_MIN;
	}
	return neg ? (long long)(0ull - v) : (long long)v;
}

unsigned long long __cdecl HX_strtoull(const char *str, char **end, int base) {
	bool neg, overflow;
	const unsigned long long v = HX_StrToU64(str, end, base, neg, overflow);
	if (overflow) {
		errno = ERANGE;
		return ULLONG_MAX;
	}
	return neg ? 0ull - v : v;
}

/* _fstat64 from the old _fstati64 (64-bit size, 32-bit times: struct _stat32i64) */
static int __cdecl HX_fstat64(int fd, struct _stat64 *buf) {
	typedef int (__cdecl *fstati64_t)(int, struct _stat32i64 *);
	static fstati64_t fstati64 = NULL;
	if (fstati64 == NULL) {
		HMODULE crt = GetModuleHandleA("msvcrt.dll");
		if (crt != NULL) fstati64 = (fstati64_t)(void*)GetProcAddress(crt, "_fstati64");
		if (fstati64 == NULL) {
			errno = ENOSYS;
			return -1;
		}
	}
	struct _stat32i64 st;
	const int r = fstati64(fd, &st);
	if (r != 0) return r;
	buf->st_dev = st.st_dev;
	buf->st_ino = st.st_ino;
	buf->st_mode = st.st_mode;
	buf->st_nlink = st.st_nlink;
	buf->st_uid = st.st_uid;
	buf->st_gid = st.st_gid;
	buf->st_rdev = st.st_rdev;
	buf->st_size = st.st_size;
	buf->st_atime = (__time64_t)st.st_atime;
	buf->st_mtime = (__time64_t)st.st_mtime;
	buf->st_ctime = (__time64_t)st.st_ctime;
	return 0;
}

/* the import pointers the runtime calls through (i686 stdcall names) */
void *hx_imp_InitializeConditionVariable __asm__("__imp__InitializeConditionVariable@4") = (void*)HX_InitializeConditionVariable;
void *hx_imp_SleepConditionVariableCS __asm__("__imp__SleepConditionVariableCS@12") = (void*)HX_SleepConditionVariableCS;
void *hx_imp_WakeConditionVariable __asm__("__imp__WakeConditionVariable@4") = (void*)HX_WakeConditionVariable;
void *hx_imp_WakeAllConditionVariable __asm__("__imp__WakeAllConditionVariable@4") = (void*)HX_WakeAllConditionVariable;
void *hx_imp_GetThreadId __asm__("__imp__GetThreadId@4") = (void*)HX_GetThreadId;
/* MSVCRT.DLL (cdecl names); strtoll and strtoull are also defined directly above */
void *hx_imp_strtoll __asm__("__imp__strtoll") = (void*)HX_strtoll;
void *hx_imp_strtoull __asm__("__imp__strtoull") = (void*)HX_strtoull;
void *hx_imp_fstat64 __asm__("__imp___fstat64") = (void*)HX_fstat64;

}

void HX_DOS_LinkImports(void) {
}

#endif
