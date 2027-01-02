/* System instructions of the 64-bit core (core_long.cpp): far transfers, SYSCALL, control, debug and model specific registers */

inline void Ring0() { if (m.cpl != 0) Fault(EXCEPTION_GP); }

/* the MSRs of SYSCALL and SWAPGS */
struct {
	uint64_t *efer,*star,*lstar,*cstar,*sfmask,*kernel_gs;
} msr;
void FindMSRs() {
	msr.efer = CPU_K8_MSRPointer(0xC0000080);
	msr.star = CPU_K8_MSRPointer(0xC0000081);
	msr.lstar = CPU_K8_MSRPointer(0xC0000082);
	msr.cstar = CPU_K8_MSRPointer(0xC0000083);
	msr.sfmask = CPU_K8_MSRPointer(0xC0000084);
	msr.kernel_gs = CPU_K8_MSRPointer(0xC0000102);
}

/* flat segments, from the selectors in STAR */
void FlatCode(const uint16_t sel,const unsigned int cpl,const bool l) {
	CPU_LongSegment &c = cpu_long.seg[cs];
	memset(&c,0,sizeof(c));
	c.selector = sel; c.limit = 0xFFFFFFFFu; c.type = 0xB; c.dpl = (uint8_t)cpl;
	c.s = c.present = c.g = 1; c.l = l; c.db = !l;
}
void Syscall() {
	if (!(*msr.efer & EFER_SCE) || (CPU_IsCoreI7() && !m.l64)) Fault(EXCEPTION_UD);
	const uint64_t f = Flags();
	R()[RCX] = NextIP();
	R()[11] = f & ~(uint64_t)FLAG_RF;
	cpu_long.rip = m.l64 ? *msr.lstar : *msr.cstar;
	const uint16_t sel = (uint16_t)(*msr.star >> 32u) & 0xFFFCu;
	FlatCode(sel,0,true);
	CPU_LongSegment &s = cpu_long.seg[ss];
	memset(&s,0,sizeof(s));
	s.selector = (uint16_t)(sel + 8u); s.limit = 0xFFFFFFFFu; s.type = 3; s.s = s.present = s.g = s.db = 1;
	SetCPL(0);
	UpdateMode();
	m.no_trap = true;
	SetFlags(f & ~(*msr.sfmask & 0xFFFFFFFFu) & ~(uint64_t)FLAG_RF);
}
void Sysret() {
	if (!(*msr.efer & EFER_SCE) || (CPU_IsCoreI7() && !m.l64)) Fault(EXCEPTION_UD);
	Ring0();
	const uint16_t sel = (uint16_t)(*msr.star >> 48u);
	const bool to64 = m.pre.os == 8;
	cpu_long.rip = to64 ? R()[RCX] : (uint32_t)R()[RCX];
	FlatCode((uint16_t)((to64 ? sel + 16u : sel) | 3u),3,to64);
	cpu_long.seg[ss].selector = (uint16_t)((sel + 8u) | 3u); /* AMD's CPUs leave the rest of SS as it is */
	SetCPL(3);
	UpdateMode();
	SetFlags(R()[11] & ~(uint64_t)(FLAG_RF | FLAG_VM));
	CheckIRQ();
	if (cpu_long.rflags & FLAG_TF) RaiseDebug(0x4000); /* directly after it, not after the next instruction */
}

/* SYSENTER and SYSEXIT: only Intel's CPUs have them in long mode */
void FlatStack(const uint16_t sel,const unsigned int cpl) {
	CPU_LongSegment &s = cpu_long.seg[ss];
	memset(&s,0,sizeof(s));
	s.selector = sel; s.limit = 0xFFFFFFFFu; s.type = 3; s.dpl = (uint8_t)cpl; s.s = s.present = s.g = s.db = 1;
}
void Sysenter() {
	if (!CPU_IsCoreI7() || !enable_syscall) Fault(EXCEPTION_UD);
	if ((cpu_sep_cs & 0xFFFCu) == 0) Fault(EXCEPTION_GP);
	const uint16_t sel = cpu_sep_cs & 0xFFFCu;
	const uint64_t f = Flags() & ~(uint64_t)(FLAG_VM | FLAG_IF | FLAG_RF);
	FlatCode(sel,0,true);
	FlatStack((uint16_t)(sel + 8u),0);
	SetCPL(0);
	UpdateMode();
	R()[RSP] = cpu_long.sysenter_esp;
	cpu_long.rip = cpu_long.sysenter_eip;
	SetFlags(f);
}
void Sysexit() {
	if (!CPU_IsCoreI7() || !enable_syscall) Fault(EXCEPTION_UD);
	Ring0();
	if ((cpu_sep_cs & 0xFFFCu) == 0) Fault(EXCEPTION_GP);
	const bool to64 = m.pre.os == 8;
	const uint64_t ip = to64 ? R()[RDX] : (uint32_t)R()[RDX],sp = to64 ? R()[RCX] : (uint32_t)R()[RCX];
	if (!Canonical(ip) || !Canonical(sp)) Fault(EXCEPTION_GP);
	const uint16_t sel = (uint16_t)(((cpu_sep_cs & 0xFFFCu) + (to64 ? 32u : 16u)) | 3u);
	FlatCode(sel,3,to64);
	FlatStack((uint16_t)(sel + 8u),3);
	SetCPL(3);
	UpdateMode();
	R()[RSP] = sp;
	cpu_long.rip = ip;
	CheckIRQ();
}

