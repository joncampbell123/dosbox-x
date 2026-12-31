/* The debugger's disassembler (src/debug/debug_disasm.cpp) as a program, see README.md.
 * usage: disasmtest 8086|v20|8080|286|386|p3|p4|i7 16|32|64 < lines of hex bytes
 * Prints for each line the length and the text of the first instruction. */
#include "dosbox.h"
#include <cstdio>
#include <cstring>

unsigned char CPU_ArchitectureType = CPU_ARCHTYPE_PENTIUM4;
uint32_t reg_flags = 0x8000u;
static uint8_t mem[64];

bool DEBUG_ReadByte(uint64_t address,uint8_t *val) {
	*val = address < sizeof(mem) ? mem[address] : 0;
	return false;
}

int main(int argc,char **argv) {
	static const struct { const char *name; unsigned char type; } types[] = {
		{ "8086",0x05 }, { "v20",0x16 }, { "v30",0x17 }, { "8080",0x16 }, { "286",0x25 }, { "386",0x35 }, { "p3",0x6A }, { "p4",0x6F }, { "i7",0x7D } };
	char line[256],text[256];

	if (argc != 3) return 1;
	for (const auto &t : types)
		if (!strcmp(t.name,argv[1])) CPU_ArchitectureType = t.type;
	if (!strcmp(argv[1],"8080")) reg_flags = 0;
	while (fgets(line,sizeof(line),stdin)) {
		unsigned int b,n = 0;
		int used;
		memset(mem,0,sizeof(mem));
		for (const char *p = line;n < sizeof(mem) && sscanf(p,"%2x%n",&b,&used) == 1;p += used) mem[n++] = (uint8_t)b;
		const Bitu size = !strcmp(argv[2],"64") ? DasmLong(text,0,0x100) : DasmI386(text,0,0x100,!strcmp(argv[2],"32"));
		printf("%u %s\n",(unsigned int)size,text);
	}
	return 0;
}
