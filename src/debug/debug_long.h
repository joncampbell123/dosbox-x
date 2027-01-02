/* The debugger in long mode (cputype=opteron), part of debug.cpp.
 *
 * While cpu_long.active is set (see cpu_state.h) addresses have 64 bits, the page tables four levels, and the registers, segments
 * and tables are in cpu_long. Whoever stops the machine has brought the state there (CPU_SyncState(), and the 64-bit core when it
 * returns), with the low halves in the 32-bit registers.
 *
 * In 64-bit code the segments have no base, except FS and GS. A segment in an address is then only looked at if it is one of
 * compatibility mode; "FS:" and "GS:" in front of an offset add the base (LongSegmentBase()). */

uint64_t GetAddress(uint16_t seg, uint64_t offset);

static inline bool LongMode(void) { return cpu_long.active != 0; }
/* the CPU runs 64-bit code, not that of compatibility mode */
static inline bool LongMode64(void) { return cpu_long.active != 0 && cpu_long.seg[cs].l; }

static inline uint64_t DebugIP(void) { return LongMode() ? cpu_long.rip : (uint64_t)reg_eip; }
static inline uint64_t DebugLinearIP(void) { return LongMode() ? GetAddress(SegValue(cs),cpu_long.rip) : (uint64_t)(PhysPt)(SegPhys(cs)+reg_eip); }

/* offsets and values have 32 bits outside of long mode, and wrap there */
static inline uint64_t DebugLimit(const uint64_t v) { return LongMode() ? v : (uint64_t)(uint32_t)v; }

/************************/
/* Memory and selectors */
/************************/

static bool LongToPhysical(const uint64_t address,uint64_t &phys)
{
	if (address != (uint64_t)((int64_t)(address << 16u) >> 16)) return false; /* not canonical */
	return PAGING_LongTranslate(address,phys);
}

/* A byte at a linear address. true: nothing is mapped there */
bool DEBUG_ReadByte(uint64_t address,uint8_t *val)
{
	if (!LongMode()) return mem_readb_checked((PhysPt)address,val);
	uint64_t phys;
	if (!LongToPhysical(address,phys)) return true;
	*val = physdev_readb(phys);
	return false;
}

/* 1, 2, 4 or 8 bytes */
static bool DebugRead(const uint64_t address,uint64_t &val,const unsigned int size)
{
	val = 0;
	for (unsigned int i=0;i < size;i++) {
		uint8_t b = 0;
		if (DEBUG_ReadByte(LongMode() ? address+i : (uint64_t)(PhysPt)(address+i),&b)) return true;
		val |= (uint64_t)b << (i*8u);
	}
	return false;
}

static bool DebugWrite(const uint64_t address,const uint64_t val,const unsigned int size)
{
	if (!LongMode()) {
		switch (size) {
			case 1: return mem_writeb_checked((PhysPt)address,(uint8_t)val);
			case 2: return mem_writew_checked((PhysPt)address,(uint16_t)val);
			case 4: return mem_writed_checked((PhysPt)address,(uint32_t)val);
			default: return mem_writed_checked((PhysPt)address,(uint32_t)val) || mem_writed_checked((PhysPt)address+4u,(uint32_t)(val >> 32u));
		}
	}
	for (unsigned int i=0;i < size;i++) {
		uint64_t phys;
		if (!LongToPhysical(address+i,phys)) return true;
		physdev_writeb(phys,(uint8_t)(val >> (i*8u)));
	}
	return false;
}

/* a descriptor of the GDT or LDT. Those of system segments have a second half */
static bool LongDescriptor(const uint16_t sel,uint64_t &low,uint64_t &high)
{
	const bool local = (sel & 4u) != 0;
	const uint64_t base = local ? cpu_long.ldt.base : cpu_long.gdt_base;
	const uint32_t limit = local ? cpu_long.ldt.limit : cpu_long.gdt_limit;

	low = high = 0;
	if ((local && cpu_long.ldt.unusable) || (sel & 0xFFFCu) == 0 || (sel | 7u) > limit) return false;
	if (DebugRead(base + (sel & 0xFFF8u),low,8)) return false;
	if (!(low & ((uint64_t)1u << 44u))) DebugRead(base + (sel & 0xFFF8u) + 8u,high,8);
	return true;
}

