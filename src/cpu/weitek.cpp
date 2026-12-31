/*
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

/* Weitek Abacus floating point coprocessors: the WTL 3167 with a 386, the WTL 4167 with a 486.
 *
 * The chip is mapped into memory at C0000000h, and the address of an access is the instruction:
 *
 *   bits 15-10  operation (bit 15: double precision for most of them)
 *   bits  9-7   source register, upper three bits
 *   bits  6-2   destination register, which is the second operand too
 *   bits  1-0   source register, lower two bits. The chip gets them from the byte enables of the bus.
 *
 * Source register 0 is the data bus. An instruction with two registers can be any write, programs use
 * MOV [address],AL. Doubles are pairs of registers, the upper half is in the even one. For a double from the
 * bus the lower half comes from register 1, and the upper half is the data.
 *
 * There are no denormals: they count as zero, and a result that would be one is a zero.
 *
 * Sources: Weitek's data sheets of the 3167 (September 1988) and the 4167 (July 1989); 67MACROS.EQU of
 * Weitek's utilities 3.0. Weitek's 67TEST and 67DIAG accept both chips as they are here. */

#include <assert.h>
#include <string.h>

#include "dosbox.h"
#include "control.h"
#include "cpu.h"
#include "fpu.h"
#include "logging.h"
#include "mem.h"
#include "paging.h"
#include "pic.h"
#include "setup.h"
#include "sse_fp.h"
#include "weitek.h"

bool enable_weitek = false;

/* context register. The mask of an exception is 16 bits above its flag, 1 = no interrupt */
#define CTX_IE		0x00000001u	/* invalid operation */
#define CTX_EE		0x00000002u	/* the interrupt line */
#define CTX_ZE		0x00000004u	/* division by zero */
#define CTX_OE		0x00000008u	/* overflow */
#define CTX_UE		0x00000010u	/* underflow */
#define CTX_PE		0x00000020u	/* precision */
#define CTX_UOE		0x00000040u	/* undefined operation */
#define CTX_FLAGS	0x000000FDu
#define CTX_CC		0x0000FF00u	/* result of a compare, the bits are where the x87 has them */
#define CTX_C0		0x00000100u
#define CTX_C2		0x00000400u
#define CTX_Z		0x00004000u
#define CTX_IRND	0x02000000u	/* conversions to integer always toward zero */
#define CTX_RND_SHIFT	26u		/* 0 nearest, 1 toward zero, 2 up, 3 down */

#define CTX_REV_H1A	0x00000200u	/* store context with register 31: 4167, revision H1A */

enum {
	W_ADD = 0x00, W_LOAD, W_MUL, W_STORE, W_SUBR, W_DIVR, W_MULN, W_FLOAT,
	W_CMPT, W_TSTT, W_NEG, W_ABS, W_CMP, W_TST, W_AMUL, W_FIX,
	W_CVTSD = 0x10,				/* double to single */
	W_CVTDS,				/* single to double */
	W_MAC, W_SQRT, W_MACDD, W_SUB,
	W_DOUBLE = 0x20,			/* W_ADD to W_FIX, W_SQRT and W_SUB with doubles */
	W_LDCTX = 0x30, W_STCTX, W_MACD,
	W_LOADD = 0x34				/* reads: store */
};

#define WEITEK_IRQ	13

static struct {
	uint32_t	r[32];
	uint32_t	ctx;
} wtk;

static bool is_4167 = false;

/* ---- context register and interrupt ---- */

static void set_context(uint32_t v) {
	const bool was = (wtk.ctx & CTX_EE) != 0;

	v &= ~CTX_EE;
	if (v & CTX_FLAGS & ~(v >> 16u)) v |= CTX_EE;
	wtk.ctx = v;

	const bool now = (v & CTX_EE) != 0;
	if (now == was) return;
	if (now) PIC_ActivateIRQ(WEITEK_IRQ);
	else if (!fpu.sw.ES || (cpu.cr0 & CR0_NUMERICERROR)) PIC_DeActivateIRQ(WEITEK_IRQ);	/* the x87 has the same line */
}

