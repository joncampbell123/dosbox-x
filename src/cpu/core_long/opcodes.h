/* The instructions of the 64-bit core (core_long.cpp). A function returns true if it has set RIP itself */

/************************************************************************ string instructions */

#ifndef C_HEAVY_DEBUG
#define C_HEAVY_DEBUG 0
#endif

inline uint64_t Index(const unsigned int r) { return R()[r] & SizeMask(m.pre.as); }
inline void SetIndex(const unsigned int r,const uint64_t v) {
	if (m.pre.as == 8) R()[r] = v;
	else if (m.pre.as == 4) R()[r] = (uint32_t)v;
	else SetReg(r,(uint16_t)v);
}
inline uint8_t SourceSegment() { return m.pre.seg != NO_SEG ? m.pre.seg : (uint8_t)ds; }

/* how many elements fit in the page of la, going up */
inline uint64_t ElementsInPage(const uint64_t la,const unsigned int size) { return (0x1000u - ((unsigned int)la & 0xFFFu)) / size; }

/* MOVS and STOS from memory to memory, many elements at once. 0: one at a time */
template <typename T> uint64_t Bulk(const bool move,uint64_t count) {
	if (count < 4 || (cpu_long.rflags & FLAG_DF) || m.slow) return 0;
	const uint64_t di = Index(RDI),si = Index(RSI);
	if (m.pre.as != 8 && ((di + count * sizeof(T)) > SizeMask(m.pre.as) || (move && (si + count * sizeof(T)) > SizeMask(m.pre.as)))) return 0;
	const uint64_t to = Linear(es,di,sizeof(T),true);
	count = std::min(count,ElementsInPage(to,sizeof(T)));
	if (!m.l64 && !m.flat[es][1]) return 0;
	const uint8_t seg = SourceSegment();
	uint8_t *from = NULL;
	if (move) {
		const uint64_t la = Linear(seg,si,sizeof(T),false);
		if (!m.l64 && !m.flat[seg][0]) return 0;
		count = std::min(count,ElementsInPage(la,sizeof(T)));
		if (count < 4) return 0;
		const TLBEntry e = Lookup(la,TLB_READ,m.user,seg);
		if (!e.host) return 0;
		from = e.host + (la & 0xFFFu);
	}
	if (count < 4) return 0;
	const TLBEntry e = Lookup(to,TLB_WRITE,m.user,es);
	if (!e.host) return 0;
	uint8_t * const p = e.host + (to & 0xFFFu);
	const size_t bytes = (size_t)count * sizeof(T);
	if (move) {
		if (p > from && p < from + bytes) return 0; /* the copy reads what it wrote */
		memmove(p,from,bytes);
		SetIndex(RSI,si + bytes);
	}
	else if (sizeof(T) == 1) memset(p,(int)(R()[RAX] & 0xFFu),bytes);
	else for (size_t i=0;i < bytes;i += sizeof(T)) HostWrite(p + i,Acc<T>());
	SetIndex(RDI,di + bytes);
	return count;
}

template <typename T> void StringElement(const uint8_t op) {
	const uint64_t step = (cpu_long.rflags & FLAG_DF) ? (uint64_t)0u - sizeof(T) : (uint64_t)sizeof(T);
	const uint64_t si = Index(RSI),di = Index(RDI);
	switch (op & 0xFEu) {
		case 0xA4: /* MOVS */
			Write<T>(es,di,Read<T>(SourceSegment(),si));
			SetIndex(RSI,si + step); SetIndex(RDI,di + step);
			break;
		case 0xA6: { /* CMPS */
			const T a = Read<T>(SourceSegment(),si),b = Read<T>(es,di);
			Sub<T>(a,b,0);
			SetIndex(RSI,si + step); SetIndex(RDI,di + step);
			break;
		}
		case 0xAA: /* STOS */
			Write<T>(es,di,Acc<T>());
			SetIndex(RDI,di + step);
			break;
		case 0xAC: { /* LODS */
			const T v = Read<T>(SourceSegment(),si);
			if (sizeof(T) == 1) R()[RAX] = (R()[RAX] & ~(uint64_t)0xFFu) | (uint8_t)v;
			else SetReg(RAX,v);
			SetIndex(RSI,si + step);
			break;
		}
		default: { /* SCAS */
			const T b = Read<T>(es,di);
			Sub<T>(Acc<T>(),b,0);
			SetIndex(RDI,di + step);
			break;
		}
	}
}
template <typename T> void PortElement(const bool out) {
	const uint64_t step = (cpu_long.rflags & FLAG_DF) ? (uint64_t)0u - sizeof(T) : (uint64_t)sizeof(T);
	const uint16_t port = (uint16_t)R()[RDX];
	if (out) {
		const uint64_t si = Index(RSI);
		PortWrite(port,Read<T>(SourceSegment(),si));
		SetIndex(RSI,si + step);
	}
	else {
		const uint64_t di = Index(RDI),la = Linear(es,di,sizeof(T),true);
		CheckWrite(la,sizeof(T),m.user,es);
		WriteLinear<T>(la,PortRead(port,T()),m.user,es);
		SetIndex(RDI,di + step);
	}
}

/* with REP the count goes down with every element, so that a fault or an interrupt can stop it: RIP stays then */
inline bool StringStops() { return (CPU_Cycles <= 0 && !mustCompleteInstruction) || m.slow || ((cpu_long.rflags & FLAG_IF) && PIC_IRQCheck); }

template <typename T> bool String(const uint8_t op) {
	const bool fill = (op & 0xFEu) == 0xA4 || (op & 0xFEu) == 0xAA,compare = (op & 0xFEu) == 0xA6 || (op & 0xFEu) == 0xAE;
	if (!m.pre.rep) {
		StringElement<T>(op);
		return false;
	}
	for (;;) {
		uint64_t count = Index(RCX);
		if (count == 0) return false;
		uint64_t done = fill ? Bulk<T>((op & 0xFEu) == 0xA4,count) : 0;
		if (done != 0) CPU_Cycles -= (cpu_cycles_count_t)(done >> 2u);
		else {
			StringElement<T>(op);
			done = 1;
			CPU_Cycles--;
		}
		count -= done;
		SetIndex(RCX,count);
		if (count == 0 || (compare && GetZF() != (m.pre.rep == 0xF3))) return false;
		if (StringStops()) return true;
	}
}
template <typename T> bool PortString(const uint8_t op) { /* INS, OUTS */
	CheckIO((uint16_t)R()[RDX],sizeof(T));
	if (!m.pre.rep) {
		PortElement<T>((op & 2u) != 0);
		return false;
	}
	for (;;) {
		const uint64_t count = Index(RCX);
		if (count == 0) return false;
		PortElement<T>((op & 2u) != 0);
		CPU_Cycles--;
		SetIndex(RCX,count - 1u);
		if (count == 1) return false;
		if (StringStops()) return true;
	}
}

