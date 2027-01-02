/* Dynamic translation of 64-bit code, for x86-64 hosts: from the guest's instructions to those of the host (core_long.cpp, dyn.h) */

inline unsigned int DynJumpIndex(const uint64_t rip) { return (unsigned int)(rip ^ (rip >> 9u)) & (DYN_JUMPS - 1u); }

/* the arithmetic flags, in three groups */
enum { DF_CF = 1,DF_OF = 2,DF_REST = 4,DF_ALL = 7 };

struct DynInsn {
	uint64_t	ip;
	const uint8_t	*bytes;
	uint8_t		len;
	uint8_t		rex,os,as,seg,rep;
	uint8_t		flat_seg;	/* the prefix of a segment that is flat */
	bool		p66,lock;
	uint16_t	op;		/* 100h to 1FFh: 0F xx */
	uint8_t		modrm,mod,reg,rm;	/* mod is 3 also without a ModR/M byte */
	int8_t		base,index;	/* -1: none */
	uint8_t		scale;
	bool		relative;	/* to RIP */
	int32_t		disp;
	uint64_t	imm;
	bool		c32;		/* in 32-bit code */
	bool		end;		/* the interpreter runs it, and the block ends */
	uint8_t		reads,sets,changes;	/* DF_*: sets are always set, changes maybe */
	uint8_t		need;		/* what has to be stored */

	uint64_t Cut(const uint64_t a) const { return c32 ? (uint32_t)a : a; }
	uint64_t Next() const { return Cut(ip + len); }
};

struct Translator : Emitter {
	DynInsn		insns[DYN_MAX_INSNS];
	unsigned int	count;
	uint32_t	mode;
	bool		c32;		/* DYN_32 */
	const DynInsn	*in;		/* the one that is translated */
	unsigned int	number;
	uint8_t		host_flags;	/* DF_*: these are in the flags of the host now */
	int		host_flags_from;	/* and this instruction set them */
	bool		guest_mxcsr;	/* the MXCSR of the host is that of the guest */
	uint8_t		*body;

	/* The x87. While a block runs, registers of the guest can be in those of the host, and what its instructions have done to
	 * TOP, the tags, the status word and the pointers is only known here: X87Flush() writes it. The host has the control word of
	 * the guest then (dyn.x87), and flags of exceptions only from the guest's instructions. TOP is a part of the block, which
	 * checks it before its first x87 instruction */
	struct X87State {
		bool		ready;		/* dyn.x87 is set */
		bool		known;		/* TOP is 'top', else that is a guess */
		bool		entry;		/* TOP is as at the start of the block */
		int8_t		entry_top;	/* the first check, -1: none */
		uint8_t		top;
		bool		top_dirty;
		uint8_t		checked,valid,valid_dirty;	/* the tags, by the number of the register, not from TOP on */
		uint8_t		held[8],count;	/* the registers in the host, from its ST(0) on */
		uint8_t		dirty;		/* the ones of them that are not in memory */
		uint16_t	host_c;		/* the condition codes that are in the host */
		bool		clear_c1;
		bool		exceptions;	/* there can be new ones in the host */
		int8_t		insn,operand;	/* the last instruction, and with an operand in memory. -1: none here */

		bool Status() const { return top_dirty || host_c || clear_c1 || exceptions; }
		bool Pending() const { return Status() || valid_dirty || count || insn >= 0 || operand >= 0; }
	} x87;

	struct Slow {
		uint8_t		*from[4];
		unsigned int	froms;
		const uint8_t	*resume,*after;
		const DynInsn	*in;
		int		number;
		uint8_t		kind,size;
		bool		mxcsr,mxcsr_after;	/* the MXCSR of the guest is loaded, before and after the instruction */
		bool		flags;		/* load the flags after the interpreter */
		bool		finished;	/* 'after' is known */
		X87State	x87,x87_after;
	};
	std::vector<Slow>	slow;
	struct Exit {			/* a conditional jump out of the block */
		uint8_t		*from;
		uint64_t	target;
		unsigned int	left;
		X87State	x87;
		bool		variant;	/* TOP is another one */
	};
	std::vector<Exit>	exits;

	/**************************************************************** decoding */

	static bool HasModRM(const unsigned int op) {
		if (op < 0x100u) {
			if (op < 0x40u) return (op & 7u) < 4u;
			return op == 0x63 || op == 0x69 || op == 0x6B || (op >= 0x80 && op <= 0x8F) || op == 0xC0 || op == 0xC1 || op == 0xC6 || op == 0xC7 ||
				(op >= 0xD0 && op <= 0xD3) || (op >= 0xD8 && op <= 0xDF) || op == 0xF6 || op == 0xF7 || op == 0xFE || op == 0xFF;
		}
		if (op >= 0x200u) return true;
		return !((op >= 0x180 && op <= 0x18F) || (op >= 0x1C8 && op <= 0x1CF) || op == 0x177 || op == 0x10E);
	}
	/* false: only the interpreter knows what this is, and where the next one starts */
	static bool IsKnown(const unsigned int op) {
		if (op < 0x100u) {
			if (op < 0x40u) return (op & 7u) < 6u;
			return (op >= 0x50 && op <= 0x5F) || op == 0x63 || (op >= 0x68 && op <= 0x6B) || (op >= 0x70 && op <= 0x81) || (op >= 0x83 && op <= 0x8D) ||
				(op >= 0x8F && op <= 0x99) || op == 0x9B || op == 0x9C || (op >= 0xA0 && op <= 0xC3) || (op >= 0xC6 && op <= 0xC9) ||
				(op >= 0xD0 && op <= 0xD3) || (op >= 0xD7 && op <= 0xDF) || (op >= 0xE8 && op <= 0xE9) || op == 0xEB || (op >= 0xF5 && op <= 0xFF);
		}
		if (op >= 0x200u) return true;
		return op == 0x10D || op == 0x10E || (op >= 0x110 && op <= 0x11F) || (op >= 0x128 && op <= 0x12F) || (op >= 0x140 && op <= 0x17F) || (op >= 0x180 && op <= 0x19F) ||
			(op >= 0x1A3 && op <= 0x1A5) || (op >= 0x1AB && op <= 0x1B1) || op == 0x1B3 || op == 0x1B6 || op == 0x1B7 || (op >= 0x1BA && op <= 0x1FE);
	}
	static bool LockAllowed(const DynInsn &i) {
		if (i.mod == 3) return false;
		const unsigned int n = i.reg & 7u,op = i.op;
		if (op < 0x40u) return (op & 7u) < 2u && (op >> 3u) != 7u;
		if (op >= 0x80 && op <= 0x83) return n != 7u;
		if (op == 0x86 || op == 0x87) return true;
		if (op == 0xF6 || op == 0xF7) return n == 2u || n == 3u;
		if (op == 0xFE || op == 0xFF) return n < 2u;
		return op == 0x1AB || op == 0x1B3 || op == 0x1BB || op == 0x1B0 || op == 0x1B1 || op == 0x1C0 || op == 0x1C1 || op == 0x1C7 || (op == 0x1BA && n >= 5u);
	}

	/* false: it is not completely in these bytes */
	bool DecodeOne(DynInsn &i,const uint8_t * const p,const unsigned int avail,const uint64_t ip) {
		unsigned int n = 0;
		memset(&i,0,sizeof(i));
		i.ip = ip; i.bytes = p; i.c32 = c32; i.os = 4; i.as = c32 ? 4 : 8; i.seg = i.flat_seg = NO_SEG; i.mod = 3; i.base = i.index = -1;
		i.reads = DF_ALL;
		for (;;) {
			if (n == avail) return false;
			const uint8_t b = p[n++];
			if (!c32 && (b & 0xF0u) == 0x40u) {
				if (n == avail) return false;
				const uint8_t next = p[n];
				if (IsPrefix(next)) continue; /* it does not count */
				i.rex = b;
				if (b & 8u) i.os = 8;
				i.op = next; n++;
				break;
			}
			if (b == 0x66) { i.p66 = true; i.os = 2; }
			else if (b == 0x67) { if (c32) { i.end = true; return true; } i.as = 4; } /* 16-bit addresses: rare */
			else if (b == 0x64) i.seg = fs;
			else if (b == 0x65) i.seg = gs;
			else if (b == 0xF0) i.lock = true;
			else if (b == 0xF2 || b == 0xF3) i.rep = b;
			else if (b != 0x26 && b != 0x2E && b != 0x36 && b != 0x3E) { i.op = b; break; }
			else if (c32) { /* they are flat. In 64-bit code these do not count */
				i.seg = b == 0x2E ? (uint8_t)cs : (uint8_t)NO_SEG;
				i.flat_seg = b == 0x26 ? (uint8_t)es : b == 0x36 ? (uint8_t)ss : (uint8_t)ds;
			}
			if (n > 14u) { i.end = true; return true; }
		}
		if (i.op == 0x0F) {
			if (n == avail) return false;
			i.op = (uint16_t)(0x100u | p[n++]);
			if ((i.op == 0x138 || i.op == 0x13A) && CPU_HasSSE4()) { /* 0F 38 xx is 2xx here, 0F 3A xx is 3xx */
				if (n == avail) return false;
				i.op = (uint16_t)((i.op == 0x138 ? 0x200u : 0x300u) | p[n++]);
			}
		}
		if (c32) {
			const auto done = [&]() { i.len = (uint8_t)n; if (n > 15u) i.end = true; else Classify(i); return true; };
			if ((i.op & 0xFFF0u) == 0x40u) { /* INC and DEC, as FF /0 and /1 */
				i.reg = (i.op >> 3u) & 1u; i.rm = i.op & 7u; i.op = 0xFF;
				return done();
			}
			if (i.op >= 0xA0 && i.op <= 0xA3) { /* as 8A, 8B, 88 and 89 with only a displacement */
				if (n + 4u > avail) return false;
				i.disp = (int32_t)host_readd(p + n); n += 4u;
				i.mod = 0; i.reg = RAX; i.op = (uint16_t)(0x88u | (i.op & 1u) | (i.op < 0xA2u ? 2u : 0u));
				return done();
			}
			if (i.op == 0x60 || i.op == 0x61) return done(); /* PUSHA, POPA: interpreted */
			if (i.op == 0x63) { i.end = true; return true; } /* ARPL */
		}
		const unsigned int op = i.op;
		const bool newer = CPU_HasSSE4() ? ((op == 0x9E || op == 0x9F) || (op == 0x1B8 && i.rep == 0xF3)) : (c32 && (op == 0x9E || op == 0x9F)); /* LAHF, SAHF, POPCNT */
		if (!IsKnown(op) && !newer) { i.end = true; return true; }
		if (HasModRM(op)) {
			if (n == avail) return false;
			i.modrm = p[n++];
			i.mod = i.modrm >> 6u;
			i.reg = (uint8_t)(((i.modrm >> 3u) & 7u) | ((i.rex & 4u) << 1u));
			i.rm = (uint8_t)((i.modrm & 7u) | ((i.rex & 1u) << 3u));
			if (i.mod != 3) {
				unsigned int size = i.mod == 1 ? 1u : i.mod == 2 ? 4u : 0u;
				if ((i.modrm & 7u) == 4u) {
					if (n == avail) return false;
					const uint8_t sib = p[n++];
					const unsigned int index = ((sib >> 3u) & 7u) | ((i.rex & 2u) << 2u);
					if ((sib & 7u) == 5u && i.mod == 0) size = 4;
					else i.base = (int8_t)((sib & 7u) | ((i.rex & 1u) << 3u));
					if (index != 4u) { i.index = (int8_t)index; i.scale = sib >> 6u; }
				}
				else if ((i.modrm & 7u) == 5u && i.mod == 0) { size = 4; i.relative = !c32; }
				else i.base = (int8_t)i.rm;
				if (n + size > avail) return false;
				if (size == 1) i.disp = (int8_t)p[n];
				else if (size == 4) i.disp = (int32_t)host_readd(p + n);
				n += size;
			}
		}
		const unsigned int size = ImmediateSize(i);
		if (n + size > avail) return false;
		if (size == 1) i.imm = Sext<uint8_t>(p[n]);
		else if (size == 2) i.imm = Sext<uint16_t>(host_readw(p + n));
		else if (size == 3) i.imm = host_readw(p + n) | ((uint32_t)p[n + 2u] << 16u);
		else if (size == 4) i.imm = Sext<uint32_t>(host_readd(p + n));
		else if (size == 8) i.imm = host_readq(p + n);
		n += size;
		i.len = (uint8_t)n;
		if (n > 15u) { i.end = true; return true; }
		Classify(i);
		return true;
	}
	static unsigned int ImmediateSize(const DynInsn &i) {
		const unsigned int op = i.op,wide = i.os == 2 ? 2u : 4u;
		if (op < 0x40u) return (op & 7u) == 4u ? 1u : (op & 7u) == 5u ? wide : 0u;
		switch (op) {
			case 0x68: case 0x69: case 0x81: case 0xA9: case 0xC7: case 0xE8: case 0xE9: return wide;
			case 0x6A: case 0x6B: case 0x80: case 0x83: case 0xA8: case 0xC0: case 0xC1: case 0xC6: case 0xEB: return 1;
			case 0xA0: case 0xA1: case 0xA2: case 0xA3: return i.as;
			case 0xC2: return 2;
			case 0xC8: return 3;
			case 0xF6: return (i.reg & 7u) < 2u ? 1u : 0u;
			case 0xF7: return (i.reg & 7u) < 2u ? wide : 0u;
			case 0x170: case 0x171: case 0x172: case 0x173: case 0x1A4: case 0x1AC: case 0x1BA: case 0x1C2: case 0x1C4: case 0x1C5: case 0x1C6: case 0x10F: return 1;
			default: break;
		}
		if (op >= 0x300u) return 1;
		if ((op >= 0x70 && op < 0x80) || (op >= 0xB0 && op < 0xB8)) return 1;
		if (op >= 0xB8 && op < 0xC0) return i.os;
		if (op >= 0x180 && op < 0x190) return wide;
		return 0;
	}
	static uint8_t ConditionReads(const unsigned int cc) {
		switch ((cc >> 1u) & 7u) {
			case 0: return DF_OF;
			case 1: return DF_CF;
			case 3: return DF_CF | DF_REST;
			case 2: case 4: case 5: return DF_REST;
			default: return DF_OF | DF_REST;
		}
	}
	/* which of them end a block, and what they do with the flags. This has to be true in the interpreter as well */
	static void Classify(DynInsn &i) {
		const unsigned int op = i.op,n = i.reg & 7u;
		if (i.lock && !LockAllowed(i)) { i.end = true; return; }
		const auto flags = [&](const unsigned int reads,const unsigned int sets,const unsigned int changes=0) {
			i.reads = (uint8_t)reads; i.sets = (uint8_t)sets; i.changes = (uint8_t)(sets | changes);
		};
		if (op < 0x40u || (op >= 0x80 && op <= 0x83)) {
			const unsigned int alu = op < 0x40u ? op >> 3u : n;
			flags(alu == ALU_ADC || alu == ALU_SBB ? DF_CF : 0,DF_ALL);
			return;
		}
		switch (op) {
			case 0x84: case 0x85: case 0xA8: case 0xA9: case 0x69: case 0x6B: case 0xA6: case 0xA7: case 0xAE: case 0xAF:
				flags(0,DF_ALL); break;
			case 0x63: case 0x68: case 0x6A: case 0x86: case 0x87: case 0x88: case 0x89: case 0x8A: case 0x8B: case 0x8C: case 0x8D: case 0x8F:
			case 0x98: case 0x99: case 0xA0: case 0xA1: case 0xA2: case 0xA3: case 0xA4: case 0xA5: case 0xAA: case 0xAB: case 0xAC: case 0xAD:
			case 0xC6: case 0xC7: case 0xC8: case 0xC9: case 0xD7: case 0xFC: case 0xFD:
				flags(0,0); break;
			case 0xC0: case 0xC1: case 0xD0: case 0xD1:
				if (n >= 4u && ((op >= 0xD0 ? 1u : (unsigned int)i.imm) & (i.os == 8 && (op & 1u) ? 63u : 31u)) != 0) flags(0,DF_ALL);
				else if (n >= 2u) flags(DF_ALL,0,DF_CF | DF_OF); /* not a full setter: RCL, RCR, or by 0 */
				else flags(0,0,DF_CF | DF_OF);
				break;
			case 0xD2: case 0xD3: flags(DF_ALL,0,n < 4u ? DF_CF | DF_OF : DF_ALL); break;
			case 0xF5: flags(DF_CF,0,DF_CF); break;
			case 0xF8: case 0xF9: flags(0,DF_CF); break;
			case 0xF6: case 0xF7:
				if (n == 2u || n >= 6u) flags(0,0);
				else flags(0,DF_ALL);
				break;
			case 0xFE:
				if (n >= 2u) i.end = true;
				flags(DF_CF,DF_ALL); break;
			case 0xFF:
				if (n < 2u) flags(DF_CF,DF_ALL);
				else if (n == 6u) flags(0,0);
				else if (n == 3u || n == 5u || n == 7u) i.end = true;
				break;
			case 0xFB: i.end = true; break;
			case 0x1A3: case 0x1AB: case 0x1B3: case 0x1BA: case 0x1BB: flags(0,DF_CF); break;
			case 0x1A4: case 0x1AC:
				if (((unsigned int)i.imm & (i.os == 8 ? 63u : 31u)) != 0) flags(0,DF_ALL);
				break;
			case 0x1A5: case 0x1AD: flags(DF_ALL,0,DF_ALL); break;
			case 0x1AF: case 0x1BC: case 0x1BD: case 0x1B0: case 0x1B1: case 0x1C0: case 0x1C1: case 0x12E: case 0x12F:
			case 0x1B8: case 0x217: case 0x360: case 0x361: case 0x362: case 0x363: flags(0,DF_ALL); break; /* POPCNT, PTEST, PCMPESTRI... */
			case 0x9E: flags(0,DF_CF | DF_REST); break;
			case 0x9F: flags(DF_CF | DF_REST,0); break;
			case 0x1AE: /* LDMXCSR and FXRSTOR change the mode */
				if (i.mod != 3 && (n == 1u || n == 2u)) i.end = true;
				flags(0,0); break;
			case 0x9B: flags(0,0); break;
			case 0xD8: case 0xD9: case 0xDC: case 0xDD: case 0xDE: case 0xDA: case 0xDB: case 0xDF:
				if (i.mod == 3 && (op == 0xDA || op == 0xDB) && n < 4u) { /* FCMOVcc */
					static const uint8_t reads[4] = { DF_CF,DF_REST,DF_CF | DF_REST,DF_REST };
					flags(reads[n],0);
				}
				else if (i.mod == 3 && (op == 0xDB || op == 0xDF) && (n == 5u || n == 6u)) flags(0,DF_ALL); /* FCOMI */
				else flags(0,0);
				/* FLDENV, FRSTOR, FNSAVE and FNINIT can change the mode */
				if (i.mod != 3 && ((op == 0xD9 && n == 4u) || (op == 0xDD && (n == 4u || n == 6u)))) i.end = true;
				if (op == 0xDB && i.modrm == 0xE3) i.end = true;
				break;
			case 0x1C7: break;
			case 0x10D: if (i.mod == 3) i.end = true; flags(0,0); break;
			default:
				if ((op >= 0x50 && op <= 0x61) || (op >= 0x90 && op <= 0x97) || (op >= 0xB0 && op <= 0xBF)) flags(0,0);
				else if (op >= 0x140 && op < 0x150) flags(ConditionReads(op & 15u),0);
				else if (op >= 0x190 && op < 0x1A0) flags(ConditionReads(op & 15u),0);
				else if (op >= 0x100 && !(op >= 0x180 && op < 0x190) && !(op >= 0x1A3 && op < 0x1C0)) flags(0,0); /* SSE, NOP, BSWAP */
				break;
		}
		if (i.rep && ((op >= 0xA4 && op <= 0xA7) || (op >= 0xAA && op <= 0xAF))) i.end = true;
		if (IsJump(op) && i.os == 2) i.end = true; /* a 16-bit RIP */
	}
	static bool IsJump(const unsigned int op) {
		return op == 0xC2 || op == 0xC3 || op == 0xE8 || op == 0xE9 || op == 0xEB || op == 0xFF || IsConditional(op);
	}
	static bool IsConditional(const unsigned int op) { return (op >= 0x70 && op < 0x80) || (op >= 0x180 && op < 0x190); }
	static uint64_t Target(const DynInsn &i) { return i.Cut(i.Next() + i.imm); }
	/* the block goes on after this one */
	static bool GoesOn(const DynInsn &i) {
		if (i.end) return false;
		if (IsConditional(i.op)) return Target(i) > i.ip; /* a loop: most of the time it is not left */
		return !(i.op == 0xC2 || i.op == 0xC3 || i.op == 0xE8 || i.op == 0xE9 || i.op == 0xEB || (i.op == 0xFF && ((i.reg & 7u) == 2u || (i.reg & 7u) == 4u)));
	}