static void raise(const uint32_t flags) {
	if (flags & ~wtk.ctx) set_context(wtk.ctx | flags);
}

/* ---- arithmetic: that of sse_fp.cpp, with an MXCSR for the time of the calculation ---- */

template <typename T> struct WT;
template <> struct WT<uint32_t> { enum : uint32_t { SIGN = 0x80000000u, INF = 0x7F800000u, NAN_ = 0x7FFFFFFFu }; };
template <> struct WT<uint64_t> { enum : uint64_t { SIGN = 0x8000000000000000ull, INF = 0x7FF0000000000000ull, NAN_ = 0x7FFFFFFFFFFFFFFFull }; };

template <typename T> static inline bool is_nan(const T a) { return (T)(a & ~(T)WT<T>::SIGN) > (T)WT<T>::INF; }

/* an operand of the arithmetic: a denormal is zero */
template <typename T> static inline T operand(const T a) {
	return (a & (T)WT<T>::INF) ? a : (T)(a & (T)WT<T>::SIGN);
}

/* collects the flags of one instruction. The destructor puts the MXCSR of the guest back */
class Calc {
public:
	Calc() : saved(fpu.mxcsr) {
		static const uint8_t rounding[4] = { 0,3,2,1 };	/* the MXCSR has "down" and "toward zero" the other way round */
		fpu.mxcsr = 0x9F80u | ((uint32_t)rounding[(wtk.ctx >> CTX_RND_SHIFT) & 3u] << 13u);
	}
	~Calc() {
		const uint32_t f = fpu.mxcsr;
		fpu.mxcsr = saved;
		if (f & 0x3Du) raise((f & 0x01u ? CTX_IE : 0) | (f & 0x04u ? CTX_ZE : 0) | (f & 0x08u ? CTX_OE : 0) |
			(f & 0x10u ? CTX_UE : 0) | (f & 0x20u ? CTX_PE : 0));
	}
	Calc(const Calc &) = delete;
	Calc &operator=(const Calc &) = delete;

	template <typename T> T op(const unsigned int o,T a,T b) {
		a = operand(a);
		b = operand(b);
		if (is_nan(a) || is_nan(b)) return invalid<T>();
		SSEFP_Arith(o,&a,&b,1,0);
		return is_nan(a) ? (T)WT<T>::NAN_ : a;
	}
	template <typename T> T neg(const T a) { return op<T>(SSEFP_SUB,0,a); }	/* 0 - a, so that +0 stays +0, not so with W_MULN */
	template <typename T> T abs(const T a) {
		if (is_nan(a)) return invalid<T>();
		return operand(a) & ~(T)WT<T>::SIGN;
	}
	template <typename T> T from_int(const uint32_t a) {
		T d = 0;
		SSEFP_FromInt(&d,&a,1);
		return d;
	}
	template <typename T> uint32_t to_int(T a) {
		uint32_t d = 0;
		a = operand(a);
		if (is_nan(a)) return (uint32_t)invalid<uint32_t>();
		const uint32_t before = fpu.mxcsr;
		SSEFP_ToInt(&d,&a,1,(wtk.ctx & CTX_IRND) != 0);
		if ((fpu.mxcsr & ~before) & 0x01u) {			/* too large: an overflow here */
			fpu.mxcsr = before | 0x28u;
			d = (a & (T)WT<T>::SIGN) ? 0x80000000u : 0x7FFFFFFFu;
		}
		return d;
	}
	template <typename D,typename S> D convert(S a) {
		D d = 0;
		a = operand(a);
		if (is_nan(a)) return invalid<D>();
		SSEFP_Convert(&d,&a,1);
		return d;
	}
	/* a against b, the condition codes */
	template <typename T> uint32_t compare(const T a,const T b,const bool trap) {
		uint32_t zpc = 0;
		if (is_nan(a) || is_nan(b)) {
			if (trap) fpu.mxcsr |= 0x01u;
			return CTX_Z | CTX_C2 | CTX_C0;
		}
		SSEFP_Comis(operand(a),operand(b),true,&zpc);
		return (zpc & 0x40u ? CTX_Z : 0) | (zpc & 0x01u ? CTX_C0 : 0);
	}
private:
	template <typename T> T invalid(void) { fpu.mxcsr |= 0x01u; return (T)WT<T>::NAN_; }

