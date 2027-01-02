/* x87, MMX and SSE of the 64-bit core (core_long.cpp) */

/* The x87 emulation takes the 32-bit linear address of its memory operands. It gets one of a page that is not used in long
 * mode, mapped to a buffer here for the moment. */
const uint32_t WINDOW_PAGE = 0xFFFFDu;
alignas(16) uint8_t window[4096];

class Window {
public:
	Window() {
		read = paging.tlb.read[WINDOW_PAGE]; write = paging.tlb.write[WINDOW_PAGE];
		paging.tlb.read[WINDOW_PAGE] = paging.tlb.write[WINDOW_PAGE] = (HostPt)((uintptr_t)window - ((uintptr_t)WINDOW_PAGE << 12u));
	}
	~Window() { paging.tlb.read[WINDOW_PAGE] = read; paging.tlb.write[WINDOW_PAGE] = write; }
	static PhysPt Address() { return WINDOW_PAGE << 12u; }
private:
	HostPt read,write;
};

void ReadBlock(uint8_t *to,const uint8_t seg,const uint64_t off,const unsigned int size) {
	const uint64_t la = Linear(seg,off,size,false);
	unsigned int i = 0;
	for (;i + 8u <= size;i += 8u) host_writeq(to + i,ReadLinear<uint64_t>(la + i,m.user,seg));
	for (;i + 2u <= size;i += 2u) host_writew(to + i,ReadLinear<uint16_t>(la + i,m.user,seg));
}
void WriteBlock(const uint8_t *from,const uint8_t seg,const uint64_t off,const unsigned int size) {
	const uint64_t la = Linear(seg,off,size,true);
	unsigned int i = 0;
	CheckWrite(la,size,m.user,seg);
	for (;i + 8u <= size;i += 8u) WriteLinear<uint64_t>(la + i,host_readq(from + i),m.user,seg);
	for (;i + 2u <= size;i += 2u) WriteLinear<uint16_t>(la + i,host_readw(from + i),m.user,seg);
}

/* the size of the memory operand of an x87 instruction. 0: there is none with this number */
unsigned int OperandSizeX87(const unsigned int esc,const unsigned int n,bool &store) {
	static const uint8_t size[8][8] = {
		{ 4,4,4,4,4,4,4,4 },{ 4,0,4,4,28,2,28,2 },{ 4,4,4,4,4,4,4,4 },{ 4,0,4,4,0,10,0,10 },
		{ 8,8,8,8,8,8,8,8 },{ 8,0,8,8,108,0,108,2 },{ 2,2,2,2,2,2,2,2 },{ 2,0,2,2,10,8,10,8 } };
	static const uint8_t stores[8] = { 0,0xCC,0,0x8E,0,0xCE,0,0xCE };
	store = (stores[esc] >> n) & 1u;
	unsigned int s = size[esc][n];
	if (n == 1 && (esc == 3 || esc == 5 || esc == 7) && CPU_HasFISTTP()) return esc == 3 ? 4 : esc == 5 ? 8 : 2;
	if (m.pre.os == 2 && s == 28) s = 14;
	if (m.pre.os == 2 && s == 108) s = 94;
	return s;
}