/* the target of a far JMP, CALL or RET */
void CheckCode(const uint16_t sel,CPU_LongSegment &c,uint64_t &at,uint64_t &d,const unsigned int cpl,const bool ret) {
	const uint32_t error = sel & 0xFFFCu;
	if (error == 0) Fault(EXCEPTION_GP);
	d = ReadDescriptor(sel,at);
	SegmentFromDescriptor(c,sel,d);
	if (!c.s || !(c.type & 8u)) Fault(EXCEPTION_GP,error);
	if (c.type & 4u) { if (c.dpl > cpl) Fault(EXCEPTION_GP,error); }
	else if (c.dpl != cpl || (!ret && (sel & 3u) > cpl)) Fault(EXCEPTION_GP,error);
	if (!c.present) Fault(EXCEPTION_NP,error);
	if (c.l && c.db) Fault(EXCEPTION_GP,error);
}
inline void CheckTarget(const CPU_LongSegment &c,uint64_t &ip) {
	if (c.l) { if (!Canonical(ip)) Fault(EXCEPTION_GP); }
	else {
		ip = (uint32_t)ip;
		if (ip > c.limit) Fault(EXCEPTION_GP);
	}
}

void FarTransfer(const uint16_t sel,uint64_t ip,const bool call) {
	if ((sel & 0xFFFCu) == 0) Fault(EXCEPTION_GP);
	const uint32_t error = sel & 0xFFFCu;
	uint64_t at,d = ReadDescriptor(sel,at);
	CPU_LongSegment c;

	if (!((d >> 44u) & 1u)) {
		/* only a 64-bit call gate can be here */
		if (((d >> 40u) & 0xFu) != 0xC) Fault(EXCEPTION_GP,error);
		const unsigned int dpl = (unsigned int)(d >> 45u) & 3u;
		if (dpl < m.cpl || dpl < (sel & 3u)) Fault(EXCEPTION_GP,error);
		if (!((d >> 47u) & 1u)) Fault(EXCEPTION_NP,error);
		ReadDescriptor((uint16_t)(sel + 8u),at);
		const uint64_t high = ReadSystem<uint64_t>(at);
		if ((high >> 40u) & 0x1Fu) Fault(EXCEPTION_GP,error);
		const uint16_t csel = (uint16_t)(d >> 16u);
		ip = (d & 0xFFFFu) | ((d >> 32u) & 0xFFFF0000u) | (high << 32u);
		if ((csel & 0xFFFCu) == 0) Fault(EXCEPTION_GP);
		d = ReadDescriptor(csel,at);
		SegmentFromDescriptor(c,csel,d);
		const uint32_t cerror = csel & 0xFFFCu;
		if (!c.s || !(c.type & 8u) || c.dpl > m.cpl) Fault(EXCEPTION_GP,cerror);
		if (!call && !(c.type & 4u) && c.dpl != m.cpl) Fault(EXCEPTION_GP,cerror);
		if (!c.l || c.db) Fault(EXCEPTION_GP,cerror);
		if (!c.present) Fault(EXCEPTION_NP,cerror);
		if (!Canonical(ip)) Fault(EXCEPTION_GP);
		const unsigned int cpl = (c.type & 4u) ? m.cpl : c.dpl;
		const uint64_t next = NextIP(),old_sp = R()[RSP],old_cs = cpu_long.seg[cs].selector,old_ss = cpu_long.seg[ss].selector;
		if (!call) { SetCS(c,csel,cpl,at,d); UpdateMode(); cpu_long.rip = ip; return; }
		const bool inner = cpl < m.cpl;
		uint64_t sp = inner ? StackFromTSS(cpl) : old_sp;
		sp -= inner ? 32u : 16u;
		if (!Canonical(sp)) Fault(EXCEPTION_SS);
		CheckWrite(sp,inner ? 32u : 16u,cpl == 3,ss);
		WriteLinear<uint64_t>(sp,next,cpl == 3,ss);
		WriteLinear<uint64_t>(sp + 8u,old_cs,cpl == 3,ss);
		if (inner) {
			WriteLinear<uint64_t>(sp + 16u,old_sp,cpl == 3,ss);
			WriteLinear<uint64_t>(sp + 24u,old_ss,cpl == 3,ss);
		}
		SetCS(c,csel,cpl,at,d);
		if (inner) NullSegment(ss,(uint16_t)cpl);
		SetCPL(cpl);
		UpdateMode();
		R()[RSP] = sp;
		cpu_long.rip = ip;
		return;
	}

	CheckCode(sel,c,at,d,m.cpl,false);
	CheckTarget(c,ip);
	if (call) {
		const uint64_t next = NextIP();
		WITH_OS(
			const uint64_t sp = StackOffset(R()[RSP] - 2u * sizeof(T));
			Write<T>(ss,StackOffset(sp + sizeof(T)),(T)cpu_long.seg[cs].selector);
			Write<T>(ss,sp,(T)next);
			SetSP(sp)
		);
	}
	SetCS(c,sel,m.cpl,at,d);
	UpdateMode();
	cpu_long.rip = ip;
}

