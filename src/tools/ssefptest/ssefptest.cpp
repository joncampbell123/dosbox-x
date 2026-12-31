/* Compares the two ways of src/cpu/sse_fp.cpp to do SSE arithmetic, with the floating point of the host and in
 * software: result, MXCSR and return value of every operation for random and special operands, and the reciprocals
 * (RCPPS, RSQRTPS) for all numbers that differ in the bits they use. Build and run:
 *   g++ -O2 -std=gnu++14 -Iinclude -I. $(sdl2-config --cflags) -o ssefptest src/tools/ssefptest/ssefptest.cpp
 *   (in the source tree, after configure)
 *   ./ssefptest [seconds] [seed]   */
#include "dosbox.h"
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <type_traits>
#include <utility>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif
#include "fpu.h"
#include "sse_fp.h"

FPU fpu;

namespace host {
#include "../../cpu/sse_fp.cpp"
}
#undef F_IE
#undef F_DE
#undef F_ZE
#undef F_OE
#undef F_UE
#undef F_PE
#undef QNAN_DEF
#ifdef SSEFP_HOST
static const bool have_host = true;
#else
static const bool have_host = false;
#endif
#undef SSEFP_HOST
#undef SSEFP_HOST_VECTOR
#undef SSEFP_HOST_SSE2
#undef SSEFP_HOST_X86
#undef H_INLINE
#undef H_ENTRY
#define SSEFP_SOFTWARE
namespace soft {
#include "../../cpu/sse_fp.cpp"
}

static uint64_t state;
static uint64_t rnd64(void) { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545F4914F6CDD1Dull; }

/* an operand: random bits, or near the other one, or with few bits set, or a special number */
template <typename T> static T operand(T near) {
	const unsigned p = sizeof(T) == 4 ? 23 : 52,emax = sizeof(T) == 4 ? 255 : 2047,bias = emax / 2,sb = sizeof(T) * 8 - 1;
	const uint64_t r = rnd64();
	const T sign = (T)(r & 1) << sb,man = (T)(rnd64() & (((uint64_t)1 << p) - 1));
	const unsigned few = (unsigned)(r >> 32) % (p + 1);
	const T fman = (man >> few) << few;	/* results of few bits are exact */
	switch ((r >> 1) & 15) {
		case 0: return (T)rnd64();
		case 1: { static const unsigned ex[] = {0,0,1,1,2,emax - 1,emax - 2,emax}; return sign | (T)ex[(r >> 8) & 7] << p | ((r >> 12) & 1 ? man : ((r >> 13) & 1 ? ((T)1 << p) - 1 : (T)((r >> 14) & 3))); }
		case 2: return sign;
		case 3: return (near ^ sign) + (T)((r >> 8) & 7) - 3;
		case 4: return near ^ sign;
		case 5: case 6: case 7: return sign | (T)(bias + (r >> 8) % 32) << p | fman;		/* integers and the like */
		case 8: case 9: return sign | (T)(bias / 2 + (r >> 8) % 16) << p | fman;			/* products at the lower end */
		case 10: return sign | (T)(bias + bias / 2 - 4 + (r >> 8) % 16) << p | fman;		/* and the upper end */
		case 11: return sign | (T)(bias + (r >> 8) % (p + 6)) << p | man;
		default: return sign | (T)(bias - 8 + (r >> 8) % 16) << p | ((r >> 20) & 1 ? man : fman);
	}
}