/* D8 to DF */
void X87(const unsigned int esc) {
	DecodeModRM(0);
	if (FPU_CoprocessorException()) Fault((uint8_t)cpu.exception.which);
	const unsigned int n = m.reg & 7u;
	if (FPU_Waits(esc,m.modrm) && FPU_NumericExceptionPending()) Fault(EXCEPTION_MF);

	const uint32_t insn = FPU_LAST_VALID | (m.no_prefix.os != 2 ? (uint32_t)FPU_LAST_BIG : 0u) | (esc << 8u) | m.modrm;
	if (m.mod == 3) {
		if (esc == 2 || esc == 3) reg_flags = (Bitu)(uint32_t)Flags(); /* FCMOVcc */
		switch (esc) {
			case 0: FPU_ESC0_Normal(m.modrm); break;
			case 1: FPU_ESC1_Normal(m.modrm); break;
			case 2: FPU_ESC2_Normal(m.modrm); break;
			case 3: FPU_ESC3_Normal(m.modrm); break;
			case 4: FPU_ESC4_Normal(m.modrm); break;
			case 5: FPU_ESC5_Normal(m.modrm); break;
			case 6: FPU_ESC6_Normal(m.modrm); break;
			default:
				if (m.modrm == 0xE0) { SetReg(RAX,(uint16_t)fpu.sw); return; } /* FNSTSW AX */
				FPU_ESC7_Normal(m.modrm);
				break;
		}
		if ((esc == 3 || esc == 7) && (n == 5 || n == 6)) { /* FCOMI and the like: their flags go to EFLAGS */
			FillFlags();
			SetFlagBits(FLAGS_ARITH,(uint32_t)reg_flags & (FLAG_CF|FLAG_PF|FLAG_ZF));
		}
		if (FPU_UpdatesPointers(esc,m.modrm)) {
			fpu_last.insn = insn;
			fpu_last.eip = (uint32_t)m.ip;
			fpu_last.cs = cpu_long.seg[cs].selector;
		}
		return;
	}

	bool store;
	const unsigned int size = OperandSizeX87(esc,n,store);
	if (size == 0) Fault(EXCEPTION_UD);
	if (store) CheckWrite(Linear(m.ea_seg,m.ea,size,true),size,m.user,m.ea_seg);
	/* a store that an exception stops leaves the memory as it was: read it first */
	ReadBlock(window,m.ea_seg,m.ea,size);
	{
		const Window w;
		const PhysPt a = Window::Address();
		switch (esc) {
			case 0: FPU_ESC0_EA(m.modrm,a); break;
			case 1: FPU_ESC1_EA(m.modrm,a,m.pre.os == 2); break;
			case 2: FPU_ESC2_EA(m.modrm,a); break;
			case 3: FPU_ESC3_EA(m.modrm,a); break;
			case 4: FPU_ESC4_EA(m.modrm,a); break;
			case 5: FPU_ESC5_EA(m.modrm,a,m.pre.os == 2); break;
			case 6: FPU_ESC6_EA(m.modrm,a); break;
			default: FPU_ESC7_EA(m.modrm,a); break;
		}
	}
	if (store) WriteBlock(window,m.ea_seg,m.ea,size);
	if (FPU_UpdatesPointers(esc,m.modrm)) {
		fpu_last.insn = insn;
		fpu_last.eip = (uint32_t)m.ip;
		fpu_last.cs = cpu_long.seg[cs].selector;
		fpu_last.ea = (uint32_t)m.ea;
		fpu_last.ds_base = 0;
		fpu_last.ds = cpu_long.seg[m.ea_seg].selector;
	}
}

/************************************************************************ MMX and SSE */

inline XMM_Reg &Xmm(const unsigned int i) { return i < 8 ? fpu.xmmreg[i] : m.xmm8[i - 8u]; }

inline void CheckSSE() {
	if (!CPU_SSE() || (cpu.cr0 & CR0_FPUEMULATION)) Fault(EXCEPTION_UD);
	if (cpu.cr0 & CR0_TASKSWITCH) Fault(EXCEPTION_NM);
}
[[noreturn]] void SimdException() { Fault((cpu.cr4 & 0x400u) ? EXCEPTION_XM : EXCEPTION_UD); }
inline void CheckMMX() {
	if (MMX_CoprocessorException()) Fault((uint8_t)cpu.exception.which);
	if (FPU_NumericExceptionPending()) Fault(EXCEPTION_MF);
}