/************************************************************************ 0F xx */

/* the bit that BT, BTS, BTR and BTC mean: with a register as the bit number the operand in memory is a long string */
template <typename T> void BitTest(const unsigned int op,const uint64_t n,const bool from_register) {
	const unsigned int bits = Bits_<T>();
	const T bit = (T)((T)1u << (n & (bits - 1u)));
	if (from_register && m.mod != 3) {
		const int64_t index = (int64_t)Sext<T>((T)n) >> (bits == 64u ? 6u : bits == 32u ? 5u : 4u);
		m.ea = (m.ea + (uint64_t)index * sizeof(T)) & SizeMask(m.pre.as);
	}
	T old = 0;
	if (op == 0) old = ReadRM<T>();
	else ModifyRM<T>([&](const T v) { old = v; return op == 1 ? (T)(v | bit) : op == 2 ? (T)(v & (T)~bit) : (T)(v ^ bit); });
	SetFlagBits(FLAG_CF,(old & bit) ? (uint32_t)FLAG_CF : 0u);
}

template <typename T> void BitScan(const bool reverse) {
	const T v = ReadRM<T>();
	if (v == 0) { SetFlagBits(FLAG_ZF,FLAG_ZF); return; } /* the destination stays as it is */
	unsigned int n;
	if (reverse) { n = Bits_<T>() - 1u; while (!((v >> n) & 1u)) n--; }
	else { n = 0; while (!((v >> n) & 1u)) n++; }
	SetReg(m.reg,(T)n);
	SetFlagBits(FLAG_ZF,0);
}

template <typename T> void CompareExchange() {
	const T a = Acc<T>(),s = Reg<T>(m.reg);
	T old = 0;
	if (m.mod == 3) {
		old = Reg<T>(m.rm);
		if (old == a) SetReg(m.rm,s); /* otherwise the upper half of a 32-bit one stays as well */
	}
	else ModifyRM<T>([&](const T v) { old = v; return v == a ? s : v; });
	Sub<T>(a,old,0);
	if (old != a) {
		if (sizeof(T) == 1) R()[RAX] = (R()[RAX] & ~(uint64_t)0xFFu) | (uint8_t)old;
		else SetReg(RAX,old);
	}
}
/* with REX.W. It writes in any case, as the CPUs do */
void CompareExchange16() {
	const uint64_t la = Linear(m.ea_seg,m.ea,16,true);
	if (la & 15u) Fault(EXCEPTION_GP);
	CheckWrite(la,16,m.user,m.ea_seg);
	const uint64_t low = ReadLinear<uint64_t>(la,m.user,m.ea_seg),high = ReadLinear<uint64_t>(la + 8u,m.user,m.ea_seg);
	const bool same = low == R()[RAX] && high == R()[RDX];
	WriteLinear<uint64_t>(la,same ? R()[RBX] : low,m.user,m.ea_seg);
	WriteLinear<uint64_t>(la + 8u,same ? R()[RCX] : high,m.user,m.ea_seg);
	if (!same) { R()[RAX] = low; R()[RDX] = high; }
	SetFlagBits(FLAG_ZF,same ? (uint32_t)FLAG_ZF : 0u);
}
template <typename T> void ExchangeAdd() {
	const T s = Reg<T>(m.reg);
	T old = 0;
	if (m.mod == 3) {
		old = Reg<T>(m.rm);
		const T sum = Add<T>(old,s,0);
		SetReg(m.reg,old);
		SetReg(m.rm,sum);
		return;
	}
	ModifyRM<T>([&](const T v) { old = v; return Add<T>(v,s,0); });
	SetReg(m.reg,old);
}