	const uint32_t saved;
};

/* ---- registers ---- */

template <typename T> static T get(unsigned int n);
template <> uint32_t get<uint32_t>(const unsigned int n) { return wtk.r[n]; }
template <> uint64_t get<uint64_t>(const unsigned int n) { return ((uint64_t)wtk.r[n & 30u] << 32u) | wtk.r[n | 1u]; }

static void put(const unsigned int n,const uint32_t v) { wtk.r[n] = v; }
static void put(const unsigned int n,const uint64_t v) { wtk.r[n & 30u] = (uint32_t)(v >> 32u); wtk.r[n | 1u] = (uint32_t)v; }

/* the source operand: a register or the data bus */
template <typename T> static T source(unsigned int n,uint32_t data);
template <> uint32_t source<uint32_t>(const unsigned int n,const uint32_t data) { return n ? wtk.r[n] : data; }
template <> uint64_t source<uint64_t>(const unsigned int n,const uint32_t data) {
	return n ? get<uint64_t>(n) : (((uint64_t)data << 32u) | wtk.r[1]);
}

/* ---- instructions ---- */

/* W_ADD to W_FIX, W_SQRT and W_SUB */
template <typename T> static void arithmetic(const unsigned int op,const unsigned int to,const unsigned int from,const uint32_t data) {
	Calc c;

	if (op == W_FLOAT) {
		put(to,c.from_int<T>(source<uint32_t>(from,data)));
		return;
	}

	const T s = source<T>(from,data);
	switch (op) {
	case W_ADD:	put(to,c.op<T>(SSEFP_ADD,get<T>(to),s)); break;
	case W_SUB:	put(to,c.op<T>(SSEFP_SUB,get<T>(to),s)); break;
	case W_SUBR:	put(to,c.op<T>(SSEFP_SUB,s,get<T>(to))); break;
	case W_MUL:	put(to,c.op<T>(SSEFP_MUL,get<T>(to),s)); break;
	case W_MULN:	put(to,c.op<T>(SSEFP_MUL,get<T>(to) ^ (T)WT<T>::SIGN,s)); break;
	case W_AMUL:	put(to,c.abs<T>(c.op<T>(SSEFP_MUL,get<T>(to),s))); break;
	case W_DIVR:	put(to,c.op<T>(SSEFP_DIV,s,get<T>(to))); break;
	case W_SQRT:	put(to,c.op<T>(SSEFP_SQRT,s,s)); break;
	case W_NEG:	put(to,c.neg<T>(s)); break;
	case W_ABS:	put(to,c.abs<T>(s)); break;
	case W_FIX:	put(to,c.to_int<T>(s)); break;
	case W_CMP:
	case W_CMPT:
		wtk.ctx = (wtk.ctx & ~CTX_CC) | c.compare<T>(s,get<T>(to),op == W_CMPT);
		break;
	case W_TST:
	case W_TSTT:
		wtk.ctx = (wtk.ctx & ~CTX_CC) | c.compare<T>(s,0,op == W_TSTT);
		break;
	}
}

