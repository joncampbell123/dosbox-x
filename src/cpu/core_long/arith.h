/* Integer arithmetic of the 64-bit core (core_long.cpp) and its flags */

enum { ALU_ADD = 0,ALU_OR,ALU_ADC,ALU_SBB,ALU_AND,ALU_SUB,ALU_XOR,ALU_CMP };

template <typename T> inline T Add(const T a,const T b,const T c) {
	const T r = (T)(a + b + c);
	SetLazy<T>(r,(T)((a & b) | ((a | b) & (T)~r)),(uint64_t)(a ^ b ^ r));
	return r;
}
template <typename T> inline T Sub(const T a,const T b,const T c) {
	const T r = (T)(a - b - c);
	SetLazy<T>(r,(T)(((T)~a & b) | (((T)~a | b) & r)),(uint64_t)(a ^ b ^ r));
	return r;
}
template <typename T> inline T Logic(const T r) {
	SetLazy<T>(r,0,0);
	return r;
}
/* INC and DEC leave CF alone */
template <typename T> inline T IncDec(const T a,const bool dec) {
	const bool cf = GetCF();
	const T r = dec ? Sub<T>(a,1,0) : Add<T>(a,1,0);
	const bool of = GetOF();
	m.carry = ((uint64_t)cf << 63u) | ((uint64_t)(cf != of) << 62u);
	return r;
}
template <typename T> inline T Alu(const unsigned int op,const T a,const T b) {
	switch (op) {
		case ALU_ADD: return Add<T>(a,b,0);
		case ALU_OR:  return Logic<T>(a | b);
		case ALU_ADC: return Add<T>(a,b,GetCF() ? 1 : 0);
		case ALU_SBB: return Sub<T>(a,b,GetCF() ? 1 : 0);
		case ALU_AND: return Logic<T>(a & b);
		case ALU_XOR: return Logic<T>(a ^ b);
		default:      return Sub<T>(a,b,0);
	}
}

/* ROL, ROR, RCL, RCR, SHL, SHR, SHL, SAR. The flags that the manuals leave undefined are those of the shift by one bit,
 * as the CPUs have them */
template <typename T> T Shift(const unsigned int op,const T a,unsigned int n) {
	const unsigned int bits = Bits_<T>();
	const T top = (T)((T)1u << (bits - 1u));
	n &= bits == 64u ? 63u : 31u;
	if (n == 0) return a;
	T r;
	switch (op) {
		case 0:
		case 1: {
			const unsigned int k = n & (bits - 1u);
			if (op == 0) {
				r = k ? (T)((a << k) | (a >> (bits - k))) : a;
				SetCFOF(r & 1u,((r & 1u) != 0) != ((r & top) != 0));
			}
			else {
				r = k ? (T)((a >> k) | (a << (bits - k))) : a;
				SetCFOF((r & top) != 0,((r ^ (T)(r << 1u)) & top) != 0);
			}
			return r;
		}
		case 2:
		case 3: {
			bool cf = GetCF();
			r = a;
			for (unsigned int k=n % (bits + 1u);k != 0;k--) {
				const bool out = op == 2 ? (r & top) != 0 : (r & 1u) != 0;
				r = op == 2 ? (T)((r << 1u) | (cf ? 1u : 0u)) : (T)((r >> 1u) | (cf ? top : (T)0));
				cf = out;
			}
			SetCFOF(cf,op == 2 ? ((r & top) != 0) != cf : ((r ^ (T)(r << 1u)) & top) != 0);
			return r;
		}
		case 5: {
			const uint64_t v = (uint64_t)a;
			r = n < bits ? (T)(v >> n) : (T)0;
			SetResult<T>(r,n <= bits && ((v >> (n - 1u)) & 1u),((r ^ (T)(r << 1u)) & top) != 0);
			return r;
		}
		case 7: {
			const int64_t v = (int64_t)Sext<T>(a);
			r = (T)(v >> n);
			SetResult<T>(r,((v >> (n - 1u)) & 1u) != 0,false);
			return r;
		}
		default: {
			r = n < bits ? (T)((uint64_t)a << n) : (T)0;
			const bool cf = n <= bits && (((uint64_t)a >> (bits - n)) & 1u);
			SetResult<T>(r,cf,((r & top) != 0) != cf);
			return r;
		}
	}
}