void Fxsave() {
	NeedMemory();
	if (cpu.cr0 & (CR0_FPUEMULATION | CR0_TASKSWITCH)) Fault(EXCEPTION_NM);
	if (Linear(m.ea_seg,m.ea,512,true) & 15u) Fault(EXCEPTION_GP);
	ReadBlock(window,m.ea_seg,m.ea,512);
	{ const Window w; CPU_FXSAVE(Window::Address()); }
	if (!(fpu.sw & 0x80u) && !CPU_IsCoreI7()) { /* AMD's CPUs have the pointers there only with an exception */
		memset(window + 6,0,18);
	}
	else if (m.pre.os == 8) { /* the 64-bit form has no selectors. DOSBox-X keeps 32 bits of the addresses */
		memset(window + 12,0,4);
		memset(window + 20,0,4);
	}
	if (m.l64) for (unsigned int i=0;i < 8;i++) memcpy(window + 288 + i * 16u,&m.xmm8[i],16);
	WriteBlock(window,m.ea_seg,m.ea,m.l64 ? 416 : 288);
}
void Fxrstor() {
	NeedMemory();
	if (cpu.cr0 & (CR0_FPUEMULATION | CR0_TASKSWITCH)) Fault(EXCEPTION_NM);
	if (Linear(m.ea_seg,m.ea,512,false) & 15u) Fault(EXCEPTION_GP);
	ReadBlock(window,m.ea_seg,m.ea,512);
	if (host_readd(window + 24) & ~(uint32_t)CPU_MXCSR_MASK) Fault(EXCEPTION_GP);
	{ const Window w; CPU_FXRSTOR(Window::Address()); }
	if (m.l64) for (unsigned int i=0;i < 8;i++) memcpy(&m.xmm8[i],window + 288 + i * 16u,16);
}

void Group15() { /* 0F AE */
	DecodeModRM(0);
	const unsigned int n = m.reg & 7u;
	if (m.pre.p66 || m.pre.rep) Fault(EXCEPTION_UD);
	if (m.mod == 3) {
		if (n < 5) Fault(EXCEPTION_UD);
		return; /* LFENCE, MFENCE, SFENCE */
	}
	switch (n) {
		case 0: Fxsave(); break;
		case 1: Fxrstor(); break;
		case 2: {
			CheckSSE();
			const uint32_t v = Read<uint32_t>(m.ea_seg,m.ea);
			if (v & ~(uint32_t)CPU_MXCSR_MASK) Fault(EXCEPTION_GP);
			fpu.mxcsr = v;
			break;
		}
		case 3:
			CheckSSE();
			Write<uint32_t>(m.ea_seg,m.ea,fpu.mxcsr);
			break;
		case 7: Read<uint8_t>(m.ea_seg,m.ea); break; /* CLFLUSH */
		default: Fault(EXCEPTION_UD);
	}
}