	/* the instructions of a block, up to the end of the page */
	bool Decode(const uint64_t rip,const uint8_t *host,unsigned int offset) {
		count = 0;
		while (count < DYN_MAX_INSNS && offset < 0x1000u) {
			DynInsn &i = insns[count];
			if (!DecodeOne(i,host + offset,0x1000u - offset,(rip & ~(uint64_t)0xFFFu) + offset)) break;
			count++;
			if (!(mode & DYN_X87) && ((i.op >= 0xD8 && i.op <= 0xDF) || i.op == 0x9B)) i.reads = DF_ALL; /* for the handler of an #MF */
			if (i.op == 0xD9 && i.mod != 3 && (i.reg & 7u) == 5u && !(mode & DYN_X87)) i.end = true; /* FLDCW */
			if (i.end) break;
			offset += i.len;
			if (!GoesOn(i)) break;
		}
		if (count == 0) return false;
		uint8_t live = DF_ALL;
		for (unsigned int k=count;k-- != 0;) {
			insns[k].need = live & insns[k].changes;
			live = (uint8_t)((live & ~insns[k].sets) | insns[k].reads);
		}
		return true;
	}

	/**************************************************************** registers of the guest */

	static const void *Var(const unsigned int g) { return &cpu_long.reg[g]; }
	/* the register of the host with it, if it is not in one it is loaded into 'temp' */
	int Get(const unsigned int g,const int temp) {
		if (home[g] >= 0) return home[g];
		Load(temp,Var(g));
		return temp;
	}
	void Put(const unsigned int g,const int from) { /* 64 bits */
		if (home[g] >= 0) Move(home[g],from);
		else Store(Var(g),from);
	}
	void Put32(const unsigned int g,const int from) { /* the upper half is 0 then */
		const int to = home[g] >= 0 ? home[g] : from;
		RR(0,false,0x8B,to,from);
		if (home[g] < 0) Store(Var(g),from);
	}
	/* a byte register: AH, CH, DH and BH without REX */
	bool IsHigh(const unsigned int g) const { return !in->rex && g >= 4u && g < 8u; }
	int GetByte(const unsigned int g,const int temp) {
		if (!IsHigh(g)) return Get(g,temp);
		Move(temp,Get(g - 4u,temp));
		GroupImm8(true,0xC1,5,temp,8); /* SHR */
		host_flags = 0;
		return temp;
	}
	/* after something changed the low byte of what GetByte() returned */
	void PutByte(const unsigned int g,const int from) {
		if (!IsHigh(g)) { if (home[g] < 0) Store(Var(g),from); return; }
		const int to = home[g - 4u]; /* RAX to RBX are all in registers */
		GroupImm8(true,0xC1,1,to,8); /* ROR */
		RR(0,false,0x8A,to,from,true);
		GroupImm8(true,0xC1,0,to,8);
		host_flags = 0;
	}
	int GetSized(const unsigned int size,const unsigned int g,const int temp) { return size == 1u ? GetByte(g,temp) : Get(g,temp); }
	void PutSized(const unsigned int size,const unsigned int g,const int from) {
		if (size == 1u) PutByte(g,from);
		else if (home[g] < 0) Store(Var(g),from);
	}

	/**************************************************************** flags */

	/* those that the instruction just set in the host */
	void SaveFlags() {
		const uint8_t need = in->need;
		if (need & (DF_CF | DF_REST)) {
			B(0x9F);					/* LAHF */
			RV(0,false,0x88,4,&cpu_long.rflags);		/* AH */
		}
		if (need & DF_OF) RV(0,false,0x0F90,0,&dyn.of);	/* SETO */
		host_flags = DF_ALL;
		host_flags_from = (int)number;
	}
	/* only CF and OF are new: after a rotation */
	void SaveCarryOverflow(const bool overflow) {
		host_flags = 0;
		if (overflow && (in->need & DF_OF)) RV(0,false,0x0F90,0,&dyn.of);
		if (!(in->need & DF_CF)) return;
		RR(0,false,0x0F92,0,HAX);				/* SETC AL */
		ByteVarImm(4,&cpu_long.rflags,0xFE);
		RV(0,false,0x08,HAX,&cpu_long.rflags);
	}
	void LoadCarry() { RV(0,false,0x0FBA,4,&cpu_long.rflags); B(0); }	/* BT */
	void LoadFlags() {
		RV(0,false,0x8A,HAX,&dyn.of);
		B(0x04); B(0x7F);					/* ADD AL,7F: OF if it was 1 */
		RV(0,false,0x8A,4,&cpu_long.rflags);
		B(0x9E);						/* SAHF */
	}
	/* the condition of the host that is true if this one of the guest is. RAX changes */
	unsigned int HostCondition(const unsigned int cc) {
		const uint8_t reads = ConditionReads(cc);
		if ((host_flags & reads) == reads) {
			for (Slow &s : slow) if (s.number == host_flags_from) s.flags = true;
			return cc;
		}
		host_flags = 0;
		static const uint8_t bits[8] = { 0,FLAG_CF,FLAG_ZF,FLAG_CF|FLAG_ZF,FLAG_SF,FLAG_PF,0,0 };
		if (bits[cc >> 1u]) { TestByteVar(&cpu_long.rflags,bits[cc >> 1u]); return (cc & 1u) ? CC_E : CC_NE; }
		if (cc < 2u) { TestByteVar(&dyn.of,1); return cc ? CC_E : CC_NE; }
		LoadFlags();
		return cc;
	}

	/**************************************************************** memory */