bool Opcode0F() {
	const uint8_t op = Fetchb();
	if (op >= 0x80 && op < 0x90) { /* Jcc */
		StackSize();
		const uint64_t offset = FetchBranch();
		if (!Condition(op & 15u)) return false;
		cpu_long.rip = BranchTarget(offset);
		return true;
	}
	if (op >= 0x40 && op < 0x50) { /* CMOVcc. A 32-bit one clears the upper half in any case */
		DecodeModRM(0);
		WITH_OS(
			const T v = ReadRM<T>();
			SetReg(m.reg,Condition(op & 15u) ? v : (T)R()[m.reg])
		);
		return false;
	}
	switch (op) {
		case 0x00: Group6(); return false;
		case 0x01: Group7(); return !cpu_long.active;
		case 0x02:
		case 0x03: { /* LAR, LSL */
			DecodeModRM(0);
			const uint16_t sel = ReadRM<uint16_t>();
			CPU_LongSegment s;
			uint32_t high = 0;
			const bool ok = LookAt(sel,s,high,op == 0x02 ? 'a' : 'l');
			if (ok) WITH_OS(SetReg(m.reg,(T)(op == 0x02 ? (high & 0xFFFF00u) : s.limit)));
			SetFlagBits(FLAG_ZF,ok ? (uint32_t)FLAG_ZF : 0u);
			return false;
		}
		case 0x05: Syscall(); return true;
		case 0x06: Ring0(); cpu_long.cr0 &= ~(uint64_t)CR0_TASKSWITCH; cpu.cr0 &= ~(Bitu)CR0_TASKSWITCH; return false; /* CLTS */
		case 0x07: Sysret(); return true;
		case 0x08:
		case 0x09: Ring0(); return false; /* INVD, WBINVD */
		case 0x0B: Fault(EXCEPTION_UD); /* UD2 */
		case 0x0D: DecodeModRM(0); NeedMemory(); return false; /* PREFETCH, PREFETCHW */
		case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F: DecodeModRM(0); return false; /* NOP, PREFETCHx */
		case 0x20:
		case 0x22: { /* MOV from and to CRn. The mod field is ignored */
			DecodeModRM(0);
			if (m.reg == 1 || (m.reg >= 5 && m.reg != 8)) Fault(EXCEPTION_UD);
			Ring0();
			if (op == 0x20) {
				const uint64_t v = ReadCR(m.reg);
				if (m.l64) SetReg(m.rm,v); else SetReg(m.rm,(uint32_t)v);
				return false;
			}
			WriteCR(m.reg,m.l64 ? R()[m.rm] : (uint32_t)R()[m.rm]);
			return !cpu_long.active;
		}
		case 0x21:
		case 0x23: DecodeModRM(0); MoveDR(op == 0x23); return false;
		case 0x30: WriteMSR(); return false;
		case 0x31: { /* RDTSC */
			if ((cpu_long.cr4 & 4u) && m.cpl != 0) Fault(EXCEPTION_GP);
			const uint64_t t = (uint64_t)CPU_RDTSC();
			SetReg(RAX,(uint32_t)t); SetReg(RDX,(uint32_t)(t >> 32u));
			return false;
		}
		case 0x32: ReadMSR(); return false;
		case 0x33: /* RDPMC */
			if (m.cpl != 0 && !(cpu_long.cr4 & 0x100u)) Fault(EXCEPTION_GP);
			ToLow();
			if (!CPU_RDPMC()) Fault(EXCEPTION_GP);
			SetReg(RAX,(uint32_t)reg_eax); SetReg(RDX,(uint32_t)reg_edx);
			return false;
		case 0x34: Sysenter(); return true;
		case 0x35: Sysexit(); return true;
		case 0xA0: StackSize(); WITH_OS(Push<T>((T)cpu_long.seg[fs].selector)); return false;
		case 0xA8: StackSize(); WITH_OS(Push<T>((T)cpu_long.seg[gs].selector)); return false;
		case 0xA1:
		case 0xA9:
			StackSize();
			WITH_OS(const uint16_t sel = (uint16_t)Top<T>(); LoadSegment(op == 0xA1 ? fs : gs,sel); SetSP(R()[RSP] + sizeof(T)));
			return false;
		case 0xA2: /* CPUID */
			ToLow();
			CPU_CPUID();
			SetReg(RAX,(uint32_t)reg_eax); SetReg(RCX,(uint32_t)reg_ecx); SetReg(RDX,(uint32_t)reg_edx); SetReg(RBX,(uint32_t)reg_ebx);
			return false;
		case 0xA3: case 0xAB: case 0xB3: case 0xBB:
			DecodeModRM(0);
			WITH_OS(BitTest<T>((op >> 3u) & 3u,R()[m.reg],true));
			return false;
		case 0xBA: {
			DecodeModRM(1);
			if ((m.reg & 7u) < 4) Fault(EXCEPTION_UD);
			const uint8_t n = Fetchb();
			WITH_OS(BitTest<T>(m.reg & 3u,n,false));
			return false;
		}
		case 0xA4: case 0xA5: case 0xAC: case 0xAD: { /* SHLD, SHRD */
			DecodeModRM((op & 1u) ? 0u : 1u);
			const unsigned int n = (op & 1u) ? (unsigned int)(R()[RCX] & 0xFFu) : Fetchb();
			WITH_OS(const T s = Reg<T>(m.reg); ModifyRM<T>([&](const T v) { return ShiftDouble<T>(v,s,n,op >= 0xAC); }));
			return false;
		}
		case 0xAF: DecodeModRM(0); WITH_OS(const T v = ReadRM<T>(); SetReg(m.reg,IMul2<T>(Reg<T>(m.reg),v))); return false;
		case 0xAE: Group15(); return false;
		case 0xB0: DecodeModRM(0); CompareExchange<uint8_t>(); return false;
		case 0xB1: DecodeModRM(0); WITH_OS(CompareExchange<T>()); return false;
		case 0xB2: case 0xB4: case 0xB5: { /* LSS, LFS, LGS */
			DecodeModRM(0);
			NeedMemory();
			WITH_OS(
				const T v = Read<T>(m.ea_seg,m.ea);
				const uint16_t sel = Read<uint16_t>(m.ea_seg,(m.ea + sizeof(T)) & SizeMask(m.pre.as));
				LoadSegment(op == 0xB2 ? ss : op == 0xB4 ? fs : gs,sel);
				SetReg(m.reg,v)
			);
			return false;
		}
		case 0xB6: DecodeModRM(0); WITH_OS(SetReg(m.reg,(T)ReadRM<uint8_t>())); return false;
		case 0xB7: DecodeModRM(0); WITH_OS(SetReg(m.reg,(T)ReadRM<uint16_t>())); return false;
		case 0xBE: DecodeModRM(0); WITH_OS(SetReg(m.reg,(T)Sext<uint8_t>(ReadRM<uint8_t>()))); return false;
		case 0xBF: DecodeModRM(0); WITH_OS(SetReg(m.reg,(T)Sext<uint16_t>(ReadRM<uint16_t>()))); return false;
		case 0xBC:
		case 0xBD: DecodeModRM(0); WITH_OS(BitScan<T>(op == 0xBD)); return false;
		case 0xC0: DecodeModRM(0); ExchangeAdd<uint8_t>(); return false;
		case 0xC1: DecodeModRM(0); WITH_OS(ExchangeAdd<T>()); return false;
		case 0xC7: { /* CMPXCHG8B, CMPXCHG16B. The latter came later than the Opteron */
			DecodeModRM(0);
			if (m.mod == 3 || (m.reg & 7u) != 1 || (m.pre.os == 8 && !CPU_HasSSE4())) Fault(EXCEPTION_UD);
			if (m.pre.os == 8) { CompareExchange16(); return false; }
			const uint64_t a = (uint32_t)R()[RAX] | (R()[RDX] << 32u),b = (uint32_t)R()[RBX] | (R()[RCX] << 32u);
			uint64_t old = 0;
			ModifyRM<uint64_t>([&](const uint64_t v) { old = v; return v == a ? b : v; });
			if (old != a) { SetReg(RAX,(uint32_t)old); SetReg(RDX,(uint32_t)(old >> 32u)); }
			SetFlagBits(FLAG_ZF,old == a ? (uint32_t)FLAG_ZF : 0u);
			return false;
		}
		case 0xC8: case 0xC9: case 0xCA: case 0xCB: case 0xCC: case 0xCD: case 0xCE: case 0xCF: { /* BSWAP */
			const unsigned int r = (op & 7u) | ((m.pre.rex & 1u) << 3u);
			const uint64_t v = R()[r];
			uint64_t s = 0;
			if (m.pre.os == 2) { SetReg(r,(uint16_t)0); return false; } /* undefined, the CPUs give 0 */
			for (unsigned int i=0;i < m.pre.os;i++) s |= ((v >> (i * 8u)) & 0xFFu) << ((m.pre.os - 1u - i) * 8u);
			R()[r] = s;
			return false;
		}
		default:
			if (op >= 0x90 && op < 0xA0) { /* SETcc */
				DecodeModRM(0);
				WriteRM<uint8_t>(Condition(op & 15u) ? 1 : 0);
				return false;
			}
			SSE(op);
			return false;
	}
}