/* a write to the chip. data: the 32 bits of the data bus */
static void execute(const uint32_t addr,const uint32_t data) {
	const unsigned int op = (addr >> 10u) & 0x3Fu;
	const unsigned int to = (addr >> 2u) & 0x1Fu;
	const unsigned int from = ((addr >> 5u) & 0x1Cu) | (addr & 3u);

	switch (op) {
	case W_LOAD:
	case W_LOAD+W_DOUBLE:	/* one register too: programs load the two halves of a double one after the other */
		wtk.r[to] = source<uint32_t>(from,data);
		return;
	case W_LOADD:
		if (to & 1u) wtk.r[to] = source<uint32_t>(from,data);
		else put(to,source<uint64_t>(from,data));
		return;
	case W_LDCTX:
		set_context(data);
		return;
	case W_CVTSD: {
		Calc c;
		put(to,c.convert<uint32_t>(source<uint64_t>(from,data)));
		return; }
	case W_CVTDS: {
		Calc c;
		put(to,c.convert<uint64_t>(source<uint32_t>(from,data)));
		return; }
	case W_MAC: {
		Calc c;
		put(2,c.op<uint32_t>(SSEFP_ADD,wtk.r[2],c.op<uint32_t>(SSEFP_MUL,wtk.r[to],source<uint32_t>(from,data))));
		return; }
	case W_MACD: {		/* the product of two singles is exact */
		Calc c;
		const uint64_t a = c.convert<uint64_t>(wtk.r[to]),b = c.convert<uint64_t>(source<uint32_t>(from,data));
		put(2,c.op<uint64_t>(SSEFP_ADD,get<uint64_t>(2),c.op<uint64_t>(SSEFP_MUL,a,b)));
		return; }
	case W_MACDD: {
		Calc c;
		put(2,c.op<uint64_t>(SSEFP_ADD,get<uint64_t>(2),c.op<uint64_t>(SSEFP_MUL,get<uint64_t>(to),source<uint64_t>(from,data))));
		return; }
	default:
		break;
	}

	const unsigned int o = op & ~(unsigned int)W_DOUBLE;
	if (o != W_STORE && (o <= W_FIX || o == W_SQRT || o == W_SUB)) {
		if (op & W_DOUBLE) arithmetic<uint64_t>(o,to,from,data);
		else arithmetic<uint32_t>(o,to,from,data);
		return;
	}

	/* Weitek's 67TEST tells the chips apart with the last operation, which the 3167 ignores */
	if (op != 0x3Fu || is_4167) raise(CTX_UOE);
}

/* a read from the chip: the 32 bits of the data bus */
static uint32_t store(const uint32_t addr) {
	const unsigned int op = (addr >> 10u) & 0x3Fu;
	const unsigned int to = (addr >> 2u) & 0x1Fu;

	switch (op) {
	case W_STORE:
	case W_STORE+W_DOUBLE:
	case W_LOADD:
		return wtk.r[to];
	case W_STCTX:
		return wtk.ctx | ((is_4167 && to == 31) ? CTX_REV_H1A : 0);
	default:
		if (op != 0x3Fu || is_4167) raise(CTX_UOE);
		return 0xFFFFFFFFu;
	}
}

/* ---- memory ----
 * An access that is not aligned is two for the CPU, and two instructions for the chip */

class Weitek_PageHandler : public PageHandler {
public:
	Weitek_PageHandler() : PageHandler(PFLAG_NOCODE) {}

	uint8_t readb(PhysPt addr) override { return (uint8_t)read(addr,1); }
	uint16_t readw(PhysPt addr) override { return (uint16_t)read(addr,2); }
	uint32_t readd(PhysPt addr) override { return read(addr,4); }
	void writeb(PhysPt addr,uint8_t val) override { write(addr,val,1); }
	void writew(PhysPt addr,uint16_t val) override { write(addr,val,2); }
	void writed(PhysPt addr,uint32_t val) override { write(addr,val,4); }

private:
	static uint32_t read(const PhysPt addr,const unsigned int len) {
		const uint32_t a = (uint32_t)PAGING_GetPhysicalAddress(addr);
		const unsigned int first = a & 3u;
		uint32_t v = store(a) >> (first * 8u);
		if (first + len > 4u) v |= store((a & ~3u) + 4u) << ((4u - first) * 8u);
		return v;
	}
	static void write(const PhysPt addr,const uint32_t val,const unsigned int len) {
		const uint32_t a = (uint32_t)PAGING_GetPhysicalAddress(addr);
		const unsigned int first = a & 3u;
		execute(a,val << (first * 8u));
		if (first + len > 4u) execute((a & ~3u) + 4u,val >> ((4u - first) * 8u));
	}
};

static Weitek_PageHandler weitek_pagehandler;

static PageHandler *weitek_memio_cb(MEM_CalloutObject &co,Bitu phys_page) {
	(void)co;//UNUSED
	(void)phys_page;//UNUSED
	return &weitek_pagehandler;
}

/* ---- setup ---- */