static inline uint64_t LongDescriptorBase(const uint64_t low,const uint64_t high)
{
	return ((low >> 16u) & 0xFFFFFFu) | ((low >> 32u) & 0xFF000000u) | ((low & ((uint64_t)1u << 44u)) ? 0u : (high << 32u));
}

static inline uint32_t LongDescriptorLimit(const uint64_t low)
{
	const uint32_t limit = (uint32_t)(low & 0xFFFFu) | (uint32_t)((low >> 32u) & 0xF0000u);
	return (low & ((uint64_t)1u << 55u)) ? (limit << 12u) | 0xFFFu : limit;
}

/* How an offset in a segment and code in it are meant: 64-bit without a base, or 16-bit and 32-bit with one */
static void LongSegment(const uint16_t seg,bool &l,bool &big,uint32_t &base)
{
	const CPU_LongSegment &c = cpu_long.seg[cs];
	uint64_t low,high;

	l = c.l != 0;
	big = c.l || c.db;
	base = l ? 0u : (uint32_t)c.base;
	if (seg == c.selector || !LongDescriptor(seg,low,high) || !(low & ((uint64_t)1u << 44u))) return;
	const bool code = (low & ((uint64_t)1u << 43u)) != 0;
	if (!code && c.l) return; /* data of 64-bit code */
	l = code && (low & ((uint64_t)1u << 53u)) != 0;
	big = l || (low & ((uint64_t)1u << 54u)) != 0;
	base = l ? 0u : (uint32_t)LongDescriptorBase(low,high);
}

static uint64_t LongAddress(const uint16_t seg,const uint64_t offset)
{
	bool l,big;
	uint32_t base;

	LongSegment(seg,l,big,base);
	if (!l) return (uint32_t)(base + (uint32_t)(big ? offset : (offset & 0xFFFFu)));
	return offset == (uint64_t)((int64_t)(offset << 16u) >> 16) ? offset : ~(uint64_t)0u;
}

/* "FS:" and "GS:" in a command: what to add to the offset after it */
static uint64_t LongSegmentBase(const char *text)
{
	while (*text == ' ') text++;
	if (!LongMode64() || (text[0] != 'F' && text[0] != 'G') || text[1] != 'S') return 0;
	const char *p = text+2;
	while (*p == ' ') p++;
	return *p == ':' ? cpu_long.seg[text[0] == 'F' ? fs : gs].base : 0;
}

/* One instruction. big: 32-bit code, outside of long mode where the segment says it */
static Bitu Disassemble(char *line,const uint16_t seg,const uint64_t start,const uint64_t ip,const bool big)
{
	if (LongMode()) {
		bool l,db;
		uint32_t base;
		LongSegment(seg,l,db,base);
		return l ? DasmLong(line,start,ip) : DasmI386(line,(PhysPt)start,(uint32_t)ip,db);
	}
	return DasmI386(line,(PhysPt)start,(uint32_t)ip,big);
}

/*************/
/* Registers */
/*************/

/* RAX, R8, EAX, R8D, AX, R8W, AL, AH, SPL, R8B... */
static bool LongRegister(const std::string &name,unsigned int &index,unsigned int &shift,unsigned int &bits)
{
	static const char *const names[8] = { "AX","CX","DX","BX","SP","BP","SI","DI" };

	shift = 0;
	if (name.length() >= 2 && name[0] == 'R' && isdigit((unsigned char)name[1])) {
		size_t n = 1;
		index = 0;
		while (n < name.length() && n < 3 && isdigit((unsigned char)name[n])) index = index*10u + (unsigned int)(name[n++]-'0');
		if (index < 8 || index > 15) return false;
		const std::string size = name.substr(n);
		bits = size.empty() ? 64 : size == "D" ? 32 : size == "W" ? 16 : size == "B" ? 8 : 0;
		return bits != 0;
	}
	for (index=0;index < 8;index++) {
		const std::string n = names[index];
		if (name == "R"+n) { bits = 64; return true; }
		if (name == "E"+n) { bits = 32; return true; }
		if (name == n) { bits = 16; return true; }
		if (name == (index < 4 ? n.substr(0,1) : n)+"L") { bits = 8; return true; }
		if (index < 4 && name == n.substr(0,1)+"H") { bits = 8; shift = 8; return true; }
	}
	return false;
}

