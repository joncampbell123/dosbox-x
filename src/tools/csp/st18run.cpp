/* st18run: runs a scenario on the C++ ST18932 core (src/hardware/sb16_csp.cpp) for st18cmp.py, which runs the
 * same scenario on the Python model (st18sim.py) and compares the output.
 *
 * Build: g++ -O2 -I../../../include -o st18run st18run.cpp ../../hardware/sb16_csp.cpp
 *
 * Scenario lines on stdin (numbers in hex):
 *   prog W...      load a program (rest zero), PC 0, stack empty; data RAM stays
 *   reset          clear registers and data RAM
 *   cond C V       external branch condition C (1-4, 0Ch-0Fh) reads V
 *   dma W...       words read at ERAM 800h/801h, in turn, repeating
 *   dmapos N       next DMA word index
 *   adc L R        words read at 806h/807h
 *   mail V         word read at 808h
 *   irq V          interrupt to vector V
 *   run            step until the idle loop (a branch to itself, empty stack)
 *   trace 0|1      print the state after every instruction
 * Output: "W addr val" for every write at 800h and up, "S ..." state lines when tracing, "I pc" at idle. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include "sb16_csp.h"

class Bus : public ST18932_Bus {
public:
	std::vector<uint16_t> dma;
	size_t dma_pos = 0;
	uint16_t adc_l = 0,adc_r = 0,mail = 0;
	bool cond[16] = {false};
	uint16_t ReadIO(uint16_t a) override {
		if (a == 0x800 || a == 0x801) {
			if (dma.empty()) return 0;
			return dma[dma_pos++ % dma.size()];
		}
		if (a == 0x806) return adc_l;
		if (a == 0x807) return adc_r;
		if (a == 0x808) return mail;
		return 0;
	}
	void WriteIO(uint16_t a,uint16_t v) override {
		printf("W %03x %04x\n",a,v);
	}
	bool ExtCond(unsigned int code) override {
		return cond[code & 15];
	}
};

static void state_line(const ST18932 &c) {
	const ST18932_State &s = c.s;
	printf("S %03x %08x %08x %08x %08x %04x %04x %04x",s.pc,s.A,s.B,s.D,s.P,s.T,s.M,s.N);
	for (int i=0;i < ST18_PTRS;i++) printf(" %03x",s.ptr[i]);
	printf(" ");
	for (int i=0;i < ST18_FLAGS;i++) printf("%u",s.flags[i]);
	printf(" %02x %u",s.S,s.F_count);
	for (int i=0;i < s.F_count;i++) printf(" %08x",s.F[i]);
	printf(" %u",s.stack_count);
	for (int i=0;i < s.stack_count;i++) printf(" %03x",s.stack[i]);
	if (s.loop_active) printf(" L%03x/%x/%x",s.loop_start,s.loop_len,s.loop_rep);
	printf("\n");
}

int main(void) {
	Bus bus;
	static ST18932_State st;
	ST18932 c(st,&bus);
	c.Reset();
	bool trace = false;
	char line[65536];
	while (fgets(line,sizeof(line),stdin)) {
		std::vector<unsigned long> v;
		char *save = NULL;
		char *cmd = strtok_r(line," \t\r\n",&save);
		if (!cmd) continue;
		for (char *t;(t = strtok_r(NULL," \t\r\n",&save)) != NULL;) v.push_back(strtoul(t,NULL,16));
		const std::string op = cmd;
		if (op == "prog") {
			memset(c.s.prog,0,sizeof(c.s.prog));
			for (size_t i=0;i < v.size() && i < 512;i++) c.s.prog[i] = (uint32_t)v[i];
			c.s.pc = 0;
			c.s.stack_count = 0;
		}
		else if (op == "reset") c.Reset();
		else if (op == "cond" && v.size() == 2) bus.cond[v[0] & 15] = v[1] != 0;
		else if (op == "dma") { bus.dma.assign(v.begin(),v.end()); bus.dma_pos = 0; }
		else if (op == "dmapos" && v.size() == 1) bus.dma_pos = v[0];
		else if (op == "adc" && v.size() == 2) { bus.adc_l = (uint16_t)v[0]; bus.adc_r = (uint16_t)v[1]; }
		else if (op == "mail" && v.size() == 1) bus.mail = (uint16_t)v[0];
		else if (op == "irq" && v.size() == 1) c.Interrupt((unsigned int)v[0]);
		else if (op == "trace" && v.size() == 1) trace = v[0] != 0;
		else if (op == "run") {
			unsigned long n = 0;
			for (;;) {
				c.Step();
				if (trace) state_line(c);
				if (c.AtIdle()) break;
				if (++n > 1000000) { printf("X stuck at %03x\n",c.s.pc); return 1; }
			}
			printf("I %03x %lu\n",c.s.pc,(unsigned long)c.s.unknown);
		}
		else { fprintf(stderr,"bad line: %s\n",cmd); return 2; }
	}
	return 0;
}