/* those that have a general register: 64-bit ones with REX.W, or one of R8 to R15. false: another one */
bool SSEWithRegister(const uint8_t op) {
	const bool wide = m.pre.os == 8;
	const uint8_t prefix = m.pre.rep ? m.pre.rep : m.pre.p66 ? 0x66 : 0;
	switch (op) {
		case 0x2A: { /* CVTSI2SS, CVTSI2SD */
			if (!m.pre.rep) return false;
			DecodeModRM(0);
			CheckSSE();
			const uint64_t v = wide ? ReadRM<uint64_t>() : ReadRM<uint32_t>();
			const uint32_t v32 = (uint32_t)v;
			XMM_Reg &d = Xmm(m.reg);
			if (prefix == 0xF3) {
				if (wide ? SSEFP_FromInt64(d.u32,v) : SSEFP_FromInt(d.u32,&v32,1)) SimdException();
			}
			else if (wide ? SSEFP_FromInt64(d.u64,v) : SSEFP_FromInt(d.u64,&v32,1)) SimdException();
			return true;
		}
		case 0x2C:
		case 0x2D: { /* CVTTSS2SI, CVTTSD2SI, CVTSS2SI, CVTSD2SI */
			if (!m.pre.rep) return false;
			DecodeModRM(0);
			CheckSSE();
			const bool trunc = op == 0x2C;
			uint64_t r = 0;
			uint32_t r32 = 0;
			bool stop;
			if (prefix == 0xF3) {
				const uint32_t v = m.mod == 3 ? Xmm(m.rm).u32[0] : Read<uint32_t>(m.ea_seg,m.ea);
				stop = wide ? SSEFP_ToInt64(r,v,trunc) : SSEFP_ToInt(&r32,&v,1,trunc);
			}
			else {
				const uint64_t v = m.mod == 3 ? Xmm(m.rm).u64[0] : Read<uint64_t>(m.ea_seg,m.ea);
				stop = wide ? SSEFP_ToInt64(r,v,trunc) : SSEFP_ToInt(&r32,&v,1,trunc);
			}
			if (stop) SimdException();
			SetReg(m.reg,wide ? r : (uint64_t)r32);
			return true;
		}
		case 0x50: { /* MOVMSKPS, MOVMSKPD */
			DecodeModRM(0);
			if (m.mod != 3 || m.pre.rep) Fault(EXCEPTION_UD);
			CheckSSE();
			const XMM_Reg &s = Xmm(m.rm);
			uint32_t r = 0;
			if (prefix) r = (uint32_t)(s.u64[0] >> 63u) | ((uint32_t)(s.u64[1] >> 63u) << 1u);
			else for (unsigned int i=0;i < 4;i++) r |= (s.u32[i] >> 31u) << i;
			SetReg(m.reg,r);
			return true;
		}
		case 0x6E: { /* MOVD, MOVQ from a general register or memory */
			if (m.pre.rep) Fault(EXCEPTION_UD);
			DecodeModRM(0);
			if (prefix) CheckSSE(); else CheckMMX();
			const uint64_t v = wide ? ReadRM<uint64_t>() : ReadRM<uint32_t>();
			if (prefix) { XMM_Reg &d = Xmm(m.reg); d.u64[0] = v; d.u64[1] = 0; }
			else { EnterMMX(); reg_mmx[m.reg & 7u]->q = v; reg_mmx[m.reg & 7u]->fpu.e = 0xFFFF; }
			return true;
		}
		case 0x7E: {
			if (prefix == 0xF3) return false;
			if (m.pre.rep) Fault(EXCEPTION_UD);
			DecodeModRM(0);
			if (prefix) CheckSSE(); else CheckMMX();
			const uint64_t v = prefix ? Xmm(m.reg).u64[0] : reg_mmx[m.reg & 7u]->q;
			if (wide) WriteRM<uint64_t>(v); else WriteRM<uint32_t>((uint32_t)v);
			if (!prefix) EnterMMX();
			return true;
		}
		case 0xC3: { /* MOVNTI */
			DecodeModRM(0);
			if (m.mod == 3 || prefix) Fault(EXCEPTION_UD);
			if (wide) Write<uint64_t>(m.ea_seg,m.ea,R()[m.reg]); else Write<uint32_t>(m.ea_seg,m.ea,(uint32_t)R()[m.reg]);
			return true;
		}
		case 0xC4: { /* PINSRW */
			if (m.pre.rep) Fault(EXCEPTION_UD);
			DecodeModRM(1);
			const uint8_t n = Fetchb();
			if (prefix) CheckSSE(); else CheckMMX();
			const uint16_t v = m.mod == 3 ? (uint16_t)R()[m.rm] : Read<uint16_t>(m.ea_seg,m.ea);
			if (prefix) {
				uint64_t &d = Xmm(m.reg).u64[(n >> 2u) & 1u];
				d = (d & ~((uint64_t)0xFFFFu << ((n & 3u) * 16u))) | ((uint64_t)v << ((n & 3u) * 16u));
			}
			else {
				EnterMMX();
				MMX_reg &d = *reg_mmx[m.reg & 7u];
				d.q = (d.q & ~((uint64_t)0xFFFFu << ((n & 3u) * 16u))) | ((uint64_t)v << ((n & 3u) * 16u));
				d.fpu.e = 0xFFFF;
			}
			return true;
		}
		case 0xC5: { /* PEXTRW */
			DecodeModRM(1);
			const uint8_t n = Fetchb();
			if (m.mod != 3 || m.pre.rep) Fault(EXCEPTION_UD);
			if (prefix) CheckSSE(); else CheckMMX();
			const uint64_t v = prefix ? Xmm(m.rm).u64[(n >> 2u) & 1u] : reg_mmx[m.rm & 7u]->q;
			if (!prefix) EnterMMX();
			SetReg(m.reg,(uint32_t)(uint16_t)(v >> ((n & 3u) * 16u)));
			return true;
		}
		case 0xD7: { /* PMOVMSKB */
			DecodeModRM(0);
			if (m.mod != 3 || m.pre.rep) Fault(EXCEPTION_UD);
			if (prefix) CheckSSE(); else CheckMMX();
			uint32_t r = 0;
			for (unsigned int i=0;i < (prefix ? 16u : 8u);i++) {
				const uint64_t q = prefix ? Xmm(m.rm).u64[i >> 3u] : (uint64_t)reg_mmx[m.rm & 7u]->q;
				r |= (uint32_t)((q >> ((i & 7u) * 8u + 7u)) & 1u) << i;
			}
			if (!prefix) EnterMMX();
			SetReg(m.reg,r);
			return true;
		}
		case 0xF7: { /* MASKMOVQ, MASKMOVDQU */
			DecodeModRM(0);
			if (m.mod != 3 || m.pre.rep) Fault(EXCEPTION_UD);
			if (prefix) CheckSSE(); else CheckMMX();
			const uint8_t seg = m.pre.seg != NO_SEG ? m.pre.seg : (uint8_t)ds;
			const uint64_t to = R()[RDI];
			if (!prefix) EnterMMX();
			for (unsigned int pass=0;pass < 2;pass++) { /* the faults come before the first write */
				for (unsigned int i=0;i < (prefix ? 16u : 8u);i++) {
					const uint64_t mask = prefix ? Xmm(m.rm).u64[i >> 3u] : (uint64_t)reg_mmx[m.rm & 7u]->q;
					const uint64_t v = prefix ? Xmm(m.reg).u64[i >> 3u] : (uint64_t)reg_mmx[m.reg & 7u]->q;
					if (!((mask >> ((i & 7u) * 8u + 7u)) & 1u)) continue;
					const uint64_t off = (to + i) & SizeMask(m.pre.as);
					if (pass == 0) CheckWrite(Linear(seg,off,1,true),1,m.user,seg);
					else Write<uint8_t>(seg,off,(uint8_t)(v >> ((i & 7u) * 8u)));
				}
			}
			return true;
		}
		default:
			return false;
	}
}