/* a register that the 32-bit names of GetHexValue() do not have */
static bool LongValue(const std::string &name,uint64_t &val)
{
	unsigned int index,shift,bits;

	if (LongRegister(name,index,shift,bits)) {
		val = cpu_long.reg[index] >> shift;
		if (bits < 64) val &= ((uint64_t)1u << bits) - 1u;
	}
	else if (name == "RIP") val = cpu_long.rip;
	else if (name == "RFLAGS") val = cpu_long.rflags;
	else if (name == "CR0") val = cpu_long.cr0;
	else if (name == "CR2") val = cpu_long.cr2;
	else if (name == "CR3") val = cpu_long.cr3;
	else if (name == "CR4") val = cpu_long.cr4;
	else if (name == "CR8") val = cpu_long.cr8;
	else if (name == "FSBASE") val = cpu_long.seg[fs].base;
	else if (name == "GSBASE") val = cpu_long.seg[gs].base;
	else if (name == "KGSBASE") val = *CPU_K8_MSRPointer(0xC0000102u);
	else if (name == "SYSENTER") val = cpu_long.sysenter_eip;
	else return false;
	return true;
}

/* the 32-bit registers, after a change of cpu_long */
static void LongToLow(void)
{
	reg_eax = (uint32_t)cpu_long.reg[0]; reg_ecx = (uint32_t)cpu_long.reg[1]; reg_edx = (uint32_t)cpu_long.reg[2]; reg_ebx = (uint32_t)cpu_long.reg[3];
	reg_esp = (uint32_t)cpu_long.reg[4]; reg_ebp = (uint32_t)cpu_long.reg[5]; reg_esi = (uint32_t)cpu_long.reg[6]; reg_edi = (uint32_t)cpu_long.reg[7];
	reg_eip = (uint32_t)cpu_long.rip;
	reg_flags = (Bitu)(uint32_t)cpu_long.rflags;
}

/* SR: one register, and the text after its name. A 32-bit register clears the upper half, as an instruction would. The
 * segment registers cannot be changed. */
static bool ChangeLongRegister(char* &hex)
{
	static const struct { const char *name; uint32_t bit; } flags[] = {
		{ "CF",FLAG_CF },{ "PF",FLAG_PF },{ "AF",FLAG_AF },{ "ZF",FLAG_ZF },{ "SF",FLAG_SF },{ "TF",FLAG_TF },
		{ "IF",FLAG_IF },{ "DF",FLAG_DF },{ "OF",FLAG_OF },{ "AC",FLAG_AC },{ "ID",FLAG_ID } };
	const char *const start = hex;
	unsigned int index,shift,bits;

	while (isalnum((unsigned char)*hex)) hex++;
	const std::string name(start,(size_t)(hex-start));
	bool parsed = false;
	const uint64_t val = GetHexValue(hex,hex,&parsed);
	if (!parsed) return false;

	if (LongRegister(name,index,shift,bits)) {
		uint64_t &r = cpu_long.reg[index];
		if (bits == 64) r = val;
		else if (bits == 32) r = (uint32_t)val;
		else {
			const uint64_t mask = (((uint64_t)1u << bits) - 1u) << shift;
			r = (r & ~mask) | ((val << shift) & mask);
		}
	}
	else if (name == "RIP") cpu_long.rip = val;
	else if (name == "EIP") cpu_long.rip = (uint32_t)val;
	else if (name == "RFLAGS" || name == "EFLAGS" || name == "FLAGS") {
		const uint32_t mask = name == "FLAGS" ? (FMASK_ALL & 0xFFFFu) : FMASK_ALL;
		cpu_long.rflags = (cpu_long.rflags & ~(uint64_t)mask) | (val & mask) | 2u;
	}
	else if (name == "FSBASE") cpu_long.seg[fs].base = val;
	else if (name == "GSBASE") cpu_long.seg[gs].base = val;
	else {
		bool found = false;
		for (const auto &f : flags) {
			if (name != f.name) continue;
			cpu_long.rflags = val ? (cpu_long.rflags | f.bit) : (cpu_long.rflags & ~(uint64_t)f.bit);
			found = true;
		}
		if (!found) return false;
	}
	LongToLow();
	return true;
}

static inline unsigned int DebugXMMCount(void) { return LongMode() ? 16u : 8u; }
/* by value: cpu_long.xmm is not aligned to 16 bytes, which XMM_Reg needs */
static XMM_Reg DebugXMM(const unsigned int which)
{
	XMM_Reg r;
	if (which < 8) return fpu.xmmreg[which];
	memcpy(&r,cpu_long.xmm[which & 7u],16);
	return r;
}
static void DebugSetXMM(const unsigned int which,const XMM_Reg &r)
{
	if (which < 8) fpu.xmmreg[which] = r;
	else memcpy(cpu_long.xmm[which & 7u],&r,16);
}