/************************************************************************ one byte opcodes */

template <typename T> void Group3() { /* F6, F7 */
	switch (m.reg & 7u) {
		case 0:
		case 1: { const T v = ReadRM<T>(); Logic<T>(v & FetchImm<T>()); break; }
		case 2: ModifyRM<T>([](const T v) { return (T)~v; }); break;
		case 3: ModifyRM<T>([](const T v) { return Sub<T>(0,v,0); }); break;
		case 4: Mul<T>(ReadRM<T>()); break;
		case 5: IMul<T>(ReadRM<T>()); break;
		case 6: Div<T>(ReadRM<T>()); break;
		default: IDiv<T>(ReadRM<T>()); break;
	}
}

bool Group5() { /* FF */
	DecodeModRM(0);
	switch (m.reg & 7u) {
		case 0:
		case 1: WITH_OS(ModifyRM<T>([](const T v) { return IncDec<T>(v,(m.reg & 7u) == 1); })); return false;
		case 2: { /* CALL */
			StackSize();
			uint64_t to = 0;
			WITH_OS(to = ReadRM<T>());
			JumpTo(to);
			WITH_OS(Push<T>((T)NextIP()));
			cpu_long.rip = to;
			return true;
		}
		case 4: { /* JMP */
			StackSize();
			uint64_t to = 0;
			WITH_OS(to = ReadRM<T>());
			JumpTo(to);
			cpu_long.rip = to;
			return true;
		}
		case 3:
		case 5: { /* far. AMD's CPUs have no 64-bit offset here */
			NeedMemory();
			if (m.pre.os == 8) m.pre.os = 4;
			uint64_t to = 0;
			WITH_OS(to = Read<T>(m.ea_seg,m.ea));
			const uint16_t sel = Read<uint16_t>(m.ea_seg,(m.ea + m.pre.os) & SizeMask(m.pre.as));
			if (m.pre.rex & 8u) m.pre.os = 8;
			FarTransfer(sel,to,(m.reg & 7u) == 3);
			return true;
		}
		case 6: { /* PUSH */
			StackSize();
			WITH_OS(Push<T>(ReadRM<T>()));
			return false;
		}
		default: Fault(EXCEPTION_UD);
	}
}

void Enter() {
	const uint16_t size = Fetch<uint16_t>();
	const unsigned int level = Fetchb() & 0x1Fu;
	StackSize();
	WITH_OS(
		uint64_t sp = R()[RSP];
		uint64_t bp = R()[RBP];
		sp -= sizeof(T);
		Write<T>(ss,StackOffset(sp),(T)R()[RBP]);
		const uint64_t frame = sp;
		if (level != 0) {
			for (unsigned int i=1;i < level;i++) {
				bp -= sizeof(T); sp -= sizeof(T);
				Write<T>(ss,StackOffset(sp),Read<T>(ss,StackOffset(bp)));
			}
			sp -= sizeof(T);
			Write<T>(ss,StackOffset(sp),(T)frame);
		}
		sp -= size;
		CheckWrite(Linear(ss,StackOffset(sp),1,true),1,m.user,ss);
		SetReg(RBP,(T)frame);
		SetSP(sp)
	);
}

void PopRM() { /* 8F: an address with RSP uses the value after the POP */
	StackSize();
	const uint64_t old = R()[RSP];
	uint64_t v = 0;
	WITH_OS(v = Top<T>(); SetSP(old + sizeof(T)));
	try {
		DecodeModRM(0);
		if ((m.reg & 7u) != 0) Fault(EXCEPTION_UD);
		WITH_OS(WriteRM<T>((T)v));
	}
	catch (const LongFault &) {
		R()[RSP] = old;
		throw;
	}
}

void Pushf() {
	StackSize();
	const uint64_t f = Flags() & ~(uint64_t)(FLAG_RF | FLAG_VM);
	WITH_OS(Push<T>((T)f));
}
void Popf() {
	StackSize();
	uint64_t f = 0;
	WITH_OS(f = Pop<T>());
	const uint64_t mask = AllowedFlags(m.cpl) & SizeMask(m.pre.os);
	SetFlags((Flags() & ~(mask | FLAG_RF)) | (f & mask));
	CheckIRQ();
}