/* the data segments that the outer ring may not have */
void DropSegments() {
	static const uint8_t list[4] = { es,ds,fs,gs };
	for (const uint8_t i : list) {
		const CPU_LongSegment &s = cpu_long.seg[i];
		if (!s.unusable && s.dpl < m.cpl && (s.type & 0xCu) != 0xCu) NullSegment(i,0);
	}
}

/* the common part of RETF and IRET, frame: how much is on the stack above RSP and SS */
void ReturnFar(const uint16_t sel,uint64_t ip,const unsigned int frame,const unsigned int extra,const bool iret) {
	CPU_LongSegment c,s;
	uint64_t at,d;
	const unsigned int cpl = sel & 3u;
	if ((sel & 0xFFFCu) == 0) Fault(EXCEPTION_GP);
	if (cpl < m.cpl) Fault(EXCEPTION_GP,sel & 0xFFFCu);
	CheckCode(sel,c,at,d,cpl,true);
	CheckTarget(c,ip);
	if (cpl != m.cpl || (iret && m.l64)) {
		uint64_t sp = 0;
		uint16_t ssel = 0;
		WITH_OS(
			sp = Top<T>(frame + extra);
			ssel = (uint16_t)Top<T>(frame + extra + (unsigned int)sizeof(T))
		);
		LoadSS(ssel,cpl,c.l != 0,s);
		SetCS(c,sel,cpl,at,d);
		cpu_long.seg[ss] = s;
		const bool outer = cpl != m.cpl;
		SetCPL(cpl);
		UpdateMode();
		if (m.sp_size == 2) SetReg(RSP,(uint16_t)sp);
		else R()[RSP] = sp;
		if (extra) SetSP(R()[RSP] + extra);
		if (outer) DropSegments();
		UpdateMode();
	}
	else {
		SetSP(R()[RSP] + frame + extra);
		SetCS(c,sel,cpl,at,d);
		UpdateMode();
	}
	cpu_long.rip = ip;
}
void Retf(const unsigned int extra) {
	uint64_t ip = 0;
	uint16_t sel = 0;
	WITH_OS(ip = Top<T>(0); sel = (uint16_t)Top<T>(sizeof(T)));
	ReturnFar(sel,ip,2u * m.pre.os,extra,false);
}

/* POPF and IRET: the flags that this ring may change. VIF, VIP and VM stay as they are */
uint64_t AllowedFlags(const unsigned int cpl) {
	uint64_t mask = FLAGS_ARITH | FLAG_TF | FLAG_DF | FLAG_NT | FLAG_AC | FLAG_ID;
	if (cpl == 0) mask |= FLAG_IOPL;
	if (cpl <= ((cpu_long.rflags >> 12u) & 3u)) mask |= FLAG_IF;
	return mask;
}
void Iret() {
	if (Flags() & FLAG_NT) Fault(EXCEPTION_GP);
	uint64_t ip = 0,f = 0;
	uint16_t sel = 0;
	WITH_OS(ip = Top<T>(0); sel = (uint16_t)Top<T>(sizeof(T)); f = Top<T>(2u * sizeof(T)));
	const uint64_t mask = (AllowedFlags(m.cpl) | FLAG_RF) & SizeMask(m.pre.os);
	ReturnFar(sel,ip,3u * m.pre.os,0,true);
	SetFlags((cpu_long.rflags & ~mask) | (f & mask));
	CPU_NMI_active = false;
	CheckIRQ();
}

