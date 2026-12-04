/*
 *  PC-98 N88-BASIC(86) emulation: numbers
 *
 *  Singles and doubles are Microsoft binary format (MBF): exponent byte with bias 128
 *  (0 = zero), mantissa 0.1mmm.. with the sign in the top mantissa bit; singles have a
 *  24-bit, doubles a 56-bit mantissa. Arithmetic is done in host long double and rounded
 *  to the MBF precision (half away from zero) afterwards. See N88-BASIC.md, Appendix A
 *  section 4.
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pc98_n88basic.h"

namespace n88 {

const long double MBF_SNG_MAX = ldexpl((long double)((1ul << 24) - 1),127 - 24);
const long double MBF_DBL_MAX = ldexpl((long double)((1ull << 56) - 1),127 - 56);

static long double round_bits(long double v,unsigned int bits,bool &ovf,long double maxv) {
	if (v == 0) return 0;
	const bool neg = v < 0;
	int ex;
	long double fr = frexpl(neg ? -v : v,&ex);	/* v = fr * 2^ex, 0.5 <= fr < 1 */
	long double m = roundl(ldexpl(fr,(int)bits));
	if (m >= ldexpl(1.0L,(int)bits)) { m = ldexpl(1.0L,(int)bits - 1); ex++; }
	if (ex + 128 <= 0) return 0;			/* underflow: zero */
	if (ex + 128 > 255) { ovf = true; return neg ? -maxv : maxv; }
	const long double r = ldexpl(m,ex - (int)bits);
	return neg ? -r : r;
}

long double round_sng(long double v,bool &ovf) { return round_bits(v,24,ovf,MBF_SNG_MAX); }
long double round_dbl(long double v,bool &ovf) { return round_bits(v,56,ovf,MBF_DBL_MAX); }

Value Value::Sng(long double v) {
	Value r; bool ovf = false;
	r.type = T_SNG; r.f = round_sng(v,ovf);
	return r;
}

Value Value::Dbl(long double v) {
	Value r; bool ovf = false;
	r.type = T_DBL; r.f = round_dbl(v,ovf);
	return r;
}

static void mbf_put(uint8_t *p,long double v,unsigned int bytes) {
	const unsigned int bits = bytes * 8u;
	memset(p,0,bytes + 1u);
	if (v == 0) return;
	const bool neg = v < 0;
	int ex;
	long double fr = frexpl(neg ? -v : v,&ex);
	unsigned long long m = (unsigned long long)roundl(ldexpl(fr,(int)bits));
	if (m >> bits) { m >>= 1; ex++; }
	if (ex + 128 <= 0) return;
	if (ex + 128 > 255) { ex = 127; m = (bits >= 64) ? ~0ull : ((1ull << bits) - 1); }
	for (unsigned int i=0;i < bytes;i++) p[i] = (uint8_t)(m >> (8u * i));
	p[bytes - 1] = (uint8_t)((p[bytes - 1] & 0x7F) | (neg ? 0x80 : 0x00));
	p[bytes] = (uint8_t)(ex + 128);
}

static long double mbf_get(const uint8_t *p,unsigned int bytes) {
	if (p[bytes] == 0) return 0;
	unsigned long long m = 0;
	for (unsigned int i=0;i < bytes;i++) m |= (unsigned long long)p[i] << (8u * i);
	const bool neg = (p[bytes - 1] & 0x80) != 0;
	m |= 1ull << (bytes * 8u - 1u);
	const long double r = ldexpl((long double)m,(int)p[bytes] - 128 - (int)(bytes * 8u));
	return neg ? -r : r;
}

void mbf_put_sng(uint8_t *p,long double v) { mbf_put(p,v,3); }
void mbf_put_dbl(uint8_t *p,long double v) { mbf_put(p,v,7); }
long double mbf_get_sng(const uint8_t *p) { return mbf_get(p,3); }
long double mbf_get_dbl(const uint8_t *p) { return mbf_get(p,7); }

int16_t cint(long double v) {
	/* adds 0.5 to the magnitude and truncates: half away from zero */
	const long double r = v < 0 ? -floorl(-v + 0.5L) : floorl(v + 0.5L);
	if (r < -32768.0L || r > 32767.0L) throw BasicError(E_OVERFLOW);
	return (int16_t)r;
}

Value to_type(const Value &v,uint8_t type) {
	if (v.type == T_STR || type == T_STR) {
		if (v.type != type) throw BasicError(E_TYPE);
		return v;
	}
	if (v.type == type) return v;
	switch (type) {
		case T_INT: return Value::Int(cint(v.num()));
		case T_SNG: {
			bool ovf = false;
			Value r; r.type = T_SNG; r.f = round_sng(v.num(),ovf);
			if (ovf) throw BasicError(E_OVERFLOW);
			return r;
		}
		default: {
			Value r; r.type = T_DBL; r.f = v.num(); /* exact: singles fit in doubles */
			return r;
		}
	}
}

/* Decimal digits of |v|: the first `gen` digits of the exact value, rounded to `keep`
 * digits on the next one (half up), trailing zeros removed. exp10 = position of the
 * decimal point (value = 0.digits x 10^exp10). */