/* the opcodes that only compatibility mode has */
bool Legacy(const uint8_t op) {
	if (m.l64) Fault(EXCEPTION_UD);
	switch (op) {
		case 0x06: case 0x0E: case 0x16: case 0x1E: WITH_OS(Push<T>((T)cpu_long.seg[(op >> 3u) & 3u].selector)); return false;
		case 0x07: case 0x17: case 0x1F:
			WITH_OS(const uint16_t sel = (uint16_t)Top<T>(); LoadSegment((op >> 3u) & 3u,sel); SetSP(R()[RSP] + sizeof(T)));
			return false;
		case 0x27: case 0x2F: case 0x37: case 0x3F: DecimalAdjust(op); return false;
		case 0x60: /* PUSHA */
			WITH_OS(
				const uint64_t sp = R()[RSP];
				CheckWrite(Linear(ss,StackOffset(sp - 8u * sizeof(T)),8u * sizeof(T),true),8u * sizeof(T),m.user,ss);
				for (unsigned int i=0;i < 8;i++) Push<T>((T)(i == RSP ? sp : R()[i]))
			);
			return false;
		case 0x61: /* POPA */
			WITH_OS(
				Top<T>(7u * sizeof(T));
				for (int i=7;i >= 0;i--) {
					const T v = Pop<T>();
					if (i != RSP) SetReg((unsigned int)i,v);
				}
			);
			return false;
		case 0x62: { /* BOUND */
			DecodeModRM(0);
			NeedMemory();
			WITH_OS(
				const int64_t i = (int64_t)Sext<T>(Reg<T>(m.reg));
				if (i < (int64_t)Sext<T>(Read<T>(m.ea_seg,m.ea)) || i > (int64_t)Sext<T>(Read<T>(m.ea_seg,(m.ea + sizeof(T)) & SizeMask(m.pre.as)))) Fault(5)
			);
			return false;
		}
		case 0x63: { /* ARPL */
			DecodeModRM(0);
			const uint16_t s = Reg<uint16_t>(m.reg);
			bool less = false;
			ModifyRM<uint16_t>([&](const uint16_t v) { less = (v & 3u) < (s & 3u); return less ? (uint16_t)((v & ~3u) | (s & 3u)) : v; });
			SetFlagBits(FLAG_ZF,less ? (uint32_t)FLAG_ZF : 0u);
			return false;
		}
		case 0x9A:
		case 0xEA: {
			uint64_t to = 0;
			WITH_OS(to = Fetch<T>());
			const uint16_t sel = Fetch<uint16_t>();
			FarTransfer(sel,to,op == 0x9A);
			return true;
		}
		case 0xC4: case 0xC5: { /* LES, LDS */
			DecodeModRM(0);
			NeedMemory();
			WITH_OS(
				const T v = Read<T>(m.ea_seg,m.ea);
				LoadSegment(op == 0xC4 ? es : ds,Read<uint16_t>(m.ea_seg,(m.ea + sizeof(T)) & SizeMask(m.pre.as)));
				SetReg(m.reg,v)
			);
			return false;
		}
		case 0xCE: /* INTO */
			if (!GetOF()) return false;
			Deliver(4,EVENT_SOFTWARE,0,NextIP());
			return true;
		case 0xD4: { /* AAM */
			const uint8_t base = Fetchb(),al = (uint8_t)R()[RAX];
			if (base == 0) Fault(0);
			SetReg(RAX,(uint16_t)(((al / base) << 8u) | (al % base)));
			SetResult<uint8_t>((uint8_t)(al % base),false,false);
			return false;
		}
		case 0xD5: { /* AAD */
			const uint8_t base = Fetchb();
			const uint8_t v = (uint8_t)(R()[RAX] + ((R()[RAX] >> 8u) & 0xFFu) * base);
			SetReg(RAX,(uint16_t)v);
			SetResult<uint8_t>(v,false,false);
			return false;
		}
		case 0xD6: R()[RAX] = (R()[RAX] & ~(uint64_t)0xFFu) | (GetCF() ? 0xFFu : 0u); return false; /* SALC */
		default: Fault(EXCEPTION_UD);
	}
}

/* the register in the low bits of an opcode */
inline unsigned int OpReg(const uint8_t op) { return (op & 7u) | ((m.pre.rex & 1u) << 3u); }

/* LOCK is only for these, with an operand in memory */
void CheckLock(const uint8_t op) {
	const uint8_t *p = m.p;
	const auto next = [&]() { while (p >= m.end) FetchMore(); return *p++; };
	bool ok = false;
	uint8_t rm = 0;
	if (op == 0x0F) {
		const uint8_t op2 = next();
		rm = next();
		ok = op2 == 0xAB || op2 == 0xB3 || op2 == 0xBB || op2 == 0xB0 || op2 == 0xB1 || op2 == 0xC0 || op2 == 0xC1 || op2 == 0xC7 ||
			(op2 == 0xBA && ((rm >> 3u) & 7u) >= 5);
	}
	else {
		if (op < 0x40) ok = (op & 7u) < 2 && (op >> 3u) != 7;
		else if ((op >= 0x80 && op <= 0x83) || op == 0x86 || op == 0x87 || op >= 0xF6) ok = true;
		if (ok) rm = next();
		const unsigned int n = (rm >> 3u) & 7u;
		if (op >= 0x80 && op <= 0x83) ok = n != 7;
		else if (op == 0xF6 || op == 0xF7) ok = n == 2 || n == 3;
		else if (op >= 0xF8) ok = op >= 0xFE && n < 2;
	}
	if (!ok || rm >= 0xC0) Fault(EXCEPTION_UD);
}

const struct PrefixTable {
	bool	is[256];
	PrefixTable() {
		for (unsigned int i=0;i < 256;i++)
			is[i] = (i & 0xE7u) == 0x26 || (i & 0xF0u) == 0x40 || (i & 0xFCu) == 0x64 || i == 0xF0 || i == 0xF2 || i == 0xF3;
	}
} prefix_table;
inline bool IsPrefix(const uint8_t op) { return prefix_table.is[op]; } /* 40 to 4F are none in 32-bit code, but may be asked here */

/* one instruction */
CORE_NOINLINE uint8_t TakePrefixes(uint8_t op) {
	for (;;op = Fetchb()) {
		if (m.l64) {
			if ((op & 0xF0u) == 0x40) { /* a REX prefix counts directly before the opcode */
				const uint8_t rex = op;
				op = Fetchb();
				if ((op & 0xF0u) == 0x40 || op == 0x26 || op == 0x2E || op == 0x36 || op == 0x3E || (op >= 0x64 && op <= 0x67) ||
					op == 0xF0 || op == 0xF2 || op == 0xF3) { m.p--; continue; }
				m.pre.rex = rex;
				if (rex & 8u) m.pre.os = 8;
				break;
			}
		}
		switch (op) {
			case 0x26: if (!m.l64) m.pre.seg = es; continue;
			case 0x2E: if (!m.l64) m.pre.seg = cs; continue;
			case 0x36: if (!m.l64) m.pre.seg = ss; continue;
			case 0x3E: if (!m.l64) m.pre.seg = ds; continue;
			case 0x64: m.pre.seg = fs; continue;
			case 0x65: m.pre.seg = gs; continue;
			case 0x66: m.pre.p66 = true; m.pre.os = m.no_prefix.os == 4 ? 2 : 4; continue;
			case 0x67: m.pre.as = m.no_prefix.as == 4 ? 2 : 4; continue;
			case 0xF0: m.pre.lock = true; continue;
			case 0xF2: case 0xF3: m.pre.rep = op; continue;
			default: break;
		}
		break;
	}
	if (GCC_UNLIKELY(m.pre.lock)) CheckLock(op);
	return op;
}