/* SHLD and SHRD: a gets the bits of b. A 16-bit one by more than 16 goes on with a again, as AMD's CPUs do */
template <typename T> T ShiftDouble(const T a,const T b,unsigned int n,const bool right) {
	const unsigned int bits = Bits_<T>();
	const T top = (T)((T)1u << (bits - 1u));
	n &= bits == 64u ? 63u : 31u;
	if (n == 0) return a;
	T r;
	bool cf;
	if (bits == 16u) {
		if (!right) {
			const uint64_t v = ((uint64_t)a << 32u) | ((uint64_t)b << 16u) | (uint64_t)a;
			r = (T)(v >> (32u - n));
			cf = (v >> (48u - n)) & 1u;
		}
		else {
			const uint64_t v = ((uint64_t)a << 32u) | ((uint64_t)b << 16u) | (uint64_t)a;
			r = (T)(v >> n);
			cf = (v >> (n - 1u)) & 1u;
		}
	}
	else if (!right) {
		r = (T)((a << n) | (b >> (bits - n)));
		cf = ((uint64_t)a >> (bits - n)) & 1u;
	}
	else {
		r = (T)((a >> n) | (b << (bits - n)));
		cf = ((uint64_t)a >> (n - 1u)) & 1u;
	}
	SetResult<T>(r,cf,((a ^ r) & top) != 0);
	return r;
}

#ifdef __SIZEOF_INT128__
__extension__ typedef unsigned __int128 uint128;
#endif

/* 64 x 64 bits: the high half */
inline uint64_t MulHigh(const uint64_t a,const uint64_t b,uint64_t &low) {
#ifdef __SIZEOF_INT128__
	const uint128 v = (uint128)a * b;
	low = (uint64_t)v;
	return (uint64_t)(v >> 64u);
#else
	const uint64_t al = (uint32_t)a,ah = a >> 32u,bl = (uint32_t)b,bh = b >> 32u;
	const uint64_t ll = al * bl,m1 = ah * bl + (ll >> 32u),m2 = al * bh + (uint32_t)m1;
	low = (m2 << 32u) | (uint32_t)ll;
	return ah * bh + (m1 >> 32u) + (m2 >> 32u);
#endif
}
inline uint64_t MulHighSigned(const uint64_t a,const uint64_t b,uint64_t &low) {
	return MulHigh(a,b,low) - ((int64_t)a < 0 ? b : 0u) - ((int64_t)b < 0 ? a : 0u);
}
/* high:low / d, high < d */
inline uint64_t Div128(uint64_t high,uint64_t low,const uint64_t d,uint64_t &rest) {
#ifdef __SIZEOF_INT128__
	const uint128 v = ((uint128)high << 64u) | low;
	rest = (uint64_t)(v % d);
	return (uint64_t)(v / d);
#else
	for (unsigned int i=0;i < 64;i++) {
		const bool out = (high >> 63u) != 0;
		high = (high << 1u) | (low >> 63u);
		low <<= 1u;
		if (out || high >= d) { high -= d; low |= 1u; }
	}
	rest = high;
	return low;
#endif
}

/* The product and the dividend are in RDX:RAX, for bytes in AX */
template <typename T> inline void SetPair(const T low,const T high) {
	if (sizeof(T) == 1) SetReg(RAX,(uint16_t)((uint16_t)low | ((uint16_t)high << 8u)));
	else { SetReg(RAX,low); SetReg(RDX,high); }
}
template <typename T> inline T PairHigh() { return sizeof(T) == 1 ? (T)(R()[RAX] >> 8u) : (T)R()[RDX]; }