/* The register window: 80 columns and 6 lines. */
static CPU_LongState oldlong;

static void SetColor(Bitu test);
bool CPU_IsHLTed(void);

static void DrawRegistersLong(void)
{
	/* index in cpu_long.reg by line and column */
	static const struct { const char *name; uint8_t index; } regs[3][6] = {
		{ {"RAX",0},{"RBX",3},{"RCX",1},{"RDX",2},{"RSI",6},{"RDI",7} },
		{ {"RBP",5},{"RSP",4},{"R8 ",8},{"R9 ",9},{"R10",10},{"R11",11} },
		{ {"R12",12},{"R13",13},{"R14",14},{"R15",15},{"RIP",16},{"",17} } };
	static const struct { char name; uint32_t bit; } flags[9] = {
		{'C',FLAG_CF},{'Z',FLAG_ZF},{'S',FLAG_SF},{'O',FLAG_OF},{'A',FLAG_AF},{'P',FLAG_PF},{'D',FLAG_DF},{'I',FLAG_IF},{'T',FLAG_TF} };
	const CPU_LongState &c = cpu_long;
	const int kernel = c.seg[ss].dpl == 3 ? fs : gs; /* the base that the code there uses */

	SetColor(0);
	werase(dbg.win_reg);
	for (int x=0;x < 3;x++) {
		for (int y=0;y < 6;y++) {
			const auto &r = regs[x][y];
			const uint64_t v = r.index < 16 ? c.reg[r.index] : r.index == 16 ? c.rip : c.seg[kernel].base;
			const uint64_t old = r.index < 16 ? oldlong.reg[r.index] : r.index == 16 ? oldlong.rip : oldlong.seg[kernel].base;
			SetColor(0);
			mvwprintw(dbg.win_reg,y,x*21,"%s=",r.index == 17 ? (kernel == fs ? "FSB" : "GSB") : r.name);
			SetColor(v != old);
			mvwprintw(dbg.win_reg,y,x*21+4,"%016llX",(unsigned long long)v);
		}
	}

	static const struct { const char *name; uint8_t y,x,seg; } segs[6] = { {"CS=",0,63,cs},{"SS=",1,63,ss},{"DS=",1,72,ds},{"ES=",2,63,es},{"FS=",3,63,fs},{"GS=",3,72,gs} };
	for (const auto &s : segs) {
		SetColor(0);
		mvwaddstr(dbg.win_reg,s.y,s.x,s.name);
		SetColor(c.seg[s.seg].selector != oldlong.seg[s.seg].selector);
		mvwprintw(dbg.win_reg,s.y,s.x+3,"%04X",c.seg[s.seg].selector);
	}
	SetColor(0);
	mvwprintw(dbg.win_reg,0,71,"%s CPL%u",c.seg[cs].l ? "Lg64" : c.seg[cs].db ? "Lg32" : "Lg16",(unsigned int)(c.seg[ss].dpl & 3u));
	mvwprintw(dbg.win_reg,2,72,"CR8=%X",(unsigned int)c.cr8);
	for (unsigned int i=0;i < 9;i++) {
		SetColor((c.rflags ^ oldlong.rflags) & flags[i].bit);
		mvwaddch(dbg.win_reg,4,63+(int)i,(c.rflags & flags[i].bit) ? flags[i].name : '.');
	}
	SetColor((c.rflags ^ oldlong.rflags) & FLAG_IOPL);
	mvwprintw(dbg.win_reg,4,73,"IOPL=%u",(unsigned int)((c.rflags & FLAG_IOPL) >> 12u));
	SetColor(0);
	mvwprintw(dbg.win_reg,5,63,"cc=%-8u %s",(unsigned int)cycle_count,CPU_IsHLTed() ? "HLT" : "RUN");
	wrefresh(dbg.win_reg);
}

/* All registers in a line of a log */
#if C_HEAVY_DEBUG
static void LongLogRegisters(std::ostream &out,const uint64_t *reg)
{
	static const char *const names[16] = { "RAX","RBX","RCX","RDX","RSI","RDI","RBP","RSP","R8","R9","R10","R11","R12","R13","R14","R15" };
	static const uint8_t order[8] = { 0,3,1,2,6,7,5,4 };
	for (unsigned int i=0;i < 16;i++) out << " " << names[i] << ":" << std::setw(16) << reg[i < 8 ? order[i] : i];
}
#endif