	/* the address without the segment. R14 and R15 change */
	void Address(const int to) {
		const bool wide = in->as == 8;
		if (in->relative) {
			const uint64_t a = in->Next() + (uint64_t)(int64_t)in->disp;
			Constant(to,wide ? a : (uint32_t)a);
			return;
		}
		if (in->base < 0 && in->index < 0) {
			const uint64_t a = (uint64_t)(int64_t)in->disp;
			Constant(to,wide ? a : (uint32_t)a);
			return;
		}
		const int base = in->base >= 0 ? Get((unsigned int)in->base,H14) : -1;
		const int index = in->index >= 0 ? Get((unsigned int)in->index,H15) : -1;
		if (index < 0 && in->disp == 0) RR(0,wide,0x8B,to,base);
		else RM(0,wide,0x8D,to,base,index,in->scale,in->disp);
	}
	void AddJcc(Slow &s,const unsigned int cc) { s.from[s.froms++] = Jcc(cc); }
	/* the host address of the linear address in RAX, to RAX */
	void Host(const unsigned int size,const uint8_t kind,const bool aligned=false) {
		Slow s;
		memset(&s,0,sizeof(s));
		s.in = in; s.number = (int)number; s.kind = kind; s.size = (uint8_t)size; s.mxcsr = guest_mxcsr; s.x87 = x87;
		if (aligned) { /* the interpreter raises the exception. It only gets there with an address that is not aligned */
			Slow a = s;
			a.kind = DYN_INTERPRET;
			B(0xA8); B(0x0F);				/* TEST AL,0F */
			AddJcc(a,CC_NE);
			slow.push_back(a);
		}
		const TLBFast *fast = tlb.fast[(mode & DYN_USER) ? 1 : 0][kind];
		Lea(H14,HAX,(int32_t)size - 1);
		RR(0,false,0x8B,H15,HAX);
		GroupImm8(true,0xC1,5,H14,12);
		GroupImm8(false,0xC1,5,H15,8);
		RR(0,false,0x81,4,H15); D((TLB_ENTRIES - 1u) << 4u);
		RV(0,true,0x0B,H14,&tlb.gen);
		RM(0,true,0x3B,H14,HBP,H15,0,(int32_t)Distance(&fast->tag));
		AddJcc(s,CC_NE);
		RM(0,true,0x03,HAX,HBP,H15,0,(int32_t)Distance(&fast->add));
		s.resume = pos;
		slow.push_back(s);
		host_flags = 0;
	}
	void Memory(const unsigned int size,const uint8_t kind,const bool aligned=false) {
		Address(HAX);
		if (in->seg != NO_SEG && !(in->seg == cs && kind == DYN_READ)) {
			if (c32) { /* the interpreter knows what is wrong beyond the limit, or with a write to CS (last is -1) */
				Load(H14,&m.last[in->seg]);
				if (size > 1u) GroupImm8(true,0x83,5,H14,size - 1u);
				RR(0,true,0x3B,HAX,H14);
				InterpretIf(CC_G);
			}
			RV(0,!c32,0x03,HAX,&m.base[in->seg]);
		}
		Host(size,kind,aligned);
	}
	/* below or at the top of the stack */
	void Stack(const int32_t offset,const uint8_t kind) {
		if (offset) RM(0,!c32,0x8D,HAX,home[RSP],-1,0,offset); else RR(0,!c32,0x8B,HAX,home[RSP]);
		Host(Word(),kind);
	}
	unsigned int Word() const { return c32 ? 4u : 8u; }	/* what PUSH, CALL and so on store */
	void AddRSP(const int32_t n) { RM(0,!c32,0x8D,home[RSP],home[RSP],-1,0,n); }
	void StackPush() { Stack(-(int32_t)Word(),DYN_WRITE); }
	void PushDone() { AddRSP(-(int32_t)Word()); }

	/* the interpreter has to do it in this case. leave: and the block ends there */
	void InterpretIf(const unsigned int cc,const bool leave=false) {
		Slow s;
		memset(&s,0,sizeof(s));
		s.in = in; s.number = (int)number; s.kind = DYN_INTERPRET; s.mxcsr = guest_mxcsr; s.x87 = x87;
		s.finished = leave;
		AddJcc(s,cc);
		slow.push_back(s);
	}

	/**************************************************************** leaving */

	void CallSlow(const DynInsn &i,const unsigned int index,const uint8_t kind,const uint8_t size,const uint8_t *resume,const uint8_t *after) {
		uint8_t *p;
		B(0xE8); D(0);
		p = pos - 4;
		host_writed(p,(uint32_t)(dc.slow - DynExec(pos)));
		DynCall c;
		c.rip = i.ip;
		c.resume = resume ? (int32_t)(resume - pos) : 0;
		c.after = after ? (int32_t)(after - pos) : 0;
		c.left = (int32_t)(count - index - 1u);
		c.kind = kind;
		c.size = size;
		memcpy(pos,&c,sizeof(c));
		pos += sizeof(c);
	}
	void JmpCommon(const uint8_t *to) { uint8_t *p = Jmp(); host_writed(p,(uint32_t)(to - DynExec(pos))); }
	void JccCommon(const unsigned int cc,const uint8_t *to) { uint8_t *p = Jcc(cc); host_writed(p,(uint32_t)(to - DynExec(pos))); }

	struct Link { uint8_t *at; uint64_t target; bool variant; };
	std::vector<Link>	links;
	/* to a known RIP */
	void Go(const uint64_t target) {
		if (((target ^ insns[0].ip) >> 12u) == 0) {
			const Link l = { Jmp(),target,false };
			links.push_back(l);
			return;
		}
		const auto &j = dyn_jump[DynJumpIndex(target)];
		Constant(HAX,target);
		RV(0,true,0x3B,HAX,&j.rip);
		uint8_t *miss = Jcc(CC_NE);
		Load32(H14,&j.gen);
		RV(0,false,0x3B,H14,&dyn.gen);
		uint8_t *miss2 = Jcc(CC_NE);
		Load32(H14,&j.code);
		RV(0,true,0x03,H14,&dyn.code);
		JmpReg(H14);
		Here(miss); Here(miss2);
		Store(&cpu_long.rip,HAX);
		JmpCommon(dc.exit);
	}
	/* the jump to the RIP in RAX. The address of the code in R14, or somewhere else if there is none */
	void FindRAX(uint8_t *&miss,uint8_t *&miss2) {
		Move(H14,HAX);
		GroupImm8(true,0xC1,5,H14,9);
		RR(0,false,0x33,H14,HAX);
		RR(0,false,0x81,4,H14); D(DYN_JUMPS - 1u);
		GroupImm8(false,0xC1,4,H14,4);
		RM(0,true,0x3B,HAX,HBP,H14,0,(int32_t)Distance(&dyn_jump[0].rip));
		miss = Jcc(CC_NE);
		RM(0,false,0x8B,H15,HBP,H14,0,(int32_t)Distance(&dyn_jump[0].gen));
		RV(0,false,0x3B,H15,&dyn.gen);
		miss2 = Jcc(CC_NE);
		RM(0,false,0x8B,H14,HBP,H14,0,(int32_t)Distance(&dyn_jump[0].code));
		RV(0,true,0x03,H14,&dyn.code);
	}
	/* as before, the interpreter runs the instruction if there is no code */
	void FindOrInterpret() {
		uint8_t *a,*b;
		FindRAX(a,b);
		Slow s;
		memset(&s,0,sizeof(s));
		s.in = in; s.number = (int)number; s.kind = DYN_END; s.finished = true; s.x87 = s.x87_after = x87;
		s.from[0] = a; s.from[1] = b; s.froms = 2;
		slow.push_back(s);
	}

	void GuestMXCSR(const bool on) {
		if (on == guest_mxcsr) return;
		if (!on) RV(0,false,0x0FAE,3,&fpu.mxcsr);		/* STMXCSR */
		RV(0,false,0x0FAE,2,on ? (const void*)&fpu.mxcsr : (const void*)&dyn.host_mxcsr);
		guest_mxcsr = on;
	}

	/**************************************************************** instructions */

	/* the prefix, W and the size for an operand size */
	static uint8_t P(const unsigned int size) { return size == 2u ? 0x66 : 0; }

	bool Alu() {
		const unsigned int op = in->op;
		unsigned int alu,size;
		bool immediate = false,to_reg = false,acc = false;
		if (op >= 0x80) { alu = in->reg & 7u; size = (op & 1u) ? in->os : 1u; immediate = true; }
		else {
			alu = op >> 3u; size = (op & 1u) ? in->os : 1u;
			to_reg = (op & 7u) == 2u || (op & 7u) == 3u;
			acc = immediate = (op & 7u) >= 4u;
		}
		const bool bytes = size == 1u,w = size == 8u,write = alu != ALU_CMP,carry = alu == ALU_ADC || alu == ALU_SBB;
		const bool memory = in->mod != 3;
		if (memory) Memory(size,(!to_reg && write) ? DYN_WRITE : DYN_READ);
		if (immediate) {
			const unsigned int g = acc ? (unsigned int)RAX : in->rm;
			const bool imm8 = bytes || in->imm == Sext<uint8_t>((uint8_t)in->imm);
			const unsigned int code = bytes ? 0x80u : imm8 ? 0x83u : 0x81u;
			int d = 0;
			if (!memory) d = acc ? (int)home[RAX] : GetSized(size,g,H15);
			if (carry) LoadCarry();
			if (memory) RM(P(size),w,code,(int)alu,HAX,-1,0,0);
			else RR(P(size),w,code,(int)alu,d,bytes);
			if (imm8) B((uint8_t)in->imm);
			else if (size == 2u) { host_writew(pos,(uint16_t)in->imm); pos += 2; }
			else D((uint32_t)in->imm);
			SaveFlags();
			if (!memory && write && !acc) PutSized(size,g,d);
			return true;
		}
		const int r = GetSized(size,in->reg,H14);
		const unsigned int code = alu * 8u + (bytes ? 0u : 1u);
		if (memory) {
			if (carry) LoadCarry();
			RM(P(size),w,to_reg ? code + 2u : code,r,HAX,-1,0,0,bytes);
			SaveFlags();
			if (to_reg && write) PutSized(size,in->reg,r);
			return true;
		}
		const int e = GetSized(size,in->rm,H15);
		if (carry) LoadCarry();
		RR(P(size),w,to_reg ? code + 2u : code,r,e,bytes);
		SaveFlags();
		if (write) PutSized(size,to_reg ? in->reg : in->rm,to_reg ? r : e);
		return true;
	}
	bool Test(const unsigned int size) { /* 84, 85 */
		const bool bytes = size == 1u;
		if (in->mod != 3) Memory(size,DYN_READ);
		const int r = GetSized(size,in->reg,H14);
		if (in->mod != 3) RM(P(size),size == 8u,bytes ? 0x84 : 0x85,r,HAX,-1,0,0,bytes);
		else RR(P(size),size == 8u,bytes ? 0x84 : 0x85,r,GetSized(size,in->rm,H15),bytes);
		SaveFlags();
		return true;
	}
	void Immediate(const unsigned int size) {
		if (size == 1u) B((uint8_t)in->imm);
		else if (size == 2u) { host_writew(pos,(uint16_t)in->imm); pos += 2; }
		else D((uint32_t)in->imm);
	}
	bool TestImmediate(const unsigned int size,const bool acc) {
		if (!acc && in->mod != 3) { Memory(size,DYN_READ); RM(P(size),size == 8u,size == 1u ? 0xF6 : 0xF7,0,HAX,-1,0,0); }
		else {
			const int e = acc ? (int)home[RAX] : GetSized(size,in->rm,H15);
			RR(P(size),size == 8u,size == 1u ? 0xF6 : 0xF7,0,e,size == 1u);
		}
		Immediate(size);
		SaveFlags();
		return true;
	}
	/* NOT, NEG, INC, DEC: op with /n */
	bool Unary(const unsigned int op,const unsigned int n,const unsigned int size,const bool flags,const bool carry) {
		int e = 0;
		if (in->mod != 3) Memory(size,DYN_WRITE);
		else e = GetSized(size,in->rm,H15);
		if (carry && (in->need & DF_CF)) LoadCarry(); /* it stays, but LAHF stores it */
		if (in->mod != 3) RM(P(size),size == 8u,op,(int)n,HAX,-1,0,0);
		else RR(P(size),size == 8u,op,(int)n,e,size == 1u);
		if (flags) SaveFlags();
		if (carry && !(in->need & DF_CF)) host_flags &= (uint8_t)~DF_CF;
		if (in->mod == 3) PutSized(size,in->rm,e);
		return true;
	}
	bool Shift() {
		const unsigned int op = in->op,n = in->reg & 7u,size = (op & 1u) ? in->os : 1u,mask = size == 8u ? 63u : 31u;
		const bool by_cl = op == 0xD2 || op == 0xD3;
		const unsigned int k = by_cl ? 0u : (op >= 0xD0 ? 1u : (unsigned int)in->imm & mask);
		if (n == 2u || n == 3u || (!by_cl && k == 0)) return false;
		int e = 0;
		if (in->mod != 3) Memory(size,DYN_WRITE);
		else e = GetSized(size,in->rm,H15);
		uint8_t *none = NULL;
		if (by_cl) { /* by 0: the flags stay */
			RR(0,false,0xF6,0,HCX); B(mask);
			none = Jcc(CC_E);
		}
		const unsigned int code = (size == 1u ? 0xC0u : 0xC1u) + (by_cl ? 0x12u : 0u);
		if (in->mod != 3) RM(P(size),size == 8u,code,(int)n,HAX,-1,0,0);
		else RR(P(size),size == 8u,code,(int)n,e,size == 1u);
		if (!by_cl) B(k);
		if (n < 4u) SaveCarryOverflow(true);
		else SaveFlags();
		if (in->mod == 3) PutSized(size,in->rm,e);
		if (by_cl) {
			if (in->mod == 3 && size == 4u) { /* it still is a 32-bit operation */
				uint8_t *done = Jmp();
				Here(none);
				Put32(in->rm,e);
				Here(done);
			}
			else Here(none);
			host_flags = 0;
		}
		return true;
	}
	bool ShiftDouble_() {
		const bool by_cl = (in->op & 1u) != 0;
		const unsigned int k = (unsigned int)in->imm & (in->os == 8 ? 63u : 31u);
		if (in->os == 2 || (!by_cl && k == 0)) return false;
		if (by_cl && in->mod == 3 && in->os == 4) return false;
		int e = 0;
		if (in->mod != 3) Memory(in->os,DYN_WRITE);
		const int r = Get(in->reg,H14);
		if (in->mod == 3) e = Get(in->rm,H15);
		uint8_t *none = NULL;
		if (by_cl) {
			RR(0,false,0xF6,0,HCX); B(in->os == 8 ? 63u : 31u);
			none = Jcc(CC_E);
		}
		const unsigned int code = 0x0F00u | (in->op & 0xFFu);
		if (in->mod != 3) RM(0,in->os == 8,code,r,HAX,-1,0,0);
		else RR(0,in->os == 8,code,r,e);
		if (!by_cl) B(k);
		SaveFlags();
		if (in->mod == 3) PutSized(in->os,in->rm,e);
		if (by_cl) { Here(none); host_flags = 0; }
		return true;
	}
	bool Multiply2() { /* 0FAF, 69, 6B */
		const unsigned int size = in->os,op = in->op;
		int e = HAX;
		if (in->mod != 3) Memory(size,DYN_READ);
		else e = Get(in->rm,H15);
		const bool imm = op != 0x1AF;
		const int r = (imm && size != 2u) ? (home[in->reg] >= 0 ? (int)home[in->reg] : (int)H14) : Get(in->reg,H14);
		const unsigned int code = imm ? op : 0x0FAFu;
		if (in->mod != 3) RM(P(size),size == 8u,code,r,HAX,-1,0,0);
		else RR(P(size),size == 8u,code,r,e);
		if (imm) Immediate(op == 0x6B ? 1u : size);
		SaveFlags();
		if (home[in->reg] < 0) Store(Var(in->reg),r);
		return true;
	}
	/* the operand of MUL and DIV to R15 */
	void OperandR15(const unsigned int size) {
		if (in->mod != 3) {
			Memory(size,DYN_READ);
			if (size == 1u) RM(0,false,0x0FB6,H15,HAX,-1,0,0);
			else RM(P(size),size == 8u,0x8B,H15,HAX,-1,0,0);
		}
		else Move(H15,GetSized(size,in->rm,H15));
	}
	bool Multiply(const unsigned int n,const unsigned int size) {
		OperandR15(size);
		Move(HAX,home[RAX]);
		RR(P(size),size == 8u,size == 1u ? 0xF6 : 0xF7,(int)n,H15,size == 1u);
		Move(home[RAX],HAX);
		SaveFlags();
		return true;
	}
	bool Divide(const unsigned int n,const unsigned int size) {
		if (size < 4u) return false;
		const bool w = size == 8u;
		OperandR15(size);
		if (n == 6u) RR(0,w,0x3B,HDX,H15);			/* an overflow */
		if (n == 6u) InterpretIf(CC_AE);
		else { /* only what has a dividend that fits in one register, and not by 0 or -1 */
			Move(HAX,home[RAX]);
			GroupImm8(w,0xC1,7,HAX,w ? 63 : 31);
			RR(0,w,0x3B,HAX,HDX);
			InterpretIf(CC_NE);
			RM(0,w,0x8D,HAX,H15,-1,0,1);
			RR(0,w,0x83,7,HAX); B(1);
			InterpretIf(CC_BE);
		}
		Move(HAX,home[RAX]);
		RR(0,w,0xF7,(int)n,H15);
		Move(home[RAX],HAX);
		host_flags = 0;
		return true;
	}