static std::string decimal_digits(long double v,unsigned int gen,unsigned int keep,int &exp10) {
	char buf[96];
	if (v < 0) v = -v;
	snprintf(buf,sizeof(buf),"%.30Le",v);
	std::string d;
	const char *s = buf;
	for (;*s && *s != 'e';s++) if (*s >= '0' && *s <= '9') d += *s;
	exp10 = atoi(s + 1) + 1;
	d.resize(gen,'0');
	if (d[keep] >= '5') {
		int k = (int)keep - 1;
		while (k >= 0 && d[(size_t)k] == '9') d[(size_t)k--] = '0';
		if (k < 0) { d.insert(d.begin(),'1'); exp10++; }
		else d[(size_t)k]++;
	}
	d.resize(keep);
	while (d.size() > 1 && d.back() == '0') d.pop_back();
	return d;
}

std::string num_to_text(const Value &v) {
	char buf[32];
	if (v.type == T_INT) {
		snprintf(buf,sizeof(buf),"%c%d",v.i < 0 ? '-' : ' ',v.i < 0 ? -(int)v.i : (int)v.i);
		return buf;
	}

	std::string r(1,v.f < 0 ? '-' : ' ');
	if (v.f == 0) return r + "0";

	const bool dbl = (v.type == T_DBL);
	int X;
	const std::string d = decimal_digits(v.f,dbl ? 17 : 7,dbl ? 16 : 6,X);
	const int N = (int)d.size();
	const int padmax = dbl ? 16 : 6,fracmax = dbl ? 17 : 7;

	if (X >= 0 && (N > X || X <= padmax)) {
		if (N > X) r += d.substr(0,(size_t)X) + "." + d.substr((size_t)X);
		else r += d + std::string((size_t)(X - N),'0');
		return r;
	}
	if (X < 0 && N - X <= fracmax) {
		r += "." + std::string((size_t)(-X),'0') + d;
		return r;
	}

	r += d.substr(0,1);
	if (N > 1) r += "." + d.substr(1);
	const int e = X - 1;
	snprintf(buf,sizeof(buf),"%c%c%02d",dbl ? 'D' : 'E',e < 0 ? '-' : '+',e < 0 ? -e : e);
	return r + buf;
}

std::string num_to_list(const Value &v) {
	std::string s = num_to_text(v);
	if (s[0] == ' ') s.erase(0,1);
	if (v.type == T_SNG) {
		if (s.find_first_of(".E") == std::string::npos) s += '!';
	}
	else if (v.type == T_DBL) {
		if (s.find('D') == std::string::npos) s += '#';
	}
	return s;
}

size_t parse_number(const char *s,Value &out,bool &ovf) {
	const char *p = s;
	std::string txt;
	bool neg = false,dot = false,expo = false,dexp = false,any = false;
	unsigned int sig = 0;
	bool lead = true;

	while (*p == ' ') p++;
	if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
	for (;;) {
		if (*p == ' ') { p++; continue; }
		if (*p >= '0' && *p <= '9') {
			any = true;
			if (!(lead && *p == '0')) { lead = false; sig++; }
			txt += *p++;
			continue;
		}
		if (*p == '.' && !dot) {
			dot = true; txt += *p++;
			continue;
		}
		break;
	}
	if (!any && !dot) return 0;

	/* exponent: only right after the digits, and not the start of a word */
	const char *q = p;
	const bool spaced = (p > s && p[-1] == ' ');
	const char nx = (*q != 0) ? q[1] : 0;
	const bool word = (nx >= 'A' && nx <= 'Z') || (nx >= 'a' && nx <= 'z');
	if (!spaced && !word && (*q == 'E' || *q == 'e' || *q == 'D' || *q == 'd')) {
		const bool d = (*q == 'D' || *q == 'd');
		q++;
		while (*q == ' ') q++;
		std::string et = "e";
		if (*q == '+' || *q == '-') et += *q++;
		while (*q == ' ') q++;
		std::string digits;
		while ((*q >= '0' && *q <= '9') || *q == ' ') { if (*q != ' ') digits += *q; q++; }
		expo = true; dexp = d;
		txt += et + (digits.empty() ? "0" : digits);
		p = q;
	}

	char suffix = 0;
	if (*p == '%' || *p == '!' || *p == '#') suffix = *p++;

	long double val = strtold(txt.c_str(),NULL);
	if (neg) val = -val;

	uint8_t type;
	if (suffix == '#' || dexp) type = T_DBL;
	else if (suffix == '!') type = T_SNG;
	else if (suffix == '%') type = T_INT;
	else if (!dot && !expo && val >= -32768.0L && val <= 32767.0L) type = T_INT;
	else type = (sig > 7) ? T_DBL : T_SNG;

	if (type == T_INT) {
		long double r = val < 0 ? -floorl(-val + 0.5L) : floorl(val + 0.5L);
		if (r < -32768.0L || r > 32767.0L) {
			ovf = true;
			out = Value::Sng(val);
		}
		else out = Value::Int((int16_t)r);
	}
	else {
		bool o = false;
		out.type = type;
		out.f = (type == T_SNG) ? round_sng(val,o) : round_dbl(val,o);
		if (o) ovf = true;
	}
	return (size_t)(p - s);
}

}