/* LAR, LSL, VERR and VERW: false if the segment is none that they can use */
bool LookAt(const uint16_t sel,CPU_LongSegment &s,uint32_t &high,const char what) {
	if ((sel & 0xFFFCu) == 0) return false;
	const uint32_t offset = sel & 0xFFF8u,limit = (sel & 4u) ? cpu_long.ldt.limit : cpu_long.gdt_limit;
	if (((sel & 4u) && cpu_long.ldt.unusable) || offset + 7u > limit) return false;
	uint64_t at;
	const uint64_t d = ReadDescriptor(sel,at);
	high = (uint32_t)(d >> 32u);
	SegmentFromDescriptor(s,sel,d);
	if (!s.s) {
		if (what == 'v') return false;
		if (s.type != 2 && s.type != 9 && s.type != 0xB && (s.type != 0xC || what == 'l')) return false;
	}
	return (s.s && (s.type & 0xCu) == 0xCu) || (std::max)(m.cpl,(unsigned int)sel & 3u) <= s.dpl;
}

/* LLDT and LTR: 16-byte descriptors */
void LoadSystemSegment(CPU_LongSegment &out,const uint16_t sel,const bool tr) {
	const uint32_t error = sel & 0xFFFCu;
	CPU_LongSegment s;
	if (error == 0) {
		if (tr) Fault(EXCEPTION_GP);
		memset(&out,0,sizeof(out));
		out.selector = sel; out.type = 2; out.unusable = 1;
		return;
	}
	if (sel & 4u) Fault(EXCEPTION_GP,error);
	uint64_t at;
	ReadDescriptor((uint16_t)(sel + 8u),at,EXCEPTION_GP,error);
	const uint64_t high = ReadSystem<uint64_t>(at),d = ReadDescriptor(sel,at);
	SegmentFromDescriptor(s,sel,d);
	if (s.s || s.type != (tr ? 9 : 2)) Fault(EXCEPTION_GP,error);
	if (!s.present) Fault(EXCEPTION_NP,error);
	s.base |= high << 32u;
	if (!Canonical(s.base)) Fault(EXCEPTION_GP,error);
	if (tr) {
		s.type = 0xB;
		WriteLinear<uint8_t>(at + 5u,(uint8_t)((d >> 40u) | 2u),false,ds);
	}
	out = s;
}

/************************************************************************ control and debug registers */

void WriteCR0(uint64_t v) {
	if ((v >> 32u) != 0 || (v & 0x80000001u) == 0x80000000u || (v & 0x60000000u) == 0x20000000u) Fault(EXCEPTION_GP);
	v = (v & 0xE005003Fu) | 0x10u;
	const uint64_t changed = v ^ cpu_long.cr0;
	if (changed & CR0_PAGING) {
		if (m.l64) Fault(EXCEPTION_GP);
		cpu_long.cr0 = v;
		cpu_long.rip = NextIP();
		/* only compatibility mode can do this: what is left goes on in the core for 32-bit code */
		Flags();
		memcpy(cpu_long.xmm,m.xmm8,sizeof(m.xmm8));
		CPU_LeaveLongMode();
		CPU_CycleLeft += CPU_Cycles; /* the loop ends here */
		CPU_Cycles = 0;
		m.shadow = false;
		return;
	}
	cpu_long.cr0 = v;
	if (changed & ~(uint64_t)(CR0_TASKSWITCH | CR0_MONITORPROCESSOR | CR0_FPUEMULATION)) {
		CPU_SET_CRX(0,(Bitu)v);
		FlushTLB();
	}
	else cpu.cr0 = (Bitu)v;
}

void WriteCR4(const uint64_t v) {
	if (v & ~(uint64_t)CPU_GetCR4Mask()) Fault(EXCEPTION_GP);
	if (!(v & 0x20u)) Fault(EXCEPTION_GP); /* PAE */
	const uint64_t changed = v ^ cpu_long.cr4;
	cpu_long.cr4 = v;
	CPU_SET_CRX(4,(Bitu)v);
	if (changed & 0xB0u) FlushTLB();
}