	bool MoveOp() { /* 88 to 8B */
		const unsigned int size = (in->op & 1u) ? in->os : 1u;
		const bool bytes = size == 1u,to_reg = (in->op & 2u) != 0;
		if (in->mod != 3) {
			Memory(size,to_reg ? DYN_READ : DYN_WRITE);
			if (!to_reg) { RM(P(size),size == 8u,bytes ? 0x88 : 0x89,GetSized(size,in->reg,H14),HAX,-1,0,0,bytes); return true; }
			if (size >= 4u) { /* the old value does not count */
				const int r = home[in->reg] >= 0 ? (int)home[in->reg] : (int)H14;
				RM(0,size == 8u,0x8B,r,HAX,-1,0,0);
				PutSized(size,in->reg,r);
				return true;
			}
			if (bytes && IsHigh(in->reg)) { RM(0,false,0x8A,H14,HAX,-1,0,0); PutByte(in->reg,H14); return true; }
			const int r = Get(in->reg,H14);
			RM(P(size),false,bytes ? 0x8A : 0x8B,r,HAX,-1,0,0,bytes);
			PutSized(size,in->reg,r);
			return true;
		}
		const unsigned int to = to_reg ? in->reg : in->rm,from = to_reg ? in->rm : in->reg;
		if (size == 8u) {
			if (home[to] >= 0) { if (home[from] >= 0) Move(home[to],home[from]); else Load(home[to],Var(from)); }
			else Store(Var(to),Get(from,H14));
			return true;
		}
		const int s = GetSized(size,from,H14);
		if (size == 4u) { Put32To(to,s); return true; }
		if (bytes && IsHigh(to)) { Move(H15,s); PutByte(to,H15); return true; }
		const int d = Get(to,H15);
		RR(P(size),false,bytes ? 0x8A : 0x8B,d,s,bytes);
		PutSized(size,to,d);
		return true;
	}
	/* 32 bits, the source stays as it is */
	void Put32To(const unsigned int g,const int from) {
		const int d = home[g] >= 0 ? (int)home[g] : (int)H15;
		RR(0,false,0x8B,d,from);
		if (home[g] < 0) Store(Var(g),d);
	}
	bool MoveImmediate() { /* C6, C7 */
		if (in->reg & 7u) return false;
		const unsigned int size = (in->op & 1u) ? in->os : 1u;
		if (in->mod != 3) {
			Memory(size,DYN_WRITE);
			RM(P(size),size == 8u,size == 1u ? 0xC6 : 0xC7,0,HAX,-1,0,0);
			Immediate(size);
			return true;
		}
		return RegisterImmediate(in->rm,size,in->imm);
	}
	bool RegisterImmediate(const unsigned int g,const unsigned int size,const uint64_t v) {
		if (size >= 4u) {
			const int d = home[g] >= 0 ? (int)home[g] : (int)H15;
			Constant(d,size == 4u ? (uint32_t)v : v);
			if (home[g] < 0) Store(Var(g),d);
			return true;
		}
		if (size == 1u && IsHigh(g)) { Constant(H15,(uint8_t)v); PutByte(g,H15); return true; }
		const int d = Get(g,H15);
		RR(P(size),false,size == 1u ? 0xC6 : 0xC7,0,d,size == 1u);
		if (size == 1u) B((uint8_t)v);
		else { host_writew(pos,(uint16_t)v); pos += 2; }
		PutSized(size,g,d);
		return true;
	}
	/* MOVZX, MOVSX, MOVSXD: op reg,(a smaller operand) */
	bool Extend(const unsigned int op,const unsigned int size) {
		const bool w = in->os == 8;
		const int d = in->os == 2 ? Get(in->reg,H14) : home[in->reg] >= 0 ? (int)home[in->reg] : (int)H14;
		if (in->mod != 3) {
			Memory(size,DYN_READ);
			if (in->os == 2) Get(in->reg,H14); /* Memory() used R14 */
			RM(P(in->os),w,op,d,HAX,-1,0,0);
		}
		else RR(P(in->os),w,op,d,GetSized(size,in->rm,H15),size == 1u);
		if (home[in->reg] < 0) Store(Var(in->reg),d);
		return true;
	}
	bool LoadAddress() {
		if (in->mod == 3) return false;
		if (in->os == 2) {
			Address(HAX);
			const int d = Get(in->reg,H14);
			RR(0x66,false,0x8B,d,HAX);
			PutSized(2,in->reg,d);
			return true;
		}
		const int d = home[in->reg] >= 0 ? (int)home[in->reg] : (int)HAX;
		Address(d);
		if (in->os == 4 && in->as == 8) RR(0,false,0x8B,d,d);
		if (home[in->reg] < 0) Store(Var(in->reg),d);
		return true;
	}
	bool Exchange() { /* 86, 87 */
		const unsigned int size = (in->op & 1u) ? in->os : 1u;
		const bool bytes = size == 1u;
		if (in->mod == 3) {
			if (size < 4u) return false;
			const int a = Get(in->reg,H14),b = Get(in->rm,H15);
			RR(0,size == 8u,0x8B,HAX,a);
			Put32or64(in->reg,b,size);
			Put32or64(in->rm,HAX,size);
			return true;
		}
		Memory(size,DYN_WRITE);
		const int r = GetSized(size,in->reg,H14);
		RM(P(size),size == 8u,bytes ? 0x8A : 0x8B,H15,HAX,-1,0,0,bytes);
		RM(P(size),size == 8u,bytes ? 0x88 : 0x89,r,HAX,-1,0,0,bytes);
		if (bytes && IsHigh(in->reg)) { PutByte(in->reg,H15); return true; }
		RR(P(size),size == 8u,bytes ? 0x8A : 0x8B,r,H15,bytes);
		PutSized(size,in->reg,r);
		return true;
	}
	void Put32or64(const unsigned int g,const int from,const unsigned int size) {
		if (size == 8u) { if (home[g] >= 0) Move(home[g],from); else Store(Var(g),from); return; }
		if (home[g] >= 0) RR(0,false,0x8B,home[g],from);
		else { RR(0,false,0x8B,from,from); Store(Var(g),from); }
	}
	bool ExchangeAcc() { /* 90 to 97 */
		const unsigned int g = (in->op & 7u) | ((in->rex & 1u) << 3u);
		if (g == RAX) return true; /* NOP */
		if (in->os == 2) return false;
		const bool w = in->os == 8;
		RR(0,w,0x8B,HAX,home[RAX]);
		RR(0,w,0x8B,home[RAX],Get(g,H14));
		Put(g,HAX);
		return true;
	}
	bool SignExtendAcc() { /* 98, 99 */
		const int a = home[RAX];
		if (in->op == 0x98) {
			if (in->os == 8) RR(0,true,0x63,a,a);
			else if (in->os == 4) RR(0,false,0x0FBF,a,a);
			else RR(0x66,false,0x0FBE,a,a,true);
			return true;
		}
		Move(HAX,a);
		if (in->os == 2) B(0x66);
		if (in->os == 8) B(0x48);
		B(0x99);
		return true;
	}
	bool PushRegister(const unsigned int g) {
		if (in->os == 2) return false;
		StackPush();
		RM(0,!c32,0x89,Get(g,H14),HAX,-1,0,0);
		PushDone();
		return true;
	}
	bool PushImmediate() {
		if (in->os == 2) return false;
		StackPush();
		RM(0,!c32,0xC7,0,HAX,-1,0,0);
		D((uint32_t)in->imm);
		PushDone();
		return true;
	}
	bool PushMemory() {
		if (in->os == 2) return false;
		if (in->mod == 3) return PushRegister(in->rm);
		Memory(Word(),DYN_READ);
		RM(0,!c32,0x8B,HAX,HAX,-1,0,0);
		Store(&dyn.temp,HAX);
		StackPush();
		Load(H14,&dyn.temp);
		RM(0,!c32,0x89,H14,HAX,-1,0,0);
		PushDone();
		return true;
	}
	bool PopRegister() {
		if (in->os == 2) return false;
		const unsigned int g = (in->op & 7u) | ((in->rex & 1u) << 3u);
		Stack(0,DYN_READ);
		if (g == RSP) { RM(0,!c32,0x8B,home[RSP],HAX,-1,0,0); return true; }
		const int d = home[g] >= 0 ? (int)home[g] : (int)H14;
		RM(0,!c32,0x8B,d,HAX,-1,0,0);
		if (home[g] < 0) Store(Var(g),d);
		AddRSP((int32_t)Word());
		return true;
	}
	bool Leave() {
		if (in->os == 2) return false;
		RR(0,!c32,0x8B,HAX,home[RBP]);
		Host(Word(),DYN_READ);
		RM(0,!c32,0x8D,home[RSP],home[RBP],-1,0,(int32_t)Word());
		RM(0,!c32,0x8B,home[RBP],HAX,-1,0,0);
		return true;
	}
	bool Pushf_() {
		if (in->os == 2) return false;
		StackPush();
		Load32(H15,&cpu_long.rflags);
		RR(0,false,0x81,4,H15); D(~(uint32_t)(FLAG_OF | FLAG_RF | FLAG_VM));
		RV(0,false,0x0FB6,H14,&dyn.of);
		GroupImm8(false,0xC1,4,H14,11);
		RR(0,false,0x0B,H15,H14);
		RM(0,!c32,0x89,H15,HAX,-1,0,0);
		PushDone();
		return true;
	}
	bool ConditionalMove() {
		const unsigned int size = in->os;
		int e;
		if (in->mod != 3) {
			Memory(size,DYN_READ);
			RM(P(size),size == 8u,0x8B,H15,HAX,-1,0,0);
			e = H15;
		}
		else e = Get(in->rm,H15);
		const unsigned int cc = HostCondition(in->op & 15u);
		const int r = Get(in->reg,H14);
		RR(P(size),size == 8u,0x0F40u | cc,r,e);
		PutSized(size,in->reg,r);
		return true;
	}
	bool SetCondition() {
		if (in->mod != 3) {
			Memory(1,DYN_WRITE);
			Move(H14,HAX);
			const unsigned int cc = HostCondition(in->op & 15u);
			RM(0,false,0x0F90u | cc,0,H14,-1,0,0);
			return true;
		}
		const unsigned int cc = HostCondition(in->op & 15u);
		if (IsHigh(in->rm)) { RR(0,false,0x0F90u | cc,0,H15,true); PutByte(in->rm,H15); return true; }
		const int d = Get(in->rm,H15);
		RR(0,false,0x0F90u | cc,0,d,true);
		PutSized(1,in->rm,d);
		return true;
	}
	bool BitTest_(const bool immediate) {
		const unsigned int size = in->os,n = immediate ? in->reg & 7u : 4u + ((in->op >> 3u) & 3u);
		if (n < 4u || (!immediate && in->mod != 3)) return false; /* the bit can be far away */
		int e = 0,r = 0;
		if (in->mod != 3) Memory(size,n == 4u ? DYN_READ : DYN_WRITE);
		else e = Get(in->rm,H15);
		if (!immediate) r = Get(in->reg,H14);
		const unsigned int code = immediate ? 0x0FBAu : 0x0F83u + n * 8u;
		if (in->mod != 3) RM(P(size),size == 8u,code,immediate ? (int)n : r,HAX,-1,0,0);
		else RR(P(size),size == 8u,code,immediate ? (int)n : r,e);
		if (immediate) B((unsigned int)in->imm & (size * 8u - 1u));
		SaveCarryOverflow(false);
		if (in->mod == 3 && n != 4u) PutSized(size,in->rm,e);
		return true;
	}
	bool BitScan_() {
		if (in->os == 2) return false;
		const bool w = in->os == 8;
		const unsigned int code = 0x0F00u | (in->op & 0xFFu);
		if (in->mod != 3) { Memory(in->os,DYN_READ); RM(0,w,code,H15,HAX,-1,0,0); }
		else RR(0,w,code,H15,Get(in->rm,H15));
		const int r = Get(in->reg,H14);
		RR(0,true,0x0F45,r,H15);				/* CMOVNZ: the register stays if there is no bit */
		SaveFlags();
		if (home[in->reg] < 0) Store(Var(in->reg),r);
		return true;
	}
	bool ByteSwap() {
		if (in->os == 2) return false;
		const unsigned int g = (in->op & 7u) | ((in->rex & 1u) << 3u);
		const int r = Get(g,H14);
		Start(0,in->os == 8,0x0FC8u | (unsigned int)(r & 7),0,0,r,false);
		if (home[g] < 0) Store(Var(g),r);
		return true;
	}
	bool CompareExchange_(const unsigned int size) {
		if (in->mod == 3) return false;
		const bool bytes = size == 1u;
		if (bytes && IsHigh(in->reg)) return false;
		Memory(size,DYN_WRITE);
		Move(H14,HAX);
		Move(HAX,home[RAX]);
		const int r = Get(in->reg,H15);
		RM(P(size),size == 8u,bytes ? 0x0FB0 : 0x0FB1,r,H14,-1,0,0,bytes);
		RR(0,true,0x0F45,home[RAX],HAX);
		SaveFlags();
		return true;
	}
	bool ExchangeAdd_(const unsigned int size) {
		const bool bytes = size == 1u;
		if (in->mod == 3 || (bytes && IsHigh(in->reg))) return false;
		Memory(size,DYN_WRITE);
		const int r = Get(in->reg,H14);
		RM(P(size),size == 8u,bytes ? 0x0FC0 : 0x0FC1,r,HAX,-1,0,0,bytes);
		SaveFlags();
		if (home[in->reg] < 0) Store(Var(in->reg),r);
		return true;
	}

