/* Runs the tests of https://github.com/SingleStepTests/z80 (one JSON file for each opcode, 1000 cases in each) with
 * src/cpu/core_z80.cpp:	z80test FILES (those in v1)
 * Build: g++ -O2 -std=c++11 -I../../../include z80test.cpp ../../cpu/core_z80.cpp -o z80test */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include "z80.h"

struct Access { unsigned int port,value; char dir; };

class Machine : public Z80 {
public:
	uint8_t mem[65536];
	std::vector<Access> io;
	size_t used = 0;
	bool wrong = false;

	uint8_t rd(uint16_t a) override { return mem[a]; }
	void wr(uint16_t a,uint8_t v) override { mem[a] = v; }
	uint8_t in(uint16_t port) override {
		if (used >= io.size() || io[used].dir != 'r' || io[used].port != port) { wrong = true; return 0xFF; }
		return (uint8_t)io[used++].value;
	}
	void out(uint16_t port,uint8_t v) override {
		if (used >= io.size() || io[used].dir != 'w' || io[used].port != port || io[used].value != v) wrong = true;
		used++;
	}
};

/* just enough JSON for these files */
static const char *p;
static void fail(void) { fprintf(stderr,"cannot read this: %.40s\n",p); exit(2); }
static void ws(void) { while (*p == ' ' || *p == '\n' || *p == '\r' || *p == ',' || *p == ':') p++; }
static bool eat(char c) { ws(); if (*p != c) return false; p++; return true; }
static std::string str(void) { if (!eat('"')) fail(); const char *b = p; while (*p != '"') p++; return std::string(b,(size_t)(p++ - b)); }
static unsigned int num(void) { ws(); if (*p < '0' || *p > '9') fail(); return (unsigned int)strtoul(p,(char**)&p,10); }
static void skip(void) {
	ws();
	if (*p == '"') { str(); return; }
	if (*p == '[' || *p == '{') {
		int depth = 0;
		do { if (*p == '"') { str(); continue; } if (*p == '[' || *p == '{') depth++; if (*p == ']' || *p == '}') depth--; p++; } while (depth);
		return;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']') p++;
}
static size_t count(void) { size_t n = 0; if (!eat('[')) fail(); while (!eat(']')) { skip(); n++; } return n; }

static Machine m;
static const char *names[] = { "pc","sp","a","b","c","d","e","f","h","l","i","r","wz","ix","iy","af_","bc_","de_","hl_","im","q","iff1","iff2","ei" };
static const unsigned int NAMES = sizeof(names) / sizeof(names[0]);

static void state(unsigned int *v,std::vector<Access> &ram) {
	if (!eat('{')) fail();
	while (!eat('}')) {
		const std::string k = str();
		ws();
		if (k == "ram") {
			eat('[');
			while (!eat(']')) { eat('['); const unsigned int a = num(),b = num(); eat(']'); ram.push_back({a,b,0}); }
			continue;
		}
		unsigned int i = 0;
		while (i < NAMES && k != names[i]) i++;
		if (i < NAMES) v[i] = num(); else skip();
	}
}

static void load(const unsigned int *v) {
	static const uint8_t order[] = { Z80::A,Z80::B,Z80::C,Z80::D,Z80::E,Z80::F,Z80::H,Z80::L };
	m.pc = (uint16_t)v[0]; m.sp = (uint16_t)v[1];
	for (unsigned int i=0;i < 8;i++) m.r[order[i]] = (uint8_t)v[2 + i];
	m.i = (uint8_t)v[10]; m.rr = (uint8_t)v[11]; m.wz = (uint16_t)v[12]; m.ix = (uint16_t)v[13]; m.iy = (uint16_t)v[14];
	m.alt[Z80::A] = (uint8_t)(v[15] >> 8); m.alt[Z80::F] = (uint8_t)v[15];
	for (unsigned int i=0;i < 3;i++) { m.alt[i * 2] = (uint8_t)(v[16 + i] >> 8); m.alt[i * 2 + 1] = (uint8_t)v[16 + i]; }
	m.im = (uint8_t)v[19]; m.q = (uint8_t)v[20]; m.iff1 = v[21]; m.iff2 = v[22]; m.ei = v[23]; m.halted = false;
}

static void save(unsigned int *v) {
	static const uint8_t order[] = { Z80::A,Z80::B,Z80::C,Z80::D,Z80::E,Z80::F,Z80::H,Z80::L };
	v[0] = m.pc; v[1] = m.sp;
	for (unsigned int i=0;i < 8;i++) v[2 + i] = m.r[order[i]];
	v[10] = m.i; v[11] = m.rr; v[12] = m.wz; v[13] = m.ix; v[14] = m.iy;
	v[15] = (unsigned int)(m.alt[Z80::A] << 8 | m.alt[Z80::F]);
	for (unsigned int i=0;i < 3;i++) v[16 + i] = (unsigned int)(m.alt[i * 2] << 8 | m.alt[i * 2 + 1]);
	v[19] = m.im; v[20] = m.q; v[21] = m.iff1; v[22] = m.iff2; v[23] = m.ei;
	if (m.halted) v[0] = (v[0] + 1) & 0xFFFF; /* here the CPU stays on the HALT, in the tests behind it */
}

int main(int argc,char **argv) {
	unsigned long total = 0,bad = 0;
	for (int f=1;f < argc;f++) {
		FILE *fp = fopen(argv[f],"rb");
		if (!fp) { perror(argv[f]); return 2; }
		std::string text;
		char buf[65536];
		size_t n;
		while ((n = fread(buf,1,sizeof(buf),fp)) != 0) text.append(buf,n);
		fclose(fp);
		p = text.c_str();
		unsigned int shown = 0;
		if (!eat('[')) fail();
		while (!eat(']')) {
			unsigned int before[NAMES] = {},want[NAMES] = {},got[NAMES];
			std::vector<Access> ram0,ram1;
			std::string name;
			size_t cycles = 0;
			m.io.clear(); m.used = 0; m.wrong = false;
			if (!eat('{')) fail();
			while (!eat('}')) {
				const std::string k = str();
				if (k == "name") name = str();
				else if (k == "initial") state(before,ram0);
				else if (k == "final") state(want,ram1);
				else if (k == "cycles") cycles = count();
				else if (k == "ports") {
					eat('[');
					while (!eat(']')) { eat('['); const unsigned int a = num(),b = num(); const char d = str()[0]; eat(']'); m.io.push_back({a,b,d}); }
				}
				else skip();
			}
			for (const Access &a : ram0) m.mem[a.port] = (uint8_t)a.value;
			load(before);
			const unsigned int t = m.step();
			save(got);
			total++;
			std::string why;
			for (unsigned int i=0;i < NAMES;i++) if (got[i] != want[i]) { char s[80]; sprintf(s," %s %04x, not %04x",names[i],got[i],want[i]); why += s; }
			for (const Access &a : ram1) if (m.mem[a.port] != a.value) { why += " memory"; break; }
			if (m.wrong || m.used != m.io.size()) why += " ports";
			if (t != cycles) { char s[60]; sprintf(s," %u T states, not %u",t,(unsigned int)cycles); why += s; }
			if (!why.empty()) { bad++; if (shown++ < 1) printf("%s:%s\n",name.c_str(),why.c_str()); }
		}
	}
	printf("%lu tests, %lu wrong\n",total,bad);
	return bad ? 1 : 0;
}