/* the operand in memory: its address, and its value (by the size of the last instruction). text is after the '[' */
static void AnalyzeLongOperand(char *text,const int segment,char *result)
{
	uint64_t address = GetHexValue(text,text),val = 0;
	const int bits = DasmLastOperandSize();

	if (segment == fs || segment == gs) address += cpu_long.seg[segment].base;
	if (DebugRead(address,val,(unsigned int)bits/8u)) sprintf(result,"[illegal] @%08llX",(unsigned long long)address);
	else sprintf(result,"=%0*llX @%08llX",bits/4,(unsigned long long)val,(unsigned long long)address);
}

/**********************/
/* Tables and commands */
/**********************/

static void LongDescriptorText(const char *name,const uint64_t low,const uint64_t high,char *out1,char *out2)
{
	const unsigned int type = (unsigned int)(low >> 40u) & 0x1Fu,dpl = (unsigned int)(low >> 45u) & 3u,p = (unsigned int)(low >> 47u) & 1u;

	if (type == 0x0C) { /* call gate */
		sprintf(out1,"%s: s:%04X type:%02X p",name,(unsigned int)(low >> 16u) & 0xFFFFu,type);
		sprintf(out2,"    o:%016llX dpl : %01X %1X",(unsigned long long)((low & 0xFFFFu) | ((low >> 32u) & 0xFFFF0000u) | (high << 32u)),dpl,p);
		return;
	}
	sprintf(out1,"%s: b:%0*llX type:%02X parlbg",name,(type & 0x10u) ? 8 : 16,(unsigned long long)LongDescriptorBase(low,high),type);
	sprintf(out2,"    l:%08X dpl : %01X %1X%1X%1X%1X%1X%1X",(unsigned int)LongDescriptorLimit(low),dpl,p,(unsigned int)(low >> 52u) & 1u,
		(unsigned int)(low >> 40u) & 1u,(unsigned int)(low >> 53u) & 1u,(unsigned int)(low >> 54u) & 1u,(unsigned int)(low >> 55u) & 1u);
}

static bool LongSelectorInfo(const char *name,const uint16_t sel,char *out1,char *out2)
{
	uint64_t low,high;
	if (!LongDescriptor(sel,low,high)) { *out1 = *out2 = 0; return false; }
	LongDescriptorText(name,low,high,out1,out2);
	return true;
}

/* GDT, or LDT with local set */
static void LogLongDescriptors(const bool local)
{
	const uint64_t base = local ? cpu_long.ldt.base : cpu_long.gdt_base;
	const uint32_t limit = local ? cpu_long.ldt.limit : cpu_long.gdt_limit;

	if (local && cpu_long.ldt.unusable) { DEBUG_ShowMsg("No LDT"); return; }
	DEBUG_BeginPagedContent();
	DEBUG_ShowMsg("%s Base:%016llX Limit:%08X",local ? "LDT" : "GDT",(unsigned long long)base,(unsigned int)limit);
	for (uint32_t sel=0;sel + 7u <= limit && sel < 0x10000u;sel += 8u) {
		uint64_t low,high;
		char name[8],out1[200],out2[200];
		if (!LongDescriptor((uint16_t)(sel | (local ? 4u : 0u)),low,high) || low == 0) continue;
		sprintf(name,"%04X",(unsigned int)(sel | (local ? 4u : 0u)));
		LongDescriptorText(name,low,high,out1,out2);
		DEBUG_ShowMsg("%s",out1);
		DEBUG_ShowMsg("%s",out2);
		if (!(low & ((uint64_t)1u << 44u))) sel += 8u; /* a system segment has 16 bytes */
	}
	DEBUG_EndPagedContent();
}

static bool LongGate(const uint8_t num,uint16_t &sel,uint64_t &offset,uint64_t &low)
{
	uint64_t high;
	if (num*16u + 15u > cpu_long.idt_limit || DebugRead(cpu_long.idt_base + num*16u,low,8) || DebugRead(cpu_long.idt_base + num*16u + 8u,high,8)) return false;
	sel = (uint16_t)(low >> 16u);
	offset = (low & 0xFFFFu) | ((low >> 32u) & 0xFFFF0000u) | (high << 32u);
	return true;
}