template <typename T> void Mul(const T v) {
	T low,high;
	if (sizeof(T) == 8) {
		uint64_t l;
		high = (T)MulHigh(Acc<T>(),v,l);
		low = (T)l;
	}
	else {
		const uint64_t p = (uint64_t)Acc<T>() * (uint64_t)v;
		low = (T)p; high = (T)(p >> (Bits_<T>() & 63u));
	}
	SetPair<T>(low,high);
	SetCFOF(high != 0,high != 0);
}
template <typename T> inline T SignedProduct(const T a,const T b,T &high) {
	if (sizeof(T) == 8) {
		uint64_t l;
		high = (T)MulHighSigned(a,b,l);
		return (T)l;
	}
	const uint64_t p = Sext<T>(a) * Sext<T>(b);
	high = (T)(p >> (Bits_<T>() & 63u));
	return (T)p;
}
template <typename T> void IMul(const T v) {
	T high;
	const T low = SignedProduct<T>(Acc<T>(),v,high);
	SetPair<T>(low,high);
	const bool over = high != (T)((int64_t)Sext<T>(low) >> 63u);
	SetCFOF(over,over);
}
template <typename T> T IMul2(const T a,const T b) {
	T high;
	const T low = SignedProduct<T>(a,b,high);
	const bool over = high != (T)((int64_t)Sext<T>(low) >> 63u);
	SetCFOF(over,over);
	return low;
}
template <typename T> void Div(const T d) {
	const T high = PairHigh<T>();
	if (high >= d) Fault(0); /* also d = 0 */
	if (sizeof(T) == 8) {
		uint64_t rest;
		const uint64_t q = Div128(high,R()[RAX],d,rest);
		SetPair<T>((T)q,(T)rest);
	}
	else {
		const uint64_t v = ((uint64_t)high << (Bits_<T>() & 63u)) | Acc<T>();
		SetPair<T>((T)(v / d),(T)(v % d));
	}
}
template <typename T> void IDiv(const T d) {
	const T high0 = PairHigh<T>(),low0 = Acc<T>(),top = (T)((T)1u << (Bits_<T>() - 1u));
	const bool nv = (high0 & top) != 0,nd = (d & top) != 0;
	/* with absolute values */
	const T low = nv ? (T)(0u - low0) : low0,high = nv ? (T)((T)~high0 + (low0 == 0 ? 1u : 0u)) : high0,ad = nd ? (T)(0u - d) : d;
	if (high >= ad) Fault(0);
	uint64_t q,rest;
	if (sizeof(T) == 8) q = Div128(high,low,ad,rest);
	else {
		const uint64_t v = ((uint64_t)high << (Bits_<T>() & 63u)) | low;
		q = v / ad; rest = v % ad;
	}
	if (q > (uint64_t)top - (nv != nd ? 0u : 1u)) Fault(0);
	SetPair<T>((T)(nv != nd ? 0u - q : q),(T)(nv ? 0u - rest : rest));
}

/* the decimal instructions, which only compatibility mode has */
void DecimalAdjust(const uint8_t op) {
	const uint32_t f = (uint32_t)Flags();
	uint8_t al = (uint8_t)R()[RAX];
	if (op == 0x27 || op == 0x2F) { /* DAA, DAS */
		const uint8_t old = al;
		bool cf = false,af = false;
		if ((al & 0xFu) > 9u || (f & FLAG_AF)) {
			cf = (f & FLAG_CF) || (op == 0x27 ? al > 0xF9u : al < 6u);
			al = (uint8_t)(op == 0x27 ? al + 6u : al - 6u);
			af = true;
		}
		if (old > 0x99u || (f & FLAG_CF)) { al = (uint8_t)(op == 0x27 ? al + 0x60u : al - 0x60u); cf = true; }
		SetResult<uint8_t>(al,cf,false);
		m.aux = af ? 0x10u : 0;
		R()[RAX] = (R()[RAX] & ~(uint64_t)0xFFu) | al;
	}
	else { /* AAA, AAS */
		uint16_t ax = (uint16_t)R()[RAX];
		const bool adjust = (al & 0xFu) > 9u || (f & FLAG_AF);
		if (adjust) ax = (uint16_t)(op == 0x37 ? ax + 0x106u : ax - 0x106u);
		SetReg(RAX,(uint16_t)(ax & 0xFF0Fu));
		SetResult<uint8_t>((uint8_t)(ax & 0xFu),adjust,false);
		m.aux = adjust ? 0x10u : 0;
	}
}