/* the second half of an operand can be beyond 4 GB in compatibility mode. It does not go on at 0 */
inline uint64_t MediaOffset(const uint64_t off) {
	if (GCC_UNLIKELY(!m.l64 && off > 0xFFFFFFFFu)) Fault(m.ea_seg == ss ? EXCEPTION_SS : EXCEPTION_GP);
	return off;
}

/* The other ones run the code of the normal core (core_normal/prefix_0f_mmx.h) with the names that it uses */
#undef EXCEPTION
#undef RUNEXCEPTION
#undef GetRM
#undef GetEAa
#undef LoadMb
#undef LoadMw
#undef LoadMd
#undef LoadMq
#undef SaveMb
#undef SaveMw
#undef SaveMd
#undef SaveMq
#undef SSE_LoadMq
#undef SSE_SaveMq
#define EXCEPTION(n)		Fault((uint8_t)(n))
#define RUNEXCEPTION()		Fault((uint8_t)cpu.exception.which,(uint32_t)cpu.exception.error)
#define GetRM			const uint8_t rm = m.modrm
#define GetEAa			const uint64_t eaa = m.ea; (void)eaa
#define GetEArd			uint32_t unused_ear = 0,*eard = &unused_ear	/* see SSEWithRegister() */
#define LoadMb(off)		Read<uint8_t>(m.ea_seg,MediaOffset(off))
#define LoadMw(off)		Read<uint16_t>(m.ea_seg,MediaOffset(off))
#define LoadMd(off)		Read<uint32_t>(m.ea_seg,MediaOffset(off))
#define LoadMq(off)		Read<uint64_t>(m.ea_seg,MediaOffset(off))
#define SaveMb(off,val)		Write<uint8_t>(m.ea_seg,MediaOffset(off),(uint8_t)(val))
#define SaveMw(off,val)		Write<uint16_t>(m.ea_seg,MediaOffset(off),(uint16_t)(val))
#define SaveMd(off,val)		Write<uint32_t>(m.ea_seg,MediaOffset(off),(uint32_t)(val))
#define SaveMq(off,val)		Write<uint64_t>(m.ea_seg,MediaOffset(off),(uint64_t)(val))
#define SSE_LoadMq		LoadMq
#define SSE_SaveMq		SaveMq
#undef SSE_REQUIRE_ALIGNMENT
#define SSE_REQUIRE_ALIGNMENT(off) ((Linear(m.ea_seg,off,16,false) & 15u) == 0)
#define CASE_0F_MMX(x)		case x:
#define BaseDS			0
#define TEST_PREFIX_ADDR	1
#define XMM_G(i)		Xmm(((void)(i),m.reg))
#define XMM_E(i)		Xmm(((void)(i),m.rm))
#define MEDIA_ADDRESS		uint64_t
#define MEDIA_OPCODE3()	op3
#define MEDIA_IMMEDIATE()	Fetchb()
#define MEDIA_SIZE()		m.pre.os
#define MEDIA_GET_E(v,size)	WITH_SIZE(size,(v) = Reg<T>(m.rm))
#define MEDIA_SET_E(v,size)	SetReg(m.rm,(size) == 8 ? (uint64_t)(v) : (uint64_t)(uint32_t)(v))
#define MEDIA_G32()		((uint32_t)R()[m.reg])
#define MEDIA_SET_G(v,size)	do { if ((size) == 2) SetReg(m.reg,(uint16_t)(v)); else SetReg(m.reg,(uint32_t)(v)); } while (0)
#define MEDIA_LENGTH(n,r)	(m.pre.os == 8 ? R()[n] : (uint64_t)(int64_t)(int32_t)R()[n])
#define MEDIA_SET_ECX(v)	SetReg(RCX,(uint32_t)(v))
#define MEDIA_SET_FLAGS(f)	SetFlagBits(FLAGS_ARITH,(f))