static void LogLongIDT(void)
{
	DEBUG_BeginPagedContent();
	DEBUG_ShowMsg("IDT Base:%016llX Limit:%08X",(unsigned long long)cpu_long.idt_base,(unsigned int)cpu_long.idt_limit);
	for (unsigned int i=0;i < 256;i++) {
		uint16_t sel;
		uint64_t offset,low;
		if (!LongGate((uint8_t)i,sel,offset,low) || low == 0) continue;
		DEBUG_ShowMsg("%04X: sel:%04X off:%016llX type:%02X dpl:%X ist:%X%s",i,sel,(unsigned long long)offset,(unsigned int)(low >> 40u) & 0x1Fu,
			(unsigned int)(low >> 45u) & 3u,(unsigned int)(low >> 32u) & 7u,(low & ((uint64_t)1u << 47u)) ? "" : " not present");
	}
	DEBUG_EndPagedContent();
}

#define LONG_PAGE_ADDR	0x000FFFFFFFFFF000ull
#define LONG_PAGE_NX	((uint64_t)1u << 63u)

/* The way through the page tables to one page: number is the linear address without the last three digits */
static void LogLongPage(uint64_t number)
{
	static const char *const names[4] = { "PTE","PDE","PDPTE","PML4E" };
	const uint64_t address = (uint64_t)((int64_t)(number << 28u) >> 16);
	uint64_t entry = cpu_long.cr3,rights = 6u,nx = 0;

	number = (address >> 12u);
	for (int level=3;level >= 0;level--) {
		const unsigned int shift = 12u + (unsigned int)level*9u;
		const uint64_t at = (entry & LONG_PAGE_ADDR) + ((address >> shift) & 0x1FFu)*8u;
		entry = PAGING_ReadEntry64(at);
		DEBUG_ShowMsg("%-5s at %010llX: %016llX",names[level],(unsigned long long)at,(unsigned long long)entry);
		if (!(entry & 1u)) {
			DEBUG_ShowMsg("page %013llXxxx: not present",(unsigned long long)number);
			return;
		}
		rights &= entry;
		nx |= entry & LONG_PAGE_NX;
		if (level == 0 || (level < 3 && (entry & 0x80u))) {
			const uint64_t offset = ((uint64_t)1u << shift) - 1u;
			const uint64_t phys = (entry & LONG_PAGE_ADDR & ~offset) | (address & offset);
			DEBUG_ShowMsg("page %013llXxxx -> %07llXxxx  %s %s %s [d=%x|a=%x|g=%x]%s",(unsigned long long)number,(unsigned long long)(phys >> 12u),
				(rights & 4u) ? "user" : "supervisor",(rights & 2u) ? "read/write" : "read only",nx ? "no execute" : "execute",
				(unsigned int)(entry >> 6u) & 1u,(unsigned int)(entry >> 5u) & 1u,(unsigned int)(entry >> 8u) & 1u,
				level == 2 ? " 1 GB page" : level == 1 ? " 2 MB page" : "");
			return;
		}
	}
}

/* All pages, those with adjacent addresses and the same rights as one */
struct LongPageRun {
	uint64_t	address,phys,size;
	uint32_t	kind;		/* bits 1 and 2 as in the entry, bit 3: no execute, bits 4 and up: level */
};

static void ShowLongPageRun(const LongPageRun &r)
{
	static const char *const sizes[3] = { "4 KB","2 MB","1 GB" };
	if (r.size == 0) return;
	DEBUG_ShowMsg("%016llX-%016llX -> %010llX %s%s%s %s",(unsigned long long)r.address,(unsigned long long)(r.address + r.size - 1u),(unsigned long long)r.phys,
		(r.kind & 4u) ? "u" : "s",(r.kind & 2u) ? "w" : "-",(r.kind & 8u) ? "-" : "x",sizes[r.kind >> 4u]);
}

