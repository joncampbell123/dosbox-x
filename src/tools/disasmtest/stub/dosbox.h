/* What src/debug/debug_disasm.cpp needs, for disasmtest.cpp: this file stands for dosbox.h, cpu.h, logging.h,
 * paging.h and callback.h */
#ifndef DISASMTEST_STUB_H
#define DISASMTEST_STUB_H
#include <cstdint>
#define C_DEBUG 1
#define INLINE inline
typedef uintptr_t Bitu;
typedef uint32_t PhysPt;
enum { MP_NONE=0, MP_66, MP_F2, MP_F3 };
#define CPU_ARCHTYPE_8086			0x05
#define CPU_ARCHTYPE_80186			0x15
#define CPU_ARCHTYPE_V20			0x16
#define CPU_ARCHTYPE_V30 0x17
#define CPU_ARCHTYPE_286			0x25
#define CPU_ARCHTYPE_386			0x35
#define CPU_ARCHTYPE_486OLD			0x40
#define CPU_ARCHTYPE_PENTIUM4		0x6F
#define CPU_ARCHTYPE_COREI7		0x7D
extern unsigned char CPU_ArchitectureType;
extern uint32_t reg_flags;
static const bool CALLBACK_Int3Prefix = false;
static struct { bool enabled; } paging = { false };
static inline bool CPU_IsNEC(void) { return CPU_ArchitectureType == CPU_ARCHTYPE_V20 || CPU_ArchitectureType == CPU_ARCHTYPE_V30; }
static inline bool CPU_IsCoreI7(void) { return CPU_ArchitectureType == CPU_ARCHTYPE_COREI7; }
static inline bool CPU_HasSSE4(void) { return CPU_IsCoreI7(); }
static inline bool CPU_HasSSE2(void) { return CPU_ArchitectureType == CPU_ARCHTYPE_PENTIUM4 || CPU_IsCoreI7(); }
bool DEBUG_ReadByte(uint64_t address,uint8_t *val);	/* true = page fault */
Bitu DasmI386(char* buffer, PhysPt pc, uint32_t cur_ip, bool bit32);
Bitu DasmLong(char* buffer, uint64_t pc, uint64_t cur_ip);
#endif