const uint32_t AddrMaskTable[2] = { 0x0000ffffu,0xffffffffu };

inline bool HasImm8(const uint8_t op) { return (op >= 0x70 && op <= 0x73) || op == 0xC2 || op == 0xC6 || op == 0x0F || op == 0x3A; }

void SSE(const uint8_t op) {
	if (SSEWithRegister(op)) return;
	const uint8_t last_prefix = m.pre.rep == 0xF3 ? MP_F3 : m.pre.rep == 0xF2 ? MP_F2 : m.pre.p66 ? MP_66 : MP_NONE;
	uint8_t op3 = 0;
	bool mmx = op >= 0x60 && op != 0xC2 && op != 0xC6;
	if (op == 0x38 || op == 0x3A) {
		if (!CPU_HasSSE4()) Fault(EXCEPTION_UD);
		op3 = Fetchb();
		mmx = op == 0x3A ? op3 == 0x0F : op3 <= 0x0B || (op3 >= 0x1C && op3 <= 0x1E);	/* SSSE3 */
	}
	if (op != 0x77 && op != 0x0E) DecodeModRM(HasImm8(op) ? 1u : 0u);
	if (m.mod != 3 && (op == 0x11 || op == 0x7F)) { /* unaligned stores: the fault of the second page comes first */
		const unsigned int size = op == 0x7F ? (last_prefix == MP_NONE ? 8u : 16u) : last_prefix == MP_F3 ? 4u : last_prefix == MP_F2 ? 8u : 16u;
		const uint64_t la = Linear(m.ea_seg,m.ea,size,true);
		if (((unsigned int)la & 0xFFFu) + size > 0x1000u && CPU_SSE() && !(cpu.cr0 & (CR0_FPUEMULATION | CR0_TASKSWITCH)))
			CheckWrite(la,size,m.user,m.ea_seg);
	}
	/* the MMX instructions wait for x87 exceptions */
	if (last_prefix == MP_NONE && mmx && !(cpu.cr0 & (CR0_FPUEMULATION | CR0_TASKSWITCH)) &&
		FPU_NumericExceptionPending()) Fault(EXCEPTION_MF);

	switch (op) {
		#include "../core_normal/prefix_0f_mmx.h"
		default:
		illegal_opcode:
			Fault(EXCEPTION_UD);
	}
	if (op == 0x2E || op == 0x2F) SetFlagBits(FLAGS_ARITH,(uint32_t)reg_flags & FLAGS_ARITH); /* COMISS and the like */
}