	/**************************************************************** jumps */

	bool Conditional() {
		GuestMXCSR(false);
		const unsigned int cc = HostCondition(in->op & 15u);
		Exit x;
		x.from = Jcc(cc);
		x.target = Target(*in);
		x.left = count - number - 1u;
		x.x87 = x87;
		x.variant = false;
		exits.push_back(x);
		return true;
	}
	bool Call() { /* E8 */
		StackPush();
		const uint64_t next = in->Next();
		if (c32 || next == Sext<uint32_t>((uint32_t)next)) { RM(0,!c32,0xC7,0,HAX,-1,0,0); D((uint32_t)next); }
		else { Constant(H14,next); RM(0,!c32,0x89,H14,HAX,-1,0,0); }
		PushDone();
		Go(Target(*in));
		return true;
	}
	bool Return() {
		Stack(0,DYN_READ);
		RM(0,!c32,0x8B,HAX,HAX,-1,0,0);
		FindOrInterpret();
		AddRSP((int32_t)Word() + (in->op == 0xC2 ? (int32_t)(uint16_t)in->imm : 0));
		JmpReg(H14);
		return true;
	}
	bool JumpIndirect(const bool call) { /* FF /2, /4 */
		if (in->mod != 3) { Memory(Word(),DYN_READ); RM(0,!c32,0x8B,HAX,HAX,-1,0,0); }
		else RR(0,!c32,0x8B,HAX,Get(in->rm,HAX));
		FindOrInterpret();
		if (call) {
			Store(&dyn.temp,H14);
			StackPush();
			Constant(H14,in->Next());
			RM(0,!c32,0x89,H14,HAX,-1,0,0);
			PushDone();
			Load(H14,&dyn.temp);
		}
		JmpReg(H14);
		return true;
	}

	/**************************************************************** x87 */

	void CallCommon(const uint8_t *to) { B(0xE8); D(0); host_writed(pos - 4,(uint32_t)(to - DynExec(pos))); }
	/* the host has the guest's control word, and no flags of exceptions of its own */
	void X87Begin(X87State &x) {
		if (x.ready) return;
		RV(0,false,0x80,7,&dyn.x87); B(0);
		uint8_t * const over = Jcc(CC_NE);
		CallCommon(dc.x87_begin);
		Here(over);
		x.ready = true;
		host_flags = 0;
	}
	/* before anything else runs. RAX stays */
	void X87Leave() {
		RV(0,false,0x80,7,&dyn.x87); B(0);
		uint8_t * const over = Jcc(CC_E);
		RV(0,false,0xD9,5,&dyn.host_cw);			/* FLDCW */
		RV(0,false,0xC6,0,&dyn.x87); B(0);
		Here(over);
	}
	/* the status word as the guest sees it. RAX and R14 change, R14 is the status word after it if there was something to do */
	void X87Status(X87State &x) {
		if (!x.Status()) return;
		if (x.host_c || x.exceptions) {
			B(0xDF); B(0xE0);				/* FNSTSW AX */
			B(0x25); D((x.exceptions ? 0x3Fu : 0u) | x.host_c);	/* AND EAX */
		}
		RV(0,false,0x0FB7,H14,&fpu.sw);
		RR(0,false,0x81,4,H14); D(0xFFFFu & ~(uint32_t)(x.host_c | (x.clear_c1 ? 0x200u : 0u) | (x.top_dirty ? 0x3800u : 0u)));
		if (x.host_c || x.exceptions) RR(0,false,0x0B,H14,HAX);
		if (x.top_dirty && x.top) { RR(0,false,0x81,1,H14); D((uint32_t)x.top << 11u); }
		RV(0x66,false,0x89,H14,&fpu.sw);
		x.host_c = 0; x.clear_c1 = x.exceptions = x.top_dirty = false;
		host_flags = 0;
	}
	/* the registers in the host go to memory */
	void X87Spill(X87State &x) {
		for (unsigned int k=0;k < x.count;k++) {
			if ((x.dirty >> x.held[k]) & 1u) RV(0,false,0xDB,7,&fpu.p_regs[x.held[k]]); /* FSTP */
			else { B(0xDD); B(0xD8); }
		}
		x.count = 0;
		x.dirty = 0;
	}
	void X87Flush(X87State &x) {
		if (!x.Pending()) return;
		X87Status(x);						/* first: the others change C1 */
		X87Spill(x);
		for (unsigned int r=0;r < 8u;r++) if ((x.valid_dirty >> r) & 1u) { RV(0,false,0xC6,0,&fpu.regvalid[r]); B((x.valid >> r) & 1u); }
		x.valid_dirty = 0;
		if (x.insn >= 0) {
			const DynInsn &i = insns[x.insn];
			RV(0,false,0xC7,0,&fpu_last.insn); D(FPU_LAST_VALID | FPU_LAST_BIG | ((i.op & 7u) << 8u) | i.modrm);
			RV(0,false,0xC7,0,&fpu_last.eip); D((uint32_t)i.ip);
			RV(0,false,0x0FB7,H14,&cpu_long.seg[cs].selector);
			RV(0,false,0x89,H14,&fpu_last.cs);
		}
		if (x.operand >= 0) { /* fpu_last.ea is already there */
			const DynInsn &i = insns[x.operand];
			const unsigned int seg = i.flat_seg != NO_SEG ? i.flat_seg : i.seg != NO_SEG ? i.seg : (i.base == RSP || i.base == RBP) ? (unsigned int)ss : (unsigned int)ds;
			RV(0,false,0x0FB7,H14,&cpu_long.seg[seg].selector);
			RV(0,false,0x89,H14,&fpu_last.ds);
			RV(0,false,0xC7,0,&fpu_last.ds_base); D(0);
		}
		x.insn = x.operand = -1;
		host_flags = 0;
	}
	/* after a call: what X87Flush() wrote, back to the host. RAX stays */
	void X87Resume(const X87State &x) {
		if (!x.ready) return;
		CallCommon(dc.x87_begin);
		for (unsigned int k=x.count;k-- != 0;) RV(0,false,0xDB,5,&fpu.p_regs[x.held[k]]); /* FLD */
		if (x.host_c) CallCommon(dc.x87_conditions);
	}
	/* The interpreter ran this one: what it did to the x87 is not known, unless it has nothing to do with it */
	void X87Interpreted() {
		const unsigned int op = in->op,n = in->reg & 7u;
		x87.ready = false;
		if (op >= 0xD8 && op <= 0xDF) {
			/* TOP is only a guess. A block starts at the next x87 instruction if that is wrong */
			static const int8_t alone[32] = { 0,0,0,0,0,0,0,0,-1,-1,-1,-1,-1,-1,-1,0,0,1,-1,1,-1,0,-1,1,0,1,0,-1,0,0,0,0 };
			if (op == 0xD9 && in->modrm >= 0xE0) x87.top = (uint8_t)((x87.top + alone[in->modrm & 31u]) & 7u);
			else if (op == 0xDF && in->mod != 3 && n == 4u) x87.top = (x87.top - 1u) & 7u;	/* FBLD */
			else if (op == 0xDF && in->mod != 3 && n == 6u) x87.top = (x87.top + 1u) & 7u;	/* FBSTP */
		}
		else if (op >= 0x100 && op != 0x1AE) { if (!in->p66 && !in->rep) x87.top = 0; }		/* MMX */
		else return;
		x87.known = x87.entry = false;
		x87.checked = 0;
	}

	/* for each instruction that uses the stack: TOP is known, there is room for two more in the host */
	void X87Start() {
		if (!x87.known) {
			RV(0,false,0x0FB6,HAX,(const uint8_t*)&fpu.sw + 1);
			B(0x24); B(0x38);				/* AND AL */
			B(0x3C); B((unsigned int)x87.top << 3u);	/* CMP AL */
			Exit x;
			x.from = Jcc(CC_NE);
			x.target = in->ip;
			x.left = count - number;
			x.x87 = x87;
			x.variant = true;
			exits.push_back(x);
			x87.known = true;
			if (x87.entry) x87.entry_top = (int8_t)x87.top;
			host_flags = 0;
		}
		X87Begin(x87);
		if (x87.host_c & ~0x200u) X87Status(x87);		/* the next one can change them. Most of them set C1 */
	}
	unsigned int ST(const unsigned int i) const { return (x87.top + i) & 7u; }
	/* the register has to be valid, or empty: else the interpreter does it. false: it is always so */
	bool X87Check(const unsigned int r,const bool valid) {
		const uint8_t bit = (uint8_t)(1u << r);
		if (x87.checked & bit) return ((x87.valid & bit) != 0) == valid;
		RV(0,false,0x80,7,&fpu.regvalid[r]); B(valid ? 1 : 0);
		InterpretIf(CC_NE,true);
		x87.checked |= bit;
		X87Valid(r,valid);
		x87.valid_dirty &= (uint8_t)~bit;
		host_flags = 0;
		return true;
	}
	void X87Valid(const unsigned int r,const bool valid) {
		const uint8_t bit = (uint8_t)(1u << r);
		if (valid) x87.valid |= bit; else x87.valid &= (uint8_t)~bit;
		x87.checked |= bit;
		x87.valid_dirty |= bit;
	}
	int X87Find(const unsigned int r) const {
		for (unsigned int k=0;k < x87.count;k++) if (x87.held[k] == r) return (int)k;
		return -1;
	}
	/* the host has a new ST(0) */
	void X87Hold(const unsigned int r,const bool dirty) {
		memmove(x87.held + 1,x87.held,x87.count);
		x87.held[0] = (uint8_t)r;
		x87.count++;
		if (dirty) x87.dirty |= (uint8_t)(1u << r);
	}
	/* the host's ST(0) is gone */
	void X87Drop() {
		x87.dirty &= (uint8_t)~(1u << x87.held[0]);
		x87.count--;
		memmove(x87.held,x87.held + 1,x87.count);
	}
	void X87Exchange(const int k) { /* FXCH */
		if (k == 0) return;
		B(0xD9); B(0xC8u + (unsigned int)k);
		std::swap(x87.held[0],x87.held[k]);
	}
	void X87Room() { if (x87.count >= 6u) X87Spill(x87); }
	/* ST(0) of the host is this register */
	void X87Top(const unsigned int r) {
		const int k = X87Find(r);
		if (k >= 0) { X87Exchange(k); return; }
		RV(0,false,0xDB,5,&fpu.p_regs[r]);			/* FLD */
		X87Hold(r,false);
	}
	/* ST(0) is the guest's, and the other one is in the host as well. Returns its number there */
	unsigned int X87Two(const unsigned int other) {
		X87Room();
		if (X87Find(other) < 0) X87Top(other);
		X87Top(x87.top);
		return (unsigned int)X87Find(other);
	}
	/* ST(0) and ST(1) are the guest's */
	void X87Pair() {
		const unsigned int a = ST(0),b = ST(1);
		X87Room();
		if (x87.count >= 2u && x87.held[0] == a && x87.held[1] == b) return;
		X87Top(b);
		const int k = X87Find(a);
		if (k > 1) X87Exchange(1);				/* B is ST(1) after the next one */
		X87Top(a);
	}
	void X87PushGuest() { x87.top = (x87.top - 1u) & 7u; x87.top_dirty = true; X87Valid(x87.top,true); }
	void X87PopGuest() { X87Valid(x87.top,false); x87.top = (x87.top + 1u) & 7u; x87.top_dirty = true; }
	void X87Pop() { X87Drop(); X87PopGuest(); }
	void X87C1(const bool host) { x87.host_c = host ? 0x200u : 0u; x87.clear_c1 = !host; }
	void X87Conditions(const unsigned int mask) { x87.host_c = (uint16_t)mask; x87.clear_c1 = false; x87.exceptions = true; }
	void X87Dirty(const unsigned int r) { x87.dirty |= (uint8_t)(1u << r); }