/* The debugger stops at a software interrupt, or at an INT3 it has put there: the instruction is not run */
#if C_DEBUG
#if C_HEAVY_DEBUG
const bool breakpoints_are_int3 = false; /* it checks them before every instruction */
#else
const bool breakpoints_are_int3 = true;
#endif
void Leave_();
CORE_NOINLINE bool DebugStop(const uint8_t num,const bool int3) {
	Leave_();
	if (!(int3 && breakpoints_are_int3 && DEBUG_Breakpoint()) && !DEBUG_IntBreakpoint(num)) return false;
	m.debug_stop = true;
	m.no_trap = true;
	return true;
}
#define DEBUG_STOP_AT_INT(num,int3) if (GCC_UNLIKELY(m.debugger || ((int3) && breakpoints_are_int3)) && DebugStop(num,int3)) return true
#else
#define DEBUG_STOP_AT_INT(num,int3) do { } while (0)
#endif

bool Execute() {
	m.pre = m.no_prefix;
	uint8_t op = Fetchb();
	if (m.l64 && (op & 0xF8u) == 0x48 && GCC_LIKELY(m.p < m.end) && !IsPrefix(*m.p)) { /* the usual one: REX.W */
		m.pre.rex = op;
		m.pre.os = 8;
		op = *m.p++;
	}
	else if (IsPrefix(op)) op = TakePrefixes(op);

	switch (op) {
#define ALU_CASES(alu) \
		case (alu) * 8 + 0: { DecodeModRM(0); const uint8_t s = Reg<uint8_t>(m.reg); \
			if ((alu) == ALU_CMP) Sub<uint8_t>(ReadRM<uint8_t>(),s,0); \
			else ModifyRM<uint8_t>([&](const uint8_t v) { return Alu<uint8_t>(alu,v,s); }); } return false; \
		case (alu) * 8 + 1: DecodeModRM(0); WITH_OS(const T s = Reg<T>(m.reg); \
			if ((alu) == ALU_CMP) Sub<T>(ReadRM<T>(),s,0); \
			else ModifyRM<T>([&](const T v) { return Alu<T>(alu,v,s); })); return false; \
		case (alu) * 8 + 2: { DecodeModRM(0); const uint8_t s = ReadRM<uint8_t>(),r = Alu<uint8_t>(alu,Reg<uint8_t>(m.reg),s); \
			if ((alu) != ALU_CMP) SetReg(m.reg,r); } return false; \
		case (alu) * 8 + 3: DecodeModRM(0); WITH_OS(const T s = ReadRM<T>(); const T r = Alu<T>(alu,Reg<T>(m.reg),s); \
			if ((alu) != ALU_CMP) SetReg(m.reg,r)); return false; \
		case (alu) * 8 + 4: { const uint8_t s = Fetchb(),r = Alu<uint8_t>(alu,Acc<uint8_t>(),s); \
			if ((alu) != ALU_CMP) R()[RAX] = (R()[RAX] & ~(uint64_t)0xFFu) | r; } return false; \
		case (alu) * 8 + 5: WITH_OS(const T s = FetchImm<T>(); const T r = Alu<T>(alu,Acc<T>(),s); \
			if ((alu) != ALU_CMP) SetReg(RAX,r)); return false;
		ALU_CASES(ALU_ADD) ALU_CASES(ALU_OR) ALU_CASES(ALU_ADC) ALU_CASES(ALU_SBB)
		ALU_CASES(ALU_AND) ALU_CASES(ALU_SUB) ALU_CASES(ALU_XOR) ALU_CASES(ALU_CMP)
#undef ALU_CASES

		case 0x0F: return Opcode0F();
		case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
		case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F: /* not in 64-bit code */
			WITH_OS(SetReg(op & 7u,IncDec<T>((T)R()[op & 7u],(op & 8u) != 0)));
			return false;
		case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
			StackSize();
			WITH_OS(Push<T>((T)R()[OpReg(op)]));
			return false;
		case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
			StackSize();
			WITH_OS(const T v = Pop<T>(); SetReg(OpReg(op),v));
			return false;
		case 0x63:
			if (!m.l64) return Legacy(op);
			DecodeModRM(0); /* MOVSXD */
			if (m.pre.os == 2) SetReg(m.reg,ReadRM<uint16_t>());
			else WITH_OS(SetReg(m.reg,(T)Sext<uint32_t>(ReadRM<uint32_t>())));
			return false;
		case 0x68: StackSize(); WITH_OS(Push<T>(FetchImm<T>())); return false;
		case 0x6A: StackSize(); WITH_OS(Push<T>((T)FetchSigned8())); return false;
		case 0x69: DecodeModRM(m.pre.os == 2 ? 2u : 4u); WITH_OS(const T v = ReadRM<T>(); SetReg(m.reg,IMul2<T>(v,FetchImm<T>()))); return false;
		case 0x6B: DecodeModRM(1); WITH_OS(const T v = ReadRM<T>(); SetReg(m.reg,IMul2<T>(v,(T)FetchSigned8()))); return false;
		case 0x6C: case 0x6E: return PortString<uint8_t>(op);
		case 0x6D: case 0x6F: return m.pre.os == 2 ? PortString<uint16_t>(op) : PortString<uint32_t>(op);
		case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
		case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F: {
			const uint64_t offset = FetchSigned8();
			if (!Condition(op & 15u)) return false;
			StackSize();
			cpu_long.rip = BranchTarget(offset);
			return true;
		}
		case 0x82: if (m.l64) Fault(EXCEPTION_UD);
		/* fallthrough */
		case 0x80: case 0x81: case 0x83: {
			DecodeModRM(op == 0x81 ? (m.pre.os == 2 ? 2u : 4u) : 1u);
			const unsigned int alu = m.reg & 7u;
			WITH_SIZE((op & 1u) ? m.pre.os : 1u,
				const T s = op == 0x81 ? FetchImm<T>() : (T)FetchSigned8();
				if (alu == ALU_CMP) Sub<T>(ReadRM<T>(),s,0);
				else ModifyRM<T>([&](const T v) { return Alu<T>(alu,v,s); })
			);
			return false;
		}
		case 0x84: DecodeModRM(0); Logic<uint8_t>(ReadRM<uint8_t>() & Reg<uint8_t>(m.reg)); return false;
		case 0x85: DecodeModRM(0); WITH_OS(Logic<T>(ReadRM<T>() & Reg<T>(m.reg))); return false;
		case 0x86:
		case 0x87:
			DecodeModRM(0);
			WITH_SIZE((op & 1u) ? m.pre.os : 1u,
				const T s = Reg<T>(m.reg);
				T old = 0;
				ModifyRM<T>([&](const T v) { old = v; return s; });
				SetReg(m.reg,old)
			);
			return false;
		case 0x88: DecodeModRM(0); WriteRM<uint8_t>(Reg<uint8_t>(m.reg)); return false;
		case 0x89: DecodeModRM(0); WITH_OS(WriteRM<T>(Reg<T>(m.reg))); return false;
		case 0x8A: DecodeModRM(0); SetReg(m.reg,ReadRM<uint8_t>()); return false;
		case 0x8B: DecodeModRM(0); WITH_OS(SetReg(m.reg,ReadRM<T>())); return false;
		case 0x8C: {
			DecodeModRM(0);
			if ((m.reg & 7u) >= 6) Fault(EXCEPTION_UD);
			const uint16_t sel = cpu_long.seg[m.reg & 7u].selector;
			if (m.mod == 3) WITH_OS(SetReg(m.rm,(T)sel));
			else Write<uint16_t>(m.ea_seg,m.ea,sel);
			return false;
		}
		case 0x8D: DecodeModRM(0); NeedMemory(); WITH_OS(SetReg(m.reg,(T)m.ea)); return false;
		case 0x8E:
			DecodeModRM(0);
			if ((m.reg & 7u) >= 6 || (m.reg & 7u) == cs) Fault(EXCEPTION_UD);
			LoadSegment(m.reg & 7u,ReadRM<uint16_t>());
			return false;
		case 0x8F: PopRM(); return false;
		case 0x90: if (!(m.pre.rex & 1u)) return false; /* NOP, PAUSE */
		/* fallthrough */
		case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
			WITH_OS(const unsigned int r = OpReg(op); const T v = (T)R()[r]; SetReg(r,Acc<T>()); SetReg(RAX,v));
			return false;
		case 0x98: /* CBW, CWDE, CDQE */
			if (m.pre.os == 2) SetReg(RAX,(uint16_t)Sext<uint8_t>((uint8_t)R()[RAX]));
			else if (m.pre.os == 4) SetReg(RAX,(uint32_t)Sext<uint16_t>((uint16_t)R()[RAX]));
			else R()[RAX] = Sext<uint32_t>((uint32_t)R()[RAX]);
			return false;
		case 0x99: WITH_OS(SetReg(RDX,(T)((int64_t)Sext<T>(Acc<T>()) >> 63u))); return false;
		case 0x9B: /* FWAIT */
			if ((cpu.cr0 & (CR0_MONITORPROCESSOR | CR0_TASKSWITCH)) == (CR0_MONITORPROCESSOR | CR0_TASKSWITCH)) Fault(EXCEPTION_NM);
			if (FPU_NumericExceptionPending()) Fault(EXCEPTION_MF);
			return false;
		case 0x9C: Pushf(); return false;
		case 0x9D: Popf(); return false;
		case 0x9E: /* SAHF, LAHF: the Opteron does not have them in 64-bit code */
			if (m.l64 && !CPU_HasSSE4()) Fault(EXCEPTION_UD);
			SetFlagBits(FLAGS_ARITH & ~(uint32_t)FLAG_OF,(uint32_t)(R()[RAX] >> 8u) & (FLAGS_ARITH & ~(uint32_t)FLAG_OF));
			return false;
		case 0x9F:
			if (m.l64 && !CPU_HasSSE4()) Fault(EXCEPTION_UD);
			R()[RAX] = (R()[RAX] & ~(uint64_t)0xFF00u) | ((Flags() & 0xFFu) << 8u);
			return false;
		case 0xA0: case 0xA1: case 0xA2: case 0xA3: { /* MOV with an address of full size */
			const uint64_t off = m.pre.as == 8 ? Fetch<uint64_t>() : m.pre.as == 4 ? Fetch<uint32_t>() : Fetch<uint16_t>();
			const uint8_t seg = SourceSegment();
			if (op == 0xA0) { const uint8_t v = Read<uint8_t>(seg,off); R()[RAX] = (R()[RAX] & ~(uint64_t)0xFFu) | v; }
			else if (op == 0xA1) WITH_OS(SetReg(RAX,Read<T>(seg,off)));
			else if (op == 0xA2) Write<uint8_t>(seg,off,Acc<uint8_t>());
			else WITH_OS(Write<T>(seg,off,Acc<T>()));
			return false;
		}
		case 0xA8: Logic<uint8_t>(Acc<uint8_t>() & Fetchb()); return false;
		case 0xA9: WITH_OS(Logic<T>(Acc<T>() & FetchImm<T>())); return false;
		case 0xA4: case 0xA6: case 0xAA: case 0xAC: case 0xAE: return String<uint8_t>(op);
		case 0xA5: case 0xA7: case 0xAB: case 0xAD: case 0xAF: {
			bool r = false;
			WITH_OS(r = String<T>(op));
			return r;
		}
		case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7: SetReg(OpReg(op),Fetchb()); return false;
		case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF:
			WITH_OS(SetReg(OpReg(op),Fetch<T>())); /* with REX.W the only 64-bit immediate operand */
			return false;
		case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3: {
			DecodeModRM(op < 0xD0 ? 1u : 0u);
			const unsigned int n = op < 0xD0 ? Fetchb() : op < 0xD2 ? 1u : (unsigned int)(R()[RCX] & 0xFFu);
			WITH_SIZE((op & 1u) ? m.pre.os : 1u,ModifyRM<T>([&](const T v) { return Shift<T>(m.reg & 7u,v,n); }));
			return false;
		}
		case 0xC2:
		case 0xC3: { /* RET */
			const unsigned int extra = op == 0xC2 ? Fetch<uint16_t>() : 0u;
			StackSize();
			WITH_OS(const uint64_t to = Top<T>(); JumpTo(to); SetSP(R()[RSP] + sizeof(T) + extra); cpu_long.rip = to);
			return true;
		}
		case 0xC6: DecodeModRM(1); if (m.reg & 7u) Fault(EXCEPTION_UD); { const uint8_t v = Fetchb(); WriteRM<uint8_t>(v); } return false;
		case 0xC7: DecodeModRM(m.pre.os == 2 ? 2u : 4u); if (m.reg & 7u) Fault(EXCEPTION_UD); WITH_OS(const T v = FetchImm<T>(); WriteRM<T>(v)); return false;
		case 0xC8: Enter(); return false;
		case 0xC9: /* LEAVE */
			StackSize();
			WITH_OS(const uint64_t bp = R()[RBP]; const T v = Read<T>(ss,StackOffset(bp)); SetSP(bp + sizeof(T)); SetReg(RBP,v));
			return false;
		case 0xCA: { const uint16_t extra = Fetch<uint16_t>(); Retf(extra); return true; }
		case 0xCB: Retf(0); return true;
		case 0xCC:
			DEBUG_STOP_AT_INT(3,true);
			Deliver(3,EVENT_SOFTWARE,0,NextIP()); return true;
		case 0xCD: { const uint8_t n = Fetchb(); DEBUG_STOP_AT_INT(n,false); Deliver(n,EVENT_SOFTWARE,0,NextIP()); return true; }
		case 0xCF: Iret(); return true;
		case 0xD7: { /* XLAT */
			const uint8_t v = Read<uint8_t>(SourceSegment(),(R()[RBX] + (R()[RAX] & 0xFFu)) & SizeMask(m.pre.as));
			R()[RAX] = (R()[RAX] & ~(uint64_t)0xFFu) | v;
			return false;
		}
		case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF: X87(op & 7u); return false;
		case 0xE0: case 0xE1: case 0xE2: { /* LOOPNZ, LOOPZ, LOOP */
			const uint64_t offset = FetchSigned8(),count = Index(RCX) - 1u;
			StackSize();
			const bool jump = (count & SizeMask(m.pre.as)) != 0 && (op == 0xE2 || GetZF() == (op == 0xE1));
			const uint64_t to = jump ? BranchTarget(offset) : 0;
			SetIndex(RCX,count);
			if (jump) cpu_long.rip = to;
			return jump;
		}
		case 0xE3: { /* JRCXZ */
			const uint64_t offset = FetchSigned8();
			StackSize();
			if (Index(RCX) != 0) return false;
			cpu_long.rip = BranchTarget(offset);
			return true;
		}
		case 0xE4: case 0xE5: case 0xE6: case 0xE7: case 0xEC: case 0xED: case 0xEE: case 0xEF: { /* IN, OUT */
			const uint16_t port = (op & 8u) ? (uint16_t)R()[RDX] : Fetchb();
			const unsigned int size = !(op & 1u) ? 1u : m.pre.os == 2 ? 2u : 4u;
			CheckIO(port,size);
			if (op & 2u) {
				if (size == 1) PortWrite(port,Acc<uint8_t>());
				else if (size == 2) PortWrite(port,Acc<uint16_t>());
				else PortWrite(port,Acc<uint32_t>());
			}
			else if (size == 1) R()[RAX] = (R()[RAX] & ~(uint64_t)0xFFu) | PortRead(port,uint8_t());
			else if (size == 2) SetReg(RAX,PortRead(port,uint16_t()));
			else SetReg(RAX,PortRead(port,uint32_t()));
			return false;
		}
		case 0xE8: {
			StackSize();
			const uint64_t to = BranchTarget(FetchBranch());
			WITH_OS(Push<T>((T)NextIP()));
			cpu_long.rip = to;
			return true;
		}
		case 0xE9: StackSize(); cpu_long.rip = BranchTarget(FetchBranch()); return true;
		case 0xEB: { const uint64_t offset = FetchSigned8(); StackSize(); cpu_long.rip = BranchTarget(offset); return true; }
		case 0xF1: Deliver(EXCEPTION_DB,EVENT_TRAP,0,NextIP()); return true; /* ICEBP */
		case 0xF4: /* HLT */
			Ring0();
			cpu_long.rip = NextIP();
			cpu_long.active |= CPU_LONG_HALTED;
			CPU_IODelayRemoved += CPU_Cycles;
			CPU_Cycles = 0;
			m.shadow = false;
			return true;
		case 0xF5: SetFlagBits(FLAG_CF,GetCF() ? 0u : (uint32_t)FLAG_CF); return false;
		case 0xF6: { DecodeModRM((m.p < m.end ? (*m.p >> 3u) & 7u : 0u) < 2u ? 1u : 0u); Group3<uint8_t>(); return false; }
		case 0xF7: { DecodeModRM((m.p < m.end ? (*m.p >> 3u) & 7u : 0u) < 2u ? (m.pre.os == 2 ? 2u : 4u) : 0u); WITH_OS(Group3<T>()); return false; }
		case 0xF8: SetFlagBits(FLAG_CF,0); return false;
		case 0xF9: SetFlagBits(FLAG_CF,FLAG_CF); return false;
		case 0xFA: /* CLI */
		case 0xFB: { /* STI */
			if (((cpu_long.rflags >> 12u) & 3u) < m.cpl) Fault(EXCEPTION_GP);
			const bool on = op == 0xFB;
			if (on && !(cpu_long.rflags & FLAG_IF)) m.shadow = true;
			if (on) { cpu_long.rflags |= FLAG_IF; reg_flags |= FLAG_IF; CheckIRQ(); }
			else { cpu_long.rflags &= ~(uint64_t)FLAG_IF; reg_flags &= ~(Bitu)FLAG_IF; }
			return false;
		}
		case 0xFC: cpu_long.rflags &= ~(uint64_t)FLAG_DF; return false;
		case 0xFD: cpu_long.rflags |= FLAG_DF; return false;
		case 0xFE:
			DecodeModRM(0);
			if ((m.reg & 7u) >= 2) Fault(EXCEPTION_UD);
			ModifyRM<uint8_t>([](const uint8_t v) { return IncDec<uint8_t>(v,(m.reg & 7u) == 1); });
			return false;
		case 0xFF: return Group5();
		default: return Legacy(op);
	}
}
