/* Dynamic translation of 64-bit code, for x86-64 hosts: what writes the host's instructions (core_long.cpp, dyn.h) */

/* Eleven registers of the guest are always in registers of the host while translated code runs, the other five stay in cpu_long.
 * RBP points at cpu_long, RAX, R14 and R15 are for the translated code itself. The flags of the guest are in the low byte
 * of cpu_long.rflags, but OF is in dyn.of: LAHF and SETO write them */
enum { HAX = 0,HCX,HDX,HBX,HSP,HBP,HSI,HDI,H8,H9,H10,H11,H12,H13,H14,H15 };
const int8_t home[16] = { H8,HCX,HDX,HBX,H12,H9,HSI,HDI, H10,-1,-1,-1,H11,H13,-1,-1 };

/* condition codes */
enum { CC_O = 0,CC_NO,CC_B,CC_AE,CC_E,CC_NE,CC_BE,CC_A,CC_S,CC_NS,CC_P,CC_NP,CC_L,CC_GE,CC_LE,CC_G };

struct Emitter {
	uint8_t		*pos;			/* where to write, not where it runs */

	void B(const unsigned int v) { *pos++ = (uint8_t)v; }
	void D(const uint32_t v) { host_writed(pos,v); pos += 4; }
	void Q(const uint64_t v) { host_writeq(pos,v); pos += 8; }

	void Start(const uint8_t prefix,const bool w,const unsigned int op,const int reg,const int index,const int rm,const bool bytes) {
		if (prefix) B(prefix);
		const unsigned int rex = 0x40u | (w ? 8u : 0u) | ((reg & 8) ? 4u : 0u) | ((index & 8) ? 2u : 0u) | ((rm & 8) ? 1u : 0u);
		if (rex != 0x40u || bytes) B(rex); /* with REX the byte registers 4 to 7 are SPL to DIL */
		if (op > 0xFFFFu) B(op >> 16u); /* 0F 38 and 0F 3A */
		if (op > 0xFFu) B(op >> 8u);
		B(op);
	}
	/* op reg,rm with both in registers. op: with 0F as the high byte if it has one. bytes: there is a byte register */
	void RR(const uint8_t prefix,const bool w,const unsigned int op,const int reg,const int rm,const bool bytes=false) {
		Start(prefix,w,op,reg,0,rm,bytes);
		B(0xC0u | ((unsigned int)(reg & 7) << 3u) | (unsigned int)(rm & 7));
	}
	/* op reg,[base + index * 2^scale + disp]. No index: -1, no base: -1 */
	void RM(const uint8_t prefix,const bool w,const unsigned int op,const int reg,const int base,const int index,const unsigned int scale,
		const int32_t disp,const bool bytes=false) {
		Start(prefix,w,op,reg,index < 0 ? 0 : index,base < 0 ? 0 : base,bytes);
		const unsigned int r = (unsigned int)(reg & 7) << 3u;
		const unsigned int mod = base < 0 ? 0u : (disp == 0 && (base & 7) != HBP) ? 0u : (disp >= -128 && disp <= 127) ? 1u : 2u;
		if (index >= 0 || base < 0 || (base & 7) == HSP) {
			B((mod << 6u) | r | 4u);
			B((scale << 6u) | (unsigned int)((index < 0 ? HSP : index) & 7) << 3u | (unsigned int)((base < 0 ? HBP : base) & 7));
		}
		else B((mod << 6u) | r | (unsigned int)(base & 7));
		if (mod == 1u) B((uint8_t)disp);
		else if (mod == 2u || base < 0) D((uint32_t)disp);
	}
	/* a variable of DOSBox-X, all of them are in reach of RBP */
	static int64_t Distance(const void *p) { return (int64_t)((uintptr_t)p - ((uintptr_t)&cpu_long + 128u)); }
	void RV(const uint8_t prefix,const bool w,const unsigned int op,const int reg,const void *var,const bool bytes=false) {
		RM(prefix,w,op,reg,HBP,-1,0,(int32_t)Distance(var),bytes);
	}

	void Move(const int to,const int from) { if (to != from) RR(0,true,0x8B,to,from); }
	void Load(const int to,const void *var) { RV(0,true,0x8B,to,var); }
	void Load32(const int to,const void *var) { RV(0,false,0x8B,to,var); }
	void Store(const void *var,const int from) { RV(0,true,0x89,from,var); }
	void Constant(const int to,const uint64_t v) { /* the flags stay */
		if (v <= 0xFFFFFFFFu) { if (to & 8) B(0x41); B(0xB8u | (unsigned int)(to & 7)); D((uint32_t)v); }
		else if (v == Sext<uint32_t>((uint32_t)v)) { RR(0,true,0xC7,0,to); D((uint32_t)v); }
		else { B(0x48u | ((to & 8) ? 1u : 0u)); B(0xB8u | (unsigned int)(to & 7)); Q(v); }
	}
	void Lea(const int to,const int base,const int32_t disp) { RM(0,true,0x8D,to,base,-1,0,disp); }
	/* op with an immediate byte: /n */
	void GroupImm8(const bool w,const unsigned int op,const unsigned int n,const int rm,const unsigned int imm) { RR(0,w,op,(int)n,rm); B(imm); }
	void ByteVarImm(const unsigned int n,const void *var,const unsigned int imm) { RV(0,false,0x80,(int)n,var); B(imm); } /* OR 1, AND 4, XOR 6, CMP 7 */
	void TestByteVar(const void *var,const unsigned int imm) { RV(0,false,0xF6,0,var); B(imm); }

	/* jumps: what is returned is where the distance is */
	uint8_t *Jcc(const unsigned int cc) { B(0x0F); B(0x80u | cc); D(0); return pos - 4; }
	uint8_t *Jmp() { B(0xE9); D(0); return pos - 4; }
	void JmpTo(const uint8_t *to) { uint8_t *p = Jmp(); Patch(p,to); }
	void JccTo(const unsigned int cc,const uint8_t *to) { uint8_t *p = Jcc(cc); Patch(p,to); }
	void JmpReg(const int r) { if (r & 8) B(0x41); B(0xFF); B(0xE0u | (unsigned int)(r & 7)); }
	static void Patch(uint8_t *at,const uint8_t *to) { host_writed(at,(uint32_t)(to - (at + 4))); }
	void Here(uint8_t *at) { Patch(at,pos); }
};