	/* the guest runs with all exceptions masked, so the host does the same with every value. Only empty and full stacks are left
	 * to the interpreter. A register that is popped does not go to memory, nothing reads an empty one */
	bool X87() {
		if (!(mode & DYN_X87)) return false;
		if (!(in->mod == 3 ? X87Registers() : X87Memory())) return false;
		if (FPU_UpdatesPointers(in->op & 7u,in->modrm)) {
			x87.insn = (int8_t)number;
			if (in->mod != 3) x87.operand = (int8_t)number;
		}
		return true;
	}
	void X87Operand(const unsigned int size,const uint8_t kind) {
		Memory(size,kind);
		if (!FPU_UpdatesPointers(in->op & 7u,in->modrm)) return;
		Address(H14);
		RV(0,false,0x89,H14,&fpu_last.ea);
	}
	bool X87Memory() {
		const unsigned int esc = in->op & 7u,n = in->reg & 7u;
		if (!(esc & 1u)) { /* arithmetic */
			X87Start();
			if (!X87Check(ST(0),true)) return false;
			X87Operand(esc == 4u ? 8u : esc == 6u ? 2u : 4u,DYN_READ);
			X87Room();
			X87Top(ST(0));
			RM(0,false,in->op,(int)n,HAX,-1,0,0);
			if (n == 2u || n == 3u) X87Conditions(0x4700);
			else { X87Conditions(0x200); X87Dirty(ST(0)); }
			if (n == 3u) X87Pop();
			return true;
		}
		if (esc == 1u && n == 5u) { /* FLDCW */
			X87Begin(x87);
			Memory(2,DYN_READ);
			RM(0,false,0x0FB7,H14,HAX,-1,0,0);
			RR(0,false,0x8B,HAX,H14);
			B(0x24); B(0x3F);				/* AND AL */
			B(0x3C); B(0x3F);				/* CMP AL */
			InterpretIf(CC_NE,true);			/* this mode ends */
			RR(0,false,0x81,4,H14); D(FPUControlWord::maskNon8087);
			GroupImm8(false,0x83,1,H14,FPUControlWord::reservedMask);
			RV(0x66,false,0x89,H14,&fpu.cw);
			RV(0,false,0xD9,5,&fpu.cw);
			host_flags = 0;
			return true;
		}
		if ((esc == 1u || esc == 5u) && n == 7u) { /* FNSTCW, FNSTSW */
			if (esc == 5u) { if (x87.Status()) X87Begin(x87); X87Status(x87); }
			Memory(2,DYN_WRITE);
			RV(0,false,0x0FB7,H14,esc == 5u ? (const void*)&fpu.sw : (const void*)&fpu.cw);
			RM(0x66,false,0x89,H14,HAX,-1,0,0);
			return true;
		}
		static const uint8_t sizes[4][8] = { { 4,0,4,4,0,0,0,0 },{ 4,0,4,4,0,10,0,10 },{ 8,0,8,8,0,0,0,0 },{ 2,0,2,2,0,8,0,8 } };
		unsigned int size = sizes[esc >> 1u][n];
		if (n == 1u && esc != 1u && CPU_HasFISTTP() && dc.sse4) size = esc == 3u ? 4u : esc == 5u ? 8u : 2u;	/* FISTTP */
		if (size == 0) return false;
		const bool load = n == 0 || n == 5u;
		X87Start();
		if (!X87Check(load ? ST(7) : ST(0),!load)) return false;
		X87Operand(size,load ? DYN_READ : DYN_WRITE);
		X87Room();
		if (!load) X87Top(ST(0));
		RM(0,false,in->op,(int)n,HAX,-1,0,0);
		if (load) {
			X87PushGuest();
			X87Hold(ST(0),true);
			X87C1(false);
			x87.exceptions = true;
		}
		else {
			if (size == 10u) X87C1(false); else X87Conditions(0x200);
			if (n != 2u) X87Pop();
		}
		return true;
	}
	bool X87Registers() {
		const unsigned int esc = in->op & 7u,n = in->reg & 7u,k = in->modrm & 7u;
		if (esc == 7u && in->modrm == 0xE0) { /* FNSTSW AX */
			if (x87.Status()) X87Begin(x87);
			X87Status(x87);
			RV(0,false,0x0FB7,H14,&fpu.sw);
			RR(0x66,false,0x8B,home[RAX],H14);
			return true;
		}
		if (esc == 1u && in->modrm >= 0xE0) return X87Alone();
		if ((esc == 1u || esc == 5u || esc == 7u) && n == 1u) { /* FXCH */
			X87Start();
			const unsigned int a = ST(0),b = ST(k);
			if (!X87Check(a,true) || !X87Check(b,true)) return false;
			if (k != 0) {
				const unsigned int at = X87Two(b); /* only their names change */
				x87.held[0] = (uint8_t)b; x87.held[at] = (uint8_t)a;
				X87Dirty(a); X87Dirty(b);
			}
			X87C1(false);
			return true;
		}
		if ((esc == 5u && (n == 2u || n == 3u)) || (esc == 1u && n == 3u) || (esc == 7u && (n == 2u || n == 3u))) return X87StoreRegister(k,!(esc == 5u && n == 2u));
		if ((esc == 5u || esc == 7u) && n == 0) { /* FFREE, FFREEP */
			X87Start();
			const unsigned int r = ST(k);
			if (esc == 7u && (k != 0 || !X87Check(r,true))) return false;
			if (X87Find(r) >= 0) {
				if (x87.host_c) X87Status(x87);
				X87Exchange(X87Find(r));
				RV(0,false,0xDB,7,&fpu.p_regs[r]);
				X87Drop();
			}
			X87Valid(r,false);
			if (esc == 7u) { x87.top = (x87.top + 1u) & 7u; x87.top_dirty = true; }
			return true;
		}
		if (esc == 1u && n == 0) { /* FLD ST(i) */
			X87Start();
			const unsigned int from = ST(k),to = ST(7);
			if (!X87Check(from,true) || !X87Check(to,false)) return false;
			X87Room();
			const int at = X87Find(from);
			if (at >= 0) { B(0xD9); B(0xC0u + (unsigned int)at); }
			else RV(0,false,0xDB,5,&fpu.p_regs[from]);
			X87PushGuest();
			X87Hold(to,true);
			X87C1(false);
			return true;
		}
		if (esc == 1u) return in->modrm == 0xD0; /* FNOP */
		if ((esc == 6u && in->modrm == 0xD9) || (esc == 2u && in->modrm == 0xE9)) { /* FCOMPP, FUCOMPP */
			X87Start();
			if (!X87Check(ST(0),true) || !X87Check(ST(1),true)) return false;
			X87Pair();
			B(in->op); B(in->modrm);
			X87Conditions(0x4700);
			X87Pop();
			X87Pop();
			return true;
		}
		if (esc == 2u || esc == 3u) {
			if (n >= 4u && !(esc == 3u && (n == 5u || n == 6u))) return false;
		}
		else if (esc == 6u && n == 3u) return false;
		else if ((esc == 5u || esc == 7u) && (n > (esc == 5u ? 5u : 6u) || (esc == 7u && n == 4u))) return false;

		/* two registers, one of them is ST(0) */
		X87Start();
		const unsigned int other = ST(k);
		if (!X87Check(ST(0),true) || !X87Check(other,true)) return false;
		if (esc == 2u || esc == 3u || esc == 7u) {
			if (esc != 7u && n < 4u) { /* FCMOVcc */
				static const uint8_t cc[4] = { CC_B,CC_E,CC_BE,CC_P };
				if (x87.host_c) X87Status(x87);
				const unsigned int at = X87Two(other),c = HostCondition(cc[n] | (esc & 1u));
				B(0xDAu | (c & 1u));
				B(0xC0u | ((c >> 1u) == (CC_P >> 1u) ? 0x18u : (c >> 1u) == (CC_B >> 1u) ? 0u : (c >> 1u) == (CC_E >> 1u) ? 8u : 0x10u) | at);
				X87Dirty(ST(0));
				return true;
			}
			if (x87.host_c) X87Status(x87);
			const unsigned int at = X87Two(other); /* FCOMI, FUCOMI, FCOMIP, FUCOMIP: C1 stays on AMD's CPUs, Intel's clear it */
			B(in->op); B((in->modrm & 0xF8u) | at);
			SaveFlags();
			if (CPU_IsCoreI7()) x87.clear_c1 = true;
			x87.exceptions = true;
			if (esc == 7u) X87Pop();
			return true;
		}
		const unsigned int at = X87Two(other);
		const bool compare = esc == 5u || n == 2u || n == 3u,pop = (esc == 5u && n == 5u) || (compare && n == 3u) || esc == 6u;
		if (compare && esc != 5u) B(0xD8); else B(in->op);
		B(0xC0u | (compare && esc == 6u ? 0x18u : n << 3u) | at);
		if (compare) X87Conditions(0x4700);
		else { X87Conditions(0x200); X87Dirty(esc == 0 ? ST(0) : other); }
		if (pop) X87Pop();
		return true;
	}
	/* FST and FSTP to a register: the host's register gets another name if it can */
	bool X87StoreRegister(const unsigned int k,const bool pop) {
		X87Start();
		const unsigned int from = ST(0),to = ST(k);
		if (!X87Check(from,true)) return false;
		X87C1(false);
		if (k == 0) {
			if (!pop) return true;
			const int at = X87Find(from);
			if (at >= 0) { X87Exchange(at); B(0xDD); B(0xD8); X87Drop(); }
			X87PopGuest();
			return true;
		}
		X87Room();
		X87Top(from);
		const int at = X87Find(to);
		if (at >= 0) { B(0xDD); B((pop ? 0xD8u : 0xD0u) + (unsigned int)at); X87Dirty(to); if (pop) X87Drop(); }
		else if (pop) { x87.held[0] = (uint8_t)to; x87.dirty &= (uint8_t)~(1u << from); X87Dirty(to); }
		else { B(0xD9); B(0xC0); X87Hold(to,true); }
		X87Valid(to,true);
		if (pop) X87PopGuest();
		return true;
	}
	/* D9 E0 to D9 FF */
	bool X87Alone() {
		const unsigned int code = in->modrm;
		unsigned int conditions = 0;
		bool two = false,pop = false,constant = false;
		switch (code) {
			case 0xE0: case 0xE1: break;				/* FCHS, FABS */
			case 0xE4: case 0xE5: conditions = 0x4700; break;	/* FTST, FXAM */
			case 0xE8: case 0xE9: case 0xEA: case 0xEB: case 0xEC: case 0xED: case 0xEE: constant = true; break;
			case 0xF0: case 0xFA: case 0xFC: conditions = 0x200; break;	/* F2XM1, FSQRT, FRNDINT */
			case 0xFE: case 0xFF: conditions = 0x600; break;	/* FSIN, FCOS */
			case 0xF1: case 0xF3: case 0xF9: conditions = 0x200; two = pop = true; break;	/* FYL2X, FPATAN, FYL2XP1 */
			case 0xF5: case 0xF8: conditions = 0x4700; two = true; break;	/* FPREM1, FPREM */
			case 0xFD: conditions = 0x200; two = true; break;	/* FSCALE */
			default: return false;					/* FPTAN, FSINCOS and FXTRACT push, FDECSTP, FINCSTP */
		}
		X87Start();
		if (constant) {
			if (!X87Check(ST(7),false)) return false;
			X87Room();
			B(0xD9); B(code);
			X87PushGuest();
			X87Hold(ST(0),true);
			X87C1(false);
			return true;
		}
		if (!X87Check(ST(0),true) || (two && !X87Check(ST(1),true))) return false;
		if (two) X87Pair(); else { X87Room(); X87Top(ST(0)); }
		if (conditions == 0x4700 && two) { X87Status(x87); CallCommon(dc.x87_conditions); } /* FPREM leaves them for a NaN */
		B(0xD9); B(code);
		if (conditions) X87Conditions(conditions); else X87C1(false);
		if (pop) { X87Pop(); X87Dirty(ST(0)); }
		else if (code != 0xE4 && code != 0xE5) X87Dirty(ST(0));
		return true;
	}

	/**************************************************************** SSE */