static void WalkLongPages(const uint64_t table,const unsigned int level,const uint64_t address,const uint64_t rights,const uint64_t nx,LongPageRun &run)
{
	const unsigned int shift = 12u + level*9u;
	for (unsigned int i=0;i < 512;i++) {
		const uint64_t entry = PAGING_ReadEntry64((table & LONG_PAGE_ADDR) + i*8u);
		if (!(entry & 1u)) continue;
		uint64_t at = address | ((uint64_t)i << shift);
		if (level == 3 && i >= 256) at |= 0xFFFF000000000000ull;
		const uint64_t r = rights & entry,n = nx | (entry & LONG_PAGE_NX);
		if (level != 0 && (level == 3 || !(entry & 0x80u))) {
			WalkLongPages(entry,level-1u,at,r,n,run);
			continue;
		}
		const uint64_t size = (uint64_t)1u << shift,phys = entry & LONG_PAGE_ADDR & ~(size - 1u);
		const uint32_t kind = (uint32_t)r | (n ? 8u : 0u) | (level << 4u);
		if (run.size != 0 && run.kind == kind && run.address + run.size == at && run.phys + run.size == phys) {
			run.size += size;
			continue;
		}
		ShowLongPageRun(run);
		run.address = at; run.phys = phys; run.size = size; run.kind = kind;
	}
}

static void LogLongPages(char *text)
{
	bool parsed = false;

	DEBUG_BeginPagedContent();
	while (*text == ' ') text++;
	const uint64_t number = (*text == 0 || *text == '*') ? 0 : GetHexValue(text,text,&parsed);
	if (parsed) LogLongPage(number);
	else {
		LongPageRun run = { 0,0,0,0 };
		WalkLongPages(cpu_long.cr3,3,0,6u,0,run);
		ShowLongPageRun(run);
	}
	DEBUG_EndPagedContent();
}

static void LogLongCPUInfo(void)
{
	static const char *const names[6] = { "ES","CS","SS","DS","FS","GS" };
	const CPU_LongState &c = cpu_long;

	DEBUG_BeginPagedContent();
	DEBUG_ShowMsg("long mode, %s code, cpl=%x",c.seg[cs].l ? "64-bit" : c.seg[cs].db ? "32-bit" : "16-bit",(unsigned int)(c.seg[ss].dpl & 3u));
	DEBUG_ShowMsg("cr0:%016llX cr2:%016llX cr3:%016llX",(unsigned long long)c.cr0,(unsigned long long)c.cr2,(unsigned long long)c.cr3);
	DEBUG_ShowMsg("cr4:%016llX cr8:%X rflags:%016llX [iopl=%x nt=%x]",(unsigned long long)c.cr4,(unsigned int)c.cr8,(unsigned long long)c.rflags,
		(unsigned int)(c.rflags >> 12u) & 3u,(unsigned int)(c.rflags >> 14u) & 1u);
	for (unsigned int i=0;i < 6;i++) {
		const CPU_LongSegment &s = c.seg[i];
		DEBUG_ShowMsg("%s selector=%04X base=%016llX limit=%08X type=%X dpl=%X%s",names[i],s.selector,(unsigned long long)s.base,(unsigned int)s.limit,
			s.type,s.dpl,s.unusable ? " null" : "");
	}
	DEBUG_ShowMsg("TR selector=%04X base=%016llX limit=%08X",c.tr.selector,(unsigned long long)c.tr.base,(unsigned int)c.tr.limit);
	DEBUG_ShowMsg("LDT selector=%04X base=%016llX limit=%08X%s",c.ldt.selector,(unsigned long long)c.ldt.base,(unsigned int)c.ldt.limit,c.ldt.unusable ? " none" : "");
	DEBUG_ShowMsg("GDT base=%016llX limit=%08X",(unsigned long long)c.gdt_base,(unsigned int)c.gdt_limit);
	DEBUG_ShowMsg("IDT base=%016llX limit=%08X",(unsigned long long)c.idt_base,(unsigned int)c.idt_limit);
	static const struct { const char *name; uint32_t msr; } msrs[] = { {"EFER",0xC0000080u},{"STAR",0xC0000081u},{"LSTAR",0xC0000082u},
		{"CSTAR",0xC0000083u},{"SFMASK",0xC0000084u},{"KernelGSbase",0xC0000102u} };
	for (const auto &r : msrs) DEBUG_ShowMsg("%s=%016llX",r.name,(unsigned long long)*CPU_K8_MSRPointer(r.msr));

	if (!c.tr.unusable) {
		/* the stacks in the TSS */
		for (unsigned int i=0;i <= 10;i++) {
			uint64_t sp;
			if (i == 3 || DebugRead(c.tr.base + 4u + i*8u,sp,8) || sp == 0) continue;
			if (i < 3) DEBUG_ShowMsg("TSS RSP%u=%016llX",i,(unsigned long long)sp);
			else DEBUG_ShowMsg("TSS IST%u=%016llX",i-3u,(unsigned long long)sp);
		}
	}
	DEBUG_EndPagedContent();
}