static uint64_t count;
template <typename T> static void one(void) {
	const unsigned n = 16 / sizeof(T);
	T d[4],s[4],a[4],b[4];
	uint32_t ia[4] = {0,0,0,0},ib[4] = {0,0,0,0},za = 0,zb = 0;
	typedef typename std::conditional<sizeof(T) == 4,uint64_t,uint32_t>::type O;
	O oa[2] = {0,0},ob[2] = {0,0};
	bool ra = false,rb = false;
	const uint64_t r = rnd64();
	uint32_t mx = 0x1F80;
	if (((r >> 8) & 7) == 0) mx = (uint32_t)rnd64() & 0xFFBF; else mx |= (uint32_t)(r >> 11) & 0x3F;
	if (((r >> 17) & 3) == 0) mx |= 0x8000;
	const bool same = ((r >> 19) & 1) != 0;		/* all lanes ordinary, or the vector code is rarely taken */
	for (unsigned k = 0;k < n;k++) {
		d[k] = operand<T>((T)rnd64()); s[k] = operand<T>(d[k]);
		if (same && k) { d[k] = d[0] ^ (d[k] & 0xFFF); s[k] = s[0] ^ (s[k] & 0xFFF); }
	}
	const unsigned op = (unsigned)(r >> 24) % 18,imm = (unsigned)(r >> 32) & 7;
	const unsigned lanes = (r >> 40) & 1 ? 1 : n,lanes2 = (r >> 40) & 1 ? 1 : 2;
	const bool f = ((r >> 41) & 1) != 0;
	memcpy(a,d,16); memcpy(b,d,16);
	uint32_t ma,mb;
	#define RUN(NS,D,I,Z,OO,R,M) fpu.mxcsr = mx; switch (op) { \
		case 10: R = NS::SSEFP_ToInt(I,s,lanes,f); break; \
		case 11: R = NS::SSEFP_FromInt(D,(const uint32_t*)s,lanes); break; \
		case 12: R = NS::SSEFP_Convert(OO,s,lanes2); break; \
		case 13: R = NS::SSEFP_Comis(D[0],s[0],f,Z); break; \
		case 14: R = NS::SSEFP_Horizontal(D,s,f); break; \
		case 15: R = NS::SSEFP_AddSub(D,s); break; \
		case 16: R = NS::SSEFP_Dot(D,s,n,(unsigned)(r >> 48) & 255); break; \
		case 17: R = NS::SSEFP_Round(D,s,lanes,(unsigned)(r >> 48) & 15); break; \
		default: R = NS::SSEFP_Arith(op,D,s,lanes,imm); break; } M = fpu.mxcsr;
	RUN(host,a,ia,&za,oa,ra,ma)
	RUN(soft,b,ib,&zb,ob,rb,mb)
	count++;
	if (memcmp(a,b,16) || memcmp(ia,ib,16) || memcmp(oa,ob,sizeof(oa)) || za != zb || ra != rb || ma != mb) {
		printf("DIFFERENT: op %u lanes %u imm %u f %d mxcsr %04x: %04x/%04x returns %d/%d\n",op,lanes,imm,f,mx,ma,mb,ra,rb);
		for (unsigned k = 0;k < n;k++) printf("  %016llx %016llx: %016llx / %016llx\n",(unsigned long long)d[k],(unsigned long long)s[k],(unsigned long long)a[k],(unsigned long long)b[k]);
		exit(1);
	}
}

/* RCPPS, RSQRTPS, RCPSS, RSQRTSS: the first and the last number of all intervals (the upper 12 bits of the significand) with
 * all exponents and signs */
static void reciprocals(void) {
	for (uint32_t i = 0;i < 0x200000u;i += 4) for (unsigned v = 0;v < 4;v++) {
		const unsigned op = v & 1 ? SSEFP_RSQRT : SSEFP_RCP,lanes = v & 2 ? 1 : 4;
		uint32_t x[4],a[4] = {0,0,0,0},b[4] = {0,0,0,0};
		for (unsigned low = 0;low < 2;low++) for (unsigned first = 0;first < 4;first += lanes) {
			for (unsigned k = 0;k < 4;k++) x[k] = ((i + ((first + k) & 3)) << 11) | (low ? 0x7FF : 0);
			fpu.mxcsr = 0x1F80;
			host::SSEFP_Arith(op,a,x,lanes,0);
			soft::SSEFP_Arith(op,b,x,lanes,0);
			count++;
			if (memcmp(a,b,16) || fpu.mxcsr != 0x1F80) { printf("DIFFERENT: %s lanes %u: %08x: %08x / %08x\n",v & 1 ? "RSQRT" : "RCP",lanes,x[0],a[0],b[0]); exit(1); }
		}
	}
}

int main(int argc,char **argv) {
	const double sec = argc > 1 ? atof(argv[1]) : 20;
	state = (argc > 2 ? strtoull(argv[2],nullptr,0) : 1) * 0x9E3779B97F4A7C15ull;
	reciprocals();
	const clock_t end = clock() + (clock_t)(sec * CLOCKS_PER_SEC);
	while (clock() < end) for (unsigned i = 0;i < 20000;i++) { one<uint32_t>(); one<uint64_t>(); }
	printf("%llu operations, no difference%s\n",(unsigned long long)count,have_host ? "" : " (this build has no host arithmetic, nothing was tested)");
	return 0;
}