void WriteCR(const unsigned int n,const uint64_t v) {
	switch (n) {
		case 0: WriteCR0(v); break;
		case 2: cpu_long.cr2 = v; paging.cr2 = (uint32_t)v; break;
		case 3: cpu_long.cr3 = v & 0xFFFFFFFFFFull; FlushTLB(); break;
		case 4: WriteCR4(v); break;
		case 8:
			if (v & ~(uint64_t)15u) Fault(EXCEPTION_GP);
			cpu_long.cr8 = v;
			APIC_CR8Changed();
			break;
		default: Fault(EXCEPTION_UD);
	}
}
uint64_t ReadCR(const unsigned int n) {
	switch (n) {
		case 0: return cpu_long.cr0;
		case 2: return cpu_long.cr2;
		case 3: return cpu_long.cr3;
		case 4: return cpu_long.cr4;
		case 8: return cpu_long.cr8;
		default: Fault(EXCEPTION_UD);
	}
}

void UpdateWatch() {
	const bool old = m.watch;
	m.watch = false;
	for (unsigned int i=0;i < 4;i++)
		if (((cpu.drx[7] >> (i * 2u)) & 3u) && ((cpu.drx[7] >> (16u + i * 4u)) & 1u)) m.watch = true;
	if (m.watch || old) FlushTLB(); /* the pages with data breakpoints */
	UpdateSlow();
}
void MoveDR(const bool write) {
	unsigned int n = m.reg;
	if (n >= 8u) Fault(EXCEPTION_UD);
	if (n == 4 || n == 5) {
		if (cpu_long.cr4 & 8u) Fault(EXCEPTION_UD); /* debug extensions */
		n += 2u;
	}
	Ring0();
	if (!write) {
		const uint64_t v = n < 4 ? cpu_long.dr[n] : cpu.drx[n];
		if (m.l64) SetReg(m.rm,v);
		else SetReg(m.rm,(uint32_t)v);
		return;
	}
	const uint64_t v = m.l64 ? R()[m.rm] : (uint32_t)R()[m.rm];
	if (n < 4) { cpu_long.dr[n] = v; cpu.drx[n] = (uint32_t)v; }
	else {
		if (v >> 32u) Fault(EXCEPTION_GP);
		if (n == 6) cpu.drx[6] = ((uint32_t)v | 0xFFFF0FF0u) & 0xFFFFEFFFu;
		else cpu.drx[7] = ((uint32_t)v | 0x400u) & 0xFFFF2FFFu;
	}
	UpdateWatch();
}

/************************************************************************ model specific registers */

/* CPU_RDMSR() and the others have their operands in the 32-bit registers */
void ToLow() {
	reg_eax = (uint32_t)R()[RAX]; reg_ecx = (uint32_t)R()[RCX]; reg_edx = (uint32_t)R()[RDX]; reg_ebx = (uint32_t)R()[RBX];
}
uint64_t *LongMSR(const uint32_t index) {
	switch (index) {
		case 0xC0000100: return &cpu_long.seg[fs].base;
		case 0xC0000101: return &cpu_long.seg[gs].base;
		case 0x175: return &cpu_long.sysenter_esp;
		case 0x176: return &cpu_long.sysenter_eip;
		default: return NULL;
	}
}
void ReadMSR() {
	Ring0();
	const uint32_t index = (uint32_t)R()[RCX];
	if (const uint64_t *p = LongMSR(index)) {
		SetReg(RAX,(uint32_t)*p);
		SetReg(RDX,(uint32_t)(*p >> 32u));
		return;
	}
	ToLow();
	if (!CPU_RDMSR()) Fault(EXCEPTION_GP);
	SetReg(RAX,(uint32_t)reg_eax);
	SetReg(RDX,(uint32_t)reg_edx);
}
void WriteMSR() {
	Ring0();
	const uint32_t index = (uint32_t)R()[RCX];
	uint64_t v = (uint32_t)R()[RAX] | (R()[RDX] << 32u);
	if ((index >= 0xC0000100u && index <= 0xC0000102u) || index == 0xC0000082u || index == 0xC0000083u) {
		if (!Canonical(v)) Fault(EXCEPTION_GP);
	}
	if (index == 0x175 || index == 0x176) {
		if (!CPU_IsCoreI7()) v = (uint32_t)v; /* AMD's CPUs have only these bits, SYSENTER is not for long mode */
		else if (!Canonical(v)) Fault(EXCEPTION_GP);
	}
	if (uint64_t *p = LongMSR(index)) {
		*p = v;
		UpdateMode();
		return;
	}
	const bool nxe = do_nxe;
	ToLow();
	if (!CPU_WRMSR()) Fault(EXCEPTION_GP);
	if (do_nxe != nxe) FlushTLB();
}