	static const void *XmmVar(const unsigned int i) { return i < 8u ? (const void*)&fpu.xmmreg[i] : (const void*)&m.xmm8[i - 8u]; }
	void LoadXmm(const int to,const unsigned int g) { RV(0,false,0x0F10,to,XmmVar(g)); }		/* MOVUPS */
	void StoreXmm(const unsigned int g,const int from) { RV(0,false,0x0F11,from,XmmVar(g)); }
	/* reg = reg op operand, for all 16 bytes */
	void Sse2(const uint8_t prefix,const unsigned int op,const bool immediate,const bool only_write=false) {
		if (in->mod != 3) Memory(16,DYN_READ,true);
		if (in->mod != 3) RM(0,false,0x0F10,1,HAX,-1,0,0);
		else LoadXmm(1,in->rm);
		if (!only_write) LoadXmm(0,in->reg);
		RR(prefix,false,op,0,1);
		if (immediate) B((uint8_t)in->imm);
		StoreXmm(in->reg,0);
	}
	bool Sse() {
		const unsigned int op = in->op & 0xFFu,code = 0x0F00u | op;
		if (in->rep && in->p66) return false;
		const uint8_t prefix = in->rep ? in->rep : in->p66 ? (uint8_t)0x66 : (uint8_t)0;
		const bool memory = in->mod != 3,none = prefix == 0,p66 = prefix == 0x66;
		if (!(mode & DYN_SSE)) return false;
		switch (op) {
			case 0x10: case 0x11: { /* MOVUPS, MOVUPD, MOVSS, MOVSD */
				const unsigned int size = prefix == 0xF3 ? 4u : prefix == 0xF2 ? 8u : 16u;
				if (memory) {
					Memory(size,op == 0x10 ? DYN_READ : DYN_WRITE);
					if (op == 0x10) { RM(prefix,false,0x0F10,0,HAX,-1,0,0); StoreXmm(in->reg,0); }
					else { LoadXmm(0,in->reg); RM(prefix,false,0x0F11,0,HAX,-1,0,0); }
					return true;
				}
				const unsigned int to = op == 0x10 ? in->reg : in->rm,from = op == 0x10 ? in->rm : in->reg;
				LoadXmm(0,from);
				RV(prefix,false,0x0F11,0,XmmVar(to)); /* only the low part, without a change of the rest */
				return true;
			}
			case 0x28: case 0x29: case 0x2B: case 0xE7: case 0x6F: case 0x7F: {
				bool aligned = true;
				const bool store = op == 0x29 || op == 0x2B || op == 0xE7 || op == 0x7F;
				if (op == 0x6F || op == 0x7F) { if (none || prefix == 0xF2) return false; aligned = p66; }
				else if (op == 0xE7) { if (!p66) return false; }
				else if (in->rep) return false;
				if ((op == 0x2B || op == 0xE7) && !memory) return false;
				if (memory) {
					Memory(16,store ? DYN_WRITE : DYN_READ,aligned);
					if (store) { LoadXmm(0,in->reg); RM(0,false,0x0F11,0,HAX,-1,0,0); }
					else { RM(0,false,0x0F10,0,HAX,-1,0,0); StoreXmm(in->reg,0); }
					return true;
				}
				LoadXmm(0,store ? in->reg : in->rm);
				StoreXmm(store ? in->rm : in->reg,0);
				return true;
			}
			case 0xF0: /* LDDQU */
				if (prefix != 0xF2 || !memory || !CPU_HasSSE4()) return false;
				Memory(16,DYN_READ);
				RM(0,false,0x0F10,0,HAX,-1,0,0);
				StoreXmm(in->reg,0);
				return true;
			case 0x12: case 0x16: /* MOVLPS, MOVHPS, MOVHLPS, MOVLHPS */
				if (prefix == 0xF3 || (prefix == 0xF2 && op == 0x12)) { /* MOVSLDUP, MOVSHDUP, MOVDDUP */
					if (!CPU_HasSSE4() || !dc.sse4) return false;
					if (memory) { Memory(prefix == 0xF2 ? 8u : 16u,DYN_READ,prefix == 0xF3); RM(prefix,false,code,0,HAX,-1,0,0); }
					else { LoadXmm(1,in->rm); RR(prefix,false,code,0,1); }
					StoreXmm(in->reg,0);
					return true;
				}
				if (in->rep || (!memory && !none)) return false;
				if (memory) { Memory(8,DYN_READ); LoadXmm(0,in->reg); RM(0,false,code,0,HAX,-1,0,0); }
				else { LoadXmm(1,in->rm); LoadXmm(0,in->reg); RR(0,false,code,0,1); }
				StoreXmm(in->reg,0);
				return true;
			case 0x13: case 0x17:
				if (in->rep || !memory) return false;
				Memory(8,DYN_WRITE);
				LoadXmm(0,in->reg);
				RM(0,false,code,0,HAX,-1,0,0);
				return true;
			case 0x14: case 0x15: case 0x54: case 0x55: case 0x56: case 0x57:
				if (in->rep) return false;
				Sse2(prefix,code,false);
				return true;
			case 0xC6:
				if (in->rep) return false;
				Sse2(prefix,code,true);
				return true;
			case 0x50: /* MOVMSKPS */
				if (in->rep || memory) return false;
				LoadXmm(0,in->rm);
				RR(prefix,false,code,HAX,0);
				Put(in->reg,HAX);
				return true;
			case 0xD7:
				if (!p66 || memory) return false;
				LoadXmm(0,in->rm);
				RR(prefix,false,code,HAX,0);
				Put(in->reg,HAX);
				return true;
			case 0x6E: /* MOVD, MOVQ */
				if (!p66) return false;
				if (memory) { Memory(in->os == 8 ? 8u : 4u,DYN_READ); RM(0x66,in->os == 8,code,0,HAX,-1,0,0); }
				else RR(0x66,in->os == 8,code,0,Get(in->rm,H15));
				StoreXmm(in->reg,0);
				return true;
			case 0x7E:
				if (prefix == 0xF3) {
					if (memory) { Memory(8,DYN_READ); RM(0xF3,false,code,0,HAX,-1,0,0); }
					else { LoadXmm(1,in->rm); RR(0xF3,false,code,0,1); }
					StoreXmm(in->reg,0);
					return true;
				}
				if (!p66) return false;
				if (memory) { Memory(in->os == 8 ? 8u : 4u,DYN_WRITE); LoadXmm(0,in->reg); RM(0x66,in->os == 8,code,0,HAX,-1,0,0); return true; }
				LoadXmm(0,in->reg);
				RR(0x66,in->os == 8,code,0,HAX);
				Put(in->rm,HAX);
				return true;
			case 0xD6:
				if (!p66) return false;
				if (memory) { Memory(8,DYN_WRITE); LoadXmm(0,in->reg); RM(0x66,false,code,0,HAX,-1,0,0); return true; }
				LoadXmm(1,in->reg);
				RR(0xF3,false,0x0F7E,0,1);
				StoreXmm(in->rm,0);
				return true;
			case 0x70: /* PSHUFD, PSHUFHW, PSHUFLW */
				if (none) return false;
				Sse2(prefix,code,true,true);
				return true;
			case 0x71: case 0x72: case 0x73: {
				const unsigned int n = in->reg & 7u;
				if (!p66 || memory || !(n == 2u || n == 6u || (n == 4u && op != 0x73) || ((n == 3u || n == 7u) && op == 0x73))) return false;
				LoadXmm(0,in->rm);
				RR(0x66,false,code,(int)n,0);
				B((uint8_t)in->imm);
				StoreXmm(in->rm,0);
				return true;
			}
			case 0xC4: /* PINSRW */
				if (!p66) return false;
				if (memory) Memory(2,DYN_READ);
				LoadXmm(0,in->reg);
				if (memory) RM(0x66,false,code,0,HAX,-1,0,0); else RR(0x66,false,code,0,Get(in->rm,H15));
				B((uint8_t)in->imm);
				StoreXmm(in->reg,0);
				return true;
			case 0xC5:
				if (!p66 || memory) return false;
				LoadXmm(0,in->rm);
				RR(0x66,false,code,HAX,0);
				B((uint8_t)in->imm);
				Put(in->reg,HAX);
				return true;
			default: break;
		}
		/* the integer instructions with 16 bytes */
		if (p66 && ((op >= 0x60 && op <= 0x6D) || (op >= 0x74 && op <= 0x76) || (op >= 0xD1 && op <= 0xD5) || (op >= 0xD8 && op <= 0xE5) ||
			(op >= 0xE8 && op <= 0xEF) || (op >= 0xF1 && op <= 0xF6) || (op >= 0xF8 && op <= 0xFE))) {
			Sse2(0x66,code,false);
			return true;
		}
		return SseFloat(op,prefix);
	}
	/* These use the MXCSR of the guest, with all exceptions masked. The host sets the same flags in it */
	bool SseFloat(const unsigned int op,const uint8_t prefix) {
		if (!(mode & DYN_FP)) return false;
		const bool memory = in->mod != 3,scalar = in->rep != 0;
		const unsigned int single = prefix == 0xF3 ? 4u : 8u,code = 0x0F00u | op;
		if (op == 0x7C || op == 0x7D || op == 0xD0) { /* HADDPS, HSUBPS, ADDSUBPS and those with doubles */
			if (!CPU_HasSSE4() || !dc.sse4 || prefix == 0 || prefix == 0xF3) return false;
			if (memory) { Memory(16,DYN_READ,true); RM(0,false,0x0F10,1,HAX,-1,0,0); } else LoadXmm(1,in->rm);
			LoadXmm(0,in->reg);
			GuestMXCSR(true);
			RR(prefix,false,code,0,1);
			StoreXmm(in->reg,0);
			return true;
		}
		switch (op) {
			case 0x51: case 0x58: case 0x59: case 0x5C: case 0x5D: case 0x5E: case 0x5F: case 0xC2: case 0x5A: {
				if (op == 0x5A && !scalar) return false;
				if (op == 0xC2 && (in->imm & 0xF8u)) return false;
				if (memory) {
					Memory(scalar ? single : 16u,DYN_READ,!scalar);
					RM(scalar ? prefix : 0,false,0x0F10,1,HAX,-1,0,0);
				}
				else LoadXmm(1,in->rm);
				LoadXmm(0,in->reg);
				GuestMXCSR(true);
				RR(prefix,false,code,0,1);
				if (op == 0xC2) B((uint8_t)in->imm);
				StoreXmm(in->reg,0);
				return true;
			}
			case 0x2A: { /* CVTSI2SS, CVTSI2SD */
				if (!scalar) return false;
				if (memory) Memory(in->os == 8 ? 8u : 4u,DYN_READ);
				LoadXmm(0,in->reg);
				GuestMXCSR(true);
				if (memory) RM(prefix,in->os == 8,code,0,HAX,-1,0,0);
				else RR(prefix,in->os == 8,code,0,Get(in->rm,H15));
				StoreXmm(in->reg,0);
				return true;
			}
			case 0x2C: case 0x2D: /* CVTTSS2SI and so on */
				if (!scalar) return false;
				if (memory) Memory(single,DYN_READ);
				else LoadXmm(1,in->rm);
				GuestMXCSR(true);
				if (memory) RM(prefix,in->os == 8,code,HAX,HAX,-1,0,0);
				else RR(prefix,in->os == 8,code,HAX,1);
				Put(in->reg,HAX);
				return true;
			case 0x2E: case 0x2F: /* UCOMISS, COMISS */
				if (scalar) return false;
				if (memory) { Memory(prefix ? 8u : 4u,DYN_READ); RM(prefix ? 0xF2 : 0xF3,false,0x0F10,1,HAX,-1,0,0); }
				else LoadXmm(1,in->rm);
				LoadXmm(0,in->reg);
				GuestMXCSR(true);
				RR(prefix,false,code,0,1);
				SaveFlags();
				return true;
			default:
				return false;
		}
	}

	/* 0F 38 and 0F 3A: SSSE3, SSE4.1 and SSE4.2 with XMM registers, and CRC32. The interpreter does those with MMX registers */
	bool Sse4() {
		if (!dc.sse4) return false;
		const bool memory = in->mod != 3,third = in->op >= 0x300u;
		const unsigned int op = in->op & 0xFFu,code = (third ? 0x0F3A00u : 0x0F3800u) | op;
		if (in->rep) {
			if (in->rep != 0xF2 || third || (op != 0xF0 && op != 0xF1) || in->p66) return false;
			const bool bytes = op == 0xF0; /* CRC32 */
			if (memory) Memory(bytes ? 1u : in->os,DYN_READ);
			else if (bytes && IsHigh(in->rm)) return false;
			const int from = memory ? (int)HAX : Get(in->rm,H15),r = Get(in->reg,H14);
			if (memory) RM(0xF2,in->os == 8,code,r,HAX,-1,0,0); else RR(0xF2,in->os == 8,code,r,from,bytes);
			if (home[in->reg] < 0) Store(Var(in->reg),r);
			return true;
		}
		if (!in->p66 || !(mode & DYN_SSE)) return false;

		SSE4_Operand o;
		o.map = third ? 0x3A : 0x38; o.op = (uint8_t)op; o.wide = in->os == 8;
		const SSE4_Kind kind = SSE4_Decode(o,MP_66,in->os);
		uint8_t imm = (uint8_t)in->imm;
		switch (kind) {
			case SSE4_LOAD:
				if (!memory) return false;
				Memory(16,DYN_READ,true);
				RM(0,false,0x0F10,0,HAX,-1,0,0);
				StoreXmm(in->reg,0);
				return true;
			case SSE4_FROM:
				if (memory) Memory(o.size,DYN_READ);
				LoadXmm(0,in->reg);
				if (memory) RM(0x66,o.size == 8,code,0,HAX,-1,0,0); else RR(0x66,o.size == 8,code,0,Get(in->rm,H15));
				B(imm);
				StoreXmm(in->reg,0);
				return true;
			case SSE4_TO:
				if (memory) Memory(o.size,DYN_WRITE);
				LoadXmm(0,in->reg);
				if (memory) RM(0x66,o.size == 8,code,0,HAX,-1,0,0); else RR(0x66,o.size == 8,code,0,HAX);
				B(imm);
				if (!memory) Put(in->rm,HAX);
				return true;
			case SSE4_XMM:
			case SSE4_UNALIGNED:
				break;
			default:
				return false;
		}
		const bool fp = third && ((op >= 0x08 && op <= 0x0B) || op == 0x40 || op == 0x41); /* ROUNDPS and so on, DPPS, DPPD */
		if (fp && !(mode & DYN_FP)) return false;
		if (memory) {
			Memory(o.size,DYN_READ,o.size == 16 && kind == SSE4_XMM);
			if (o.size == 16) RM(0,false,0x0F10,1,HAX,-1,0,0);
			else if (o.size == 8) RM(0xF3,false,0x0F7E,1,HAX,-1,0,0);
			else if (o.size == 4) RM(0x66,false,0x0F6E,1,HAX,-1,0,0);
			else { RM(0,false,0x0FB7,HAX,HAX,-1,0,0); RR(0x66,false,0x0F6E,1,HAX); }
			if (third && op == 0x21) imm &= 0x3Fu; /* INSERTPS takes element 0 */
		}
		else LoadXmm(1,in->rm);
		LoadXmm(2,in->reg);
		if (fp) GuestMXCSR(true);
		if (!third && (op == 0x10 || op == 0x14 || op == 0x15)) LoadXmm(0,0); /* PBLENDVB, BLENDVPS, BLENDVPD */
		const bool text = kind == SSE4_UNALIGNED;
		if (text && op < 0x62) Move(HAX,home[RAX]); /* the lengths are in RAX and RDX, RDX and RCX are the same in the host */
		RR(0x66,text && op < 0x62 && in->os == 8,code,2,1);
		if (third) B(imm);
		if (text) {
			SaveFlags();
			if (!(op & 1u)) StoreXmm(0,0);
		}
		else if (!third && op == 0x17) SaveFlags(); /* PTEST */
		else StoreXmm(in->reg,2);
		return true;
	}
	bool PopCount() {
		if (!dc.sse4 || in->p66) return false;
		const bool w = in->os == 8;
		if (in->mod != 3) { Memory(in->os,DYN_READ); RM(0xF3,w,0x0FB8,HAX,HAX,-1,0,0); }
		else RR(0xF3,w,0x0FB8,H14,Get(in->rm,H15));
		if (in->mod != 3) Move(H14,HAX);
		SaveFlags();
		Put(in->reg,H14);
		return true;
	}
	/* LAHF and SAHF: AH and the low byte of the guest's flags, which has the same bits */
	bool FlagsAH(const bool load) {
		if (load) {
			RV(0,false,0x0FB6,HAX,&cpu_long.rflags);
			GroupImm8(false,0xC1,4,HAX,8);
			RR(0,true,0x81,4,home[RAX]); D(0xFFFF00FFu);
			RR(0,true,0x0B,home[RAX],HAX);
		}
		else {
			RR(0,false,0x8B,HAX,home[RAX]);
			GroupImm8(false,0xC1,5,HAX,8);
			B(0x24); B(FLAG_CF | FLAG_PF | FLAG_AF | FLAG_ZF | FLAG_SF);	/* AND AL */
			B(0x0C); B(2);							/* OR AL */
			RV(0,false,0x88,HAX,&cpu_long.rflags);
		}
		host_flags = 0;
		return true;
	}

	/**************************************************************** */