static const Bitu weitek_base = 0xC0000000UL;
static const Bitu weitek_pages = 0x2000000UL >> 12UL;	/* "The coprocessor will respond to memory addresses 0xC0000000-0xC1FFFFFF" */
static MEM_Callout_t weitek_mem = MEM_Callout_t_none;

static void clear(void) {
	set_context(0x03FF0000u);	/* all exceptions masked, so that the interrupt line is low */
	memset(wtk.r,0,sizeof(wtk.r));
}

static void Weitek_Reset(Section *sec) {
	(void)sec;//UNUSED
	if (enable_weitek) clear();
}

static bool ready = false;

void Weitek_ConfigChanged(void) {
	if (!ready) return;

	const Section_prop *section = static_cast<Section_prop *>(control->GetSection("dosbox"));
	const bool is_486 = CPU_ArchitectureType == CPU_ARCHTYPE_486OLD || CPU_ArchitectureType == CPU_ARCHTYPE_486NEW;
	const bool want = (is_486 || CPU_ArchitectureType == CPU_ARCHTYPE_386) && section->Get_bool("weitek");

	if (want == enable_weitek && (!want || is_486 == is_4167)) return;

	if (weitek_mem != MEM_Callout_t_none) {
		MEM_FreeCallout(weitek_mem);
		weitek_mem = MEM_Callout_t_none;
	}
	if (enable_weitek) clear();
	enable_weitek = want;
	is_4167 = is_486;

	if (want) {
		weitek_mem = MEM_AllocateCallout(MEM_TYPE_MB);
		if (weitek_mem == MEM_Callout_t_none) E_Exit("Unable to allocate memory callout for the Weitek coprocessor");

		MEM_CalloutObject *cb = MEM_GetCallout(weitek_mem);
		assert(cb != NULL);
		cb->Install(weitek_base >> 12UL,MEMMASK_Combine(MEMMASK_FULL,MEMMASK_Range(weitek_pages)),weitek_memio_cb);
		MEM_PutCallout(cb);

		clear();
		LOG(LOG_MISC,LOG_NORMAL)("Weitek %s coprocessor at %08lxh",is_4167 ? "4167" : "3167",(unsigned long)weitek_base);
	}
	PAGING_ClearTLB();
}

static void section_changed(Section *sec) {
	(void)sec;//UNUSED
	Weitek_ConfigChanged();
}

void Weitek_Init(void) {
	ready = true;
	control->GetSection("dosbox")->onpropchange.push_back(&section_changed);
	AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(Weitek_Reset));
	Weitek_ConfigChanged();
}

/* ---- save states ---- */

namespace {
class SerializeWeitek : public SerializeGlobalPOD {
public:
	SerializeWeitek() : SerializeGlobalPOD("Weitek") {}

	bool optional() const override { return true; }
	void missing() override { if (enable_weitek) clear(); }

private:
	static const uint8_t version = 1;

	void getBytes(std::ostream& stream) override {
		SerializeGlobalPOD::getBytes(stream);
		const uint8_t head[2] = { version, (uint8_t)(enable_weitek ? 1 : 0) };
		stream.write(reinterpret_cast<const char*>(head),sizeof(head));
		if (enable_weitek) stream.write(reinterpret_cast<const char*>(&wtk),sizeof(wtk));
	}

	void setBytes(std::istream& stream) override {
		SerializeGlobalPOD::setBytes(stream);
		uint8_t head[2] = { 0, 0 };
		stream.read(reinterpret_cast<char*>(head),sizeof(head));
		if (!stream || head[0] != version) {
			LOG_MSG("Weitek: save state version %u not supported, state not loaded",(unsigned int)head[0]);
			missing();
			return;
		}
		if ((head[1] != 0) != enable_weitek)
			LOG_MSG("Weitek: the machine of the save state %s the coprocessor, this one %s. See the setting \"weitek\"",
				head[1] ? "has" : "does not have",head[1] ? "does not" : "does");
		if (!head[1]) {
			missing();
			return;
		}
		decltype(wtk) w;
		stream.read(reinterpret_cast<char*>(&w),sizeof(w));
		if (stream && enable_weitek) wtk = w;	/* the interrupt line is in the state of the PIC */
	}
} dummy_weitek;
}