void Group6() { /* 0F 00 */
	DecodeModRM(0);
	const unsigned int n = m.reg & 7u;
	if (n < 2) {
		const uint16_t sel = n == 0 ? cpu_long.ldt.selector : cpu_long.tr.selector;
		if (m.mod == 3) WITH_OS(SetReg(m.rm,(T)sel));
		else Write<uint16_t>(m.ea_seg,m.ea,sel);
		return;
	}
	if (n >= 6) Fault(EXCEPTION_UD);
	if (n < 4) Ring0();
	const uint16_t sel = ReadRM<uint16_t>();
	if (n == 2) LoadSystemSegment(cpu_long.ldt,sel,false);
	else if (n == 3) LoadSystemSegment(cpu_long.tr,sel,true);
	else {
		CPU_LongSegment s;
		uint32_t high;
		bool ok = LookAt(sel,s,high,'v');
		if (ok) ok = n == 4 ? (!(s.type & 8u) || (s.type & 2u)) : (s.type & 0xAu) == 2u;
		SetFlagBits(FLAG_ZF,ok ? (uint32_t)FLAG_ZF : 0u);
	}
}

void Group7() { /* 0F 01 */
	DecodeModRM(0);
	const unsigned int n = m.reg & 7u;
	if (n == 4) { /* SMSW */
		if (m.mod == 3) WITH_OS(SetReg(m.rm,(T)cpu_long.cr0));
		else Write<uint16_t>(m.ea_seg,m.ea,(uint16_t)cpu_long.cr0);
		return;
	}
	if (n == 6) { /* LMSW: it can set PE, not clear it */
		Ring0();
		const uint16_t v = ReadRM<uint16_t>();
		WriteCR0((cpu_long.cr0 & ~(uint64_t)0xEu) | (v & 0xFu));
		return;
	}
	if (m.mod == 3) {
		if (m.modrm == 0xF8 && m.l64) { /* SWAPGS */
			Ring0();
			std::swap(cpu_long.seg[gs].base,*msr.kernel_gs);
			m.base[gs] = cpu_long.seg[gs].base;
			return;
		}
		if (m.modrm == 0xF9 && CPU_HasSSE4()) { /* RDTSCP */
			if ((cpu_long.cr4 & 4u) && m.cpl != 0) Fault(EXCEPTION_GP);
			const uint64_t t = (uint64_t)CPU_RDTSC();
			SetReg(RAX,(uint32_t)t); SetReg(RDX,(uint32_t)(t >> 32u)); SetReg(RCX,CPU_TSC_AUX());
			return;
		}
		Fault(EXCEPTION_UD);
	}
	switch (n) {
		case 0:
		case 1: { /* SGDT, SIDT */
			const uint64_t base = n == 0 ? cpu_long.gdt_base : cpu_long.idt_base;
			Write<uint16_t>(m.ea_seg,m.ea,(uint16_t)(n == 0 ? cpu_long.gdt_limit : cpu_long.idt_limit));
			if (m.l64) Write<uint64_t>(m.ea_seg,m.ea + 2u,base);
			else Write<uint32_t>(m.ea_seg,m.ea + 2u,(uint32_t)base);
			break;
		}
		case 2:
		case 3: { /* LGDT, LIDT */
			Ring0();
			const uint16_t limit = Read<uint16_t>(m.ea_seg,m.ea);
			uint64_t base = m.l64 ? Read<uint64_t>(m.ea_seg,m.ea + 2u) : Read<uint32_t>(m.ea_seg,m.ea + 2u);
			if (!m.l64 && m.pre.os == 2) base &= 0xFFFFFFu;
			if (!Canonical(base)) Fault(EXCEPTION_GP);
			if (n == 2) { cpu_long.gdt_base = base; cpu_long.gdt_limit = limit; }
			else { cpu_long.idt_base = base; cpu_long.idt_limit = limit; }
			break;
		}
		case 7: { /* INVLPG */
			Ring0();
			const uint64_t la = m.l64 ? m.base[m.ea_seg] + m.ea : (uint32_t)(cpu_long.seg[m.ea_seg].base + m.ea);
			InvalidatePage(la);
			break;
		}
		default: Fault(EXCEPTION_UD);
	}
}