	/* false: nothing for this one, the interpreter runs it */
	bool Native() {
		const unsigned int op = in->op,n = in->reg & 7u;
		const unsigned int size = (op & 1u) ? in->os : 1u;
		if (op < 0x40u || op == 0x80 || op == 0x81 || op == 0x83) return Alu();
		if (IsConditional(op)) return Conditional();
		if (op >= 0x50 && op < 0x58) return PushRegister((op & 7u) | ((in->rex & 1u) << 3u));
		if (op >= 0x58 && op < 0x60) return PopRegister();
		if (op >= 0x90 && op < 0x98) return ExchangeAcc();
		if (op >= 0xB0 && op < 0xB8) return RegisterImmediate((op & 7u) | ((in->rex & 1u) << 3u),1,in->imm);
		if (op >= 0xB8 && op < 0xC0) return RegisterImmediate((op & 7u) | ((in->rex & 1u) << 3u),in->os,in->imm);
		if (op >= 0x118 && op < 0x120) return true;
		if (op >= 0x140 && op < 0x150) return ConditionalMove();
		if (op >= 0x190 && op < 0x1A0) return SetCondition();
		if (op >= 0x1C8 && op < 0x1D0) return ByteSwap();
		switch (op) {
			case 0x63: return in->os != 2 && Extend(0x63,4);
			case 0x9E: case 0x9F: return FlagsAH(op == 0x9F);
			case 0x1B8: return PopCount();
			case 0x68: case 0x6A: return PushImmediate();
			case 0x69: case 0x6B: case 0x1AF: return Multiply2();
			case 0x84: case 0x85: return Test(size);
			case 0x86: case 0x87: return Exchange();
			case 0x88: case 0x89: case 0x8A: case 0x8B: return MoveOp();
			case 0x8D: return LoadAddress();
			case 0x98: case 0x99: return SignExtendAcc();
			case 0x9B: return (mode & DYN_X87) != 0; /* FWAIT */
			case 0x9C: return Pushf_();
			case 0xA8: case 0xA9: return TestImmediate(size,true);
			case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3: return Shift();
			case 0xC2: case 0xC3: return Return();
			case 0xC6: case 0xC7: return MoveImmediate();
			case 0xC9: return Leave();
			case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF: return X87();
			case 0xE8: return Call();
			case 0xE9: case 0xEB: Go(Target(*in)); return true;
			case 0xF5: ByteVarImm(6,&cpu_long.rflags,FLAG_CF); host_flags = 0; return true;
			case 0xF8: ByteVarImm(4,&cpu_long.rflags,0xFF & ~FLAG_CF); host_flags = 0; return true;
			case 0xF9: ByteVarImm(1,&cpu_long.rflags,FLAG_CF); host_flags = 0; return true;
			case 0xFA: /* CLI */
				if (mode & DYN_USER) return false;
				ByteVarImm(4,(const uint8_t*)&cpu_long.rflags + 1,0xFF & ~(FLAG_IF >> 8u));
				ByteVarImm(4,(const uint8_t*)&reg_flags + 1,0xFF & ~(FLAG_IF >> 8u));
				host_flags = 0;
				return true;
			case 0xFC: ByteVarImm(4,(const uint8_t*)&cpu_long.rflags + 1,0xFF & ~(FLAG_DF >> 8u)); host_flags = 0; return true;
			case 0xFD: ByteVarImm(1,(const uint8_t*)&cpu_long.rflags + 1,FLAG_DF >> 8u); host_flags = 0; return true;
			case 0xF6: case 0xF7:
				if (n < 2u) return TestImmediate(size,false);
				if (n < 4u) return Unary(op,n,size,n == 3u,false);
				return n < 6u ? Multiply(n,size) : Divide(n,size);
			case 0xFE: return Unary(op,n,1,true,true);
			case 0xFF:
				if (n < 2u) return Unary(op,n,in->os,true,true);
				if (n == 6u) return PushMemory();
				return JumpIndirect(n == 2u);
			case 0x10D: return true;
			case 0x1A3: case 0x1AB: case 0x1B3: case 0x1BB: return BitTest_(false);
			case 0x1BA: return BitTest_(true);
			case 0x1A4: case 0x1A5: case 0x1AC: case 0x1AD: return ShiftDouble_();
			case 0x1AE: return in->mod == 3 && n >= 5u && !in->p66 && !in->rep; /* the fences */
			case 0x1B0: return CompareExchange_(1);
			case 0x1B1: return CompareExchange_(in->os);
			case 0x1C0: return ExchangeAdd_(1);
			case 0x1C1: return ExchangeAdd_(in->os);
			case 0x1B6: return Extend(0x0FB6,1);
			case 0x1B7: return Extend(0x0FB7,2);
			case 0x1BE: return Extend(0x0FBE,1);
			case 0x1BF: return Extend(0x0FBF,2);
			case 0x1BC: case 0x1BD: return BitScan_();
			default: break;
		}
		if (op >= 0x200) return Sse4();
		if (op >= 0x110 && op != 0x1C3 && op != 0x1C7) return Sse();
		return false;
	}

	DynBlock *Translate(const uint64_t phys) {
		host_flags = 0; host_flags_from = -1;
		guest_mxcsr = false;
		memset(&x87,0,sizeof(x87));
		x87.top = (uint8_t)(unsigned int)fpu.sw.top; x87.entry = true; x87.entry_top = x87.insn = x87.operand = -1;
		dc.pos = (uint8_t*)(((uintptr_t)dc.pos + 15u) & ~(uintptr_t)15u);
		pos = dc.pos;
		in = NULL;

		dc.blocks.push_back(DynBlock());
		DynBlock * const b = &dc.blocks.back();
		const DynInsn &last = insns[count - 1u];
		b->rip = insns[0].ip; b->phys = phys; b->mode = mode;
		b->start = (uint16_t)(phys & 0xFFFu);
		b->end = (uint16_t)(std::min)((uint64_t)0x1000u,b->start + (last.ip - b->rip) + (std::max)((unsigned int)last.len,1u));
		b->valid = true; b->top = -1; b->code = pos; b->from = NULL; b->hash_next = b->page_next = NULL;

		/* CPU_Cycles counts as in the interpreter, but the block goes on to its end if it has begun */
		RV(0,true,0x81,5,&CPU_Cycles); D(count);
		uint8_t *over = Jcc(CC_S);
		body = pos;

		bool goes_on = true;
		for (number=0;number < count;number++) {
			in = &insns[number];
			const size_t slow_before = slow.size(),exits_before = exits.size();
			if (in->end || !GoesOn(*in)) { GuestMXCSR(false); X87Flush(x87); }
			uint8_t * const before = pos;
			if (in->end) {
				CallSlow(*in,number,DYN_END,0,NULL,NULL);
				goes_on = false;
				break;
			}
			const uint8_t op_flags = host_flags;
			const bool mxcsr = guest_mxcsr;
			const X87State x87_before = x87;
			if (!Native()) {
				pos = before;
				slow.resize(slow_before);
				exits.resize(exits_before);
				host_flags = op_flags;
				guest_mxcsr = mxcsr;
				x87 = x87_before;
				GuestMXCSR(false);
				X87Flush(x87);
				CallSlow(*in,number,DYN_INTERPRET,0,NULL,pos + 5 + sizeof(DynCall));
				host_flags = 0;
				X87Interpreted();
			}
			for (size_t k=slow_before;k < slow.size();k++) if (!slow[k].finished) { slow[k].after = pos; slow[k].mxcsr_after = guest_mxcsr; slow[k].x87_after = x87; slow[k].finished = true; }
			if (in->op >= 0xD8 && in->op <= 0xDF) for (size_t k=slow_before;k < slow.size();k++) slow[k].after = NULL;
			if (!GoesOn(*in) && !IsConditional(in->op)) {
				goes_on = false;
				/* the interpreter has set RIP */
				for (size_t k=slow_before;k < slow.size();k++) slow[k].after = NULL;
			}
		}
		if (goes_on) {
			GuestMXCSR(false);
			X87Flush(x87);
			Go(last.Next());
		}

		b->top = x87.entry_top;

		/* the rare parts */
		Here(over);
		RV(0,true,0x81,7,&CPU_Cycles); D((uint32_t)-(int32_t)count);
		JccTo(CC_G,body);
		RV(0,true,0x81,0,&CPU_Cycles); D(count);
		Constant(HAX,b->rip);
		Store(&cpu_long.rip,HAX);
		JmpCommon(dc.exit);

		for (Exit &x : exits) {
			if (x.left == 0 && !x.x87.Pending() && ((x.target ^ b->rip) >> 12u) == 0) { /* directly */
				const Link l = { x.from,x.target,false };
				links.push_back(l);
				continue;
			}
			Here(x.from);
			X87Flush(x.x87);
			if (x.left) { RV(0,true,0x81,0,&CPU_Cycles); D(x.left); }
			Go(x.target);
			if (x.variant) links.back().variant = true;
		}
		for (Slow &s : slow) {
			for (unsigned int k=0;k < s.froms;k++) Here(s.from[k]);
			const uint8_t *resume = s.resume,*after = s.after;
			uint8_t *resume2 = NULL,*after2 = NULL;
			if (s.mxcsr) { guest_mxcsr = true; GuestMXCSR(false); }
			if (s.x87.Pending()) {
				X87State x = s.x87;
				Move(H15,HAX); /* the address */
				X87Flush(x);
				Move(HAX,H15);
			}
			uint8_t * const call = pos;
			CallSlow(*s.in,(unsigned int)s.number,s.kind,s.size,resume,after);
			guest_mxcsr = false;
			if ((s.mxcsr || s.x87.ready) && resume) {
				resume2 = pos;
				if (s.mxcsr) RV(0,false,0x0FAE,2,&fpu.mxcsr);
				X87Resume(s.x87);
				JmpTo(resume);
			}
			if ((s.mxcsr_after || s.flags || s.x87_after.ready) && after) {
				after2 = pos;
				if (s.mxcsr_after) RV(0,false,0x0FAE,2,&fpu.mxcsr);
				X87Resume(s.x87_after);
				if (s.flags) LoadFlags();
				JmpTo(after);
			}
			if (resume2 || after2) {
				uint8_t * const end = pos;
				pos = call;
				CallSlow(*s.in,(unsigned int)s.number,s.kind,s.size,resume2 ? resume2 : resume,after2 ? after2 : after);
				pos = end;
			}
		}
		for (const Link &l : links) {
			DynLink * const d = &dc.links[dc.links_used++];
			Here(l.at);
			d->at = l.at; d->unlinked = pos; d->next = NULL; d->variant = l.variant ? b : NULL;
			Constant(H14,(uint64_t)(uintptr_t)d);
			Store(&dyn.link,H14);
			Constant(HAX,l.target);
			Store(&cpu_long.rip,HAX);
			JmpCommon(dc.exit);
		}
		if (pos > dc.pos + DYN_BLOCK_ROOM) E_Exit("64-bit dynamic core: block overrun");
		dc.pos = pos;
		return b;
	}

	/**************************************************************** */

	void Registers(const bool store) {
		for (unsigned int g=0;g < 16;g++) if (home[g] >= 0) { if (store) Store(Var(g),home[g]); else Load(home[g],Var(g)); }
	}
	void CommonCode() {
#if defined(WIN32)
		static const uint8_t saved[] = { HBX,HBP,HSI,HDI,H12,H13,H14,H15 };
		const int argument0 = HCX,argument1 = HDX,room = 40;
#else
		static const uint8_t saved[] = { HBX,HBP,H12,H13,H14,H15 };
		const int argument0 = HDI,argument1 = HSI,room = 8;
#endif
		const auto push = [&](const unsigned int op,const unsigned int r) { if (r & 8u) B(0x41); B(op | (r & 7u)); };

		dc.enter = (void (*)(const uint8_t*))(uintptr_t)DynExec(pos);
		for (const uint8_t r : saved) push(0x50,r);
		GroupImm8(true,0x83,5,HSP,8);
		Move(HAX,argument0);
		Constant(HBP,(uint64_t)(uintptr_t)&cpu_long + 128u);
		Registers(false);
		JmpReg(HAX);

		dc.exit = DynExec(pos);
		Registers(true);
		dc.exit_saved = DynExec(pos);
		X87Leave();
		GroupImm8(true,0x83,0,HSP,8);
		for (unsigned int i=sizeof(saved);i-- != 0;) push(0x58,saved[i]);
		B(0xC3);

		/* DynSlow(). The return address is that of the DynCall */
		dc.slow = DynExec(pos);
		Registers(true);
		X87Leave();
		Move(argument0,HAX);
		RM(0,true,0x8B,argument1,HSP,-1,0,0);
		GroupImm8(true,0x83,5,HSP,(unsigned int)room);
		Constant(HAX,(uint64_t)(uintptr_t)&DynSlow);
		B(0xFF); B(0xD0);					/* CALL RAX */
		GroupImm8(true,0x83,0,HSP,(unsigned int)room + 8u);
		Move(H14,HAX);
		Registers(false);
		Load(HAX,&dyn.pointer);
		JmpReg(H14);

		dc.x87_begin = DynExec(pos);
		RV(0,false,0xD9,7,&dyn.host_cw);			/* FNSTCW */
		B(0xDB); B(0xE2);					/* FNCLEX */
		RV(0,false,0xD9,5,&fpu.cw);				/* FLDCW */
		RV(0,false,0xC6,0,&dyn.x87); B(1);
		B(0xC3);

		/* the condition codes of the guest to the host */
		dc.x87_conditions = DynExec(pos);
		RV(0,false,0xD9,6,dyn.environment);			/* FNSTENV */
		RV(0,false,0x0FB7,H14,&fpu.sw);
		RR(0,false,0x81,4,H14); D(0x4700);
		RV(0,false,0x81,4,dyn.environment + 4); D(~0x4700u);
		RV(0,false,0x09,H14,dyn.environment + 4);
		RV(0,false,0xD9,4,dyn.environment);			/* FLDENV */
		B(0xC3);

		dc.dispatch = DynExec(pos);
		Load(HAX,&cpu_long.rip);
		uint8_t *a,*b;
		FindRAX(a,b);
		JmpReg(H14);
		Here(a); Here(b);
		JmpCommon(dc.exit);
	}
};
