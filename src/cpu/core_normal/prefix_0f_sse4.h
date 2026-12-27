/* SSSE3, SSE4.1, SSE4.2 and CRC32: 0F 38 and 0F 3A, for all the interpreting cores. Included from prefix_0f_mmx.h for
 * each of the two, SSE4_MAP says which. What the instructions do is in sse4.cpp. */

	{
		if (!CPU_HasSSE4()) goto illegal_opcode;
		SSE4_Operand o;
		o.map = SSE4_MAP;
		o.op = MEDIA_OPCODE3();
		GetRM;
		MEDIA_ADDRESS ea = 0;
		if (rm < 0xc0) { GetEAa; ea = eaa; }
		o.imm = SSE4_MAP == 0x3A ? MEDIA_IMMEDIATE() : (uint8_t)0;
		o.wide = MEDIA_SIZE() == 8;
		const SSE4_Kind kind = SSE4_Decode(o,last_prefix,MEDIA_SIZE());
		const unsigned char reg = (rm >> 3) & 7;

		if (kind == SSE4_NONE || (kind == SSE4_LOAD && rm >= 0xc0)) goto illegal_opcode;
		if (kind == SSE4_CRC) {
			if (rm >= 0xc0) MEDIA_GET_E(o.value,o.size);
			else if (o.size == 1) o.value = LoadMb(ea);
			else if (o.size == 2) o.value = LoadMw(ea);
			else if (o.size == 4) o.value = LoadMd(ea);
			else o.value = LoadMq(ea);
			MEDIA_SET_G(SSE4_CRC32(MEDIA_G32(),o.value,o.size),4);
			break;
		}
		if (kind == SSE4_MMX) {
			if (MMX_CoprocessorException()) goto mmx_cr0_exception;
			MMX_ENTER();
			MMX_reg *dest = lookupRMregMM[rm];
			o.s.u64[0] = rm >= 0xc0 ? (uint64_t)reg_mmx[rm & 7]->q : (uint64_t)LoadMq(ea);
			o.s.u64[1] = 0;
			o.d.u64[0] = dest->q; o.d.u64[1] = 0;
			SSE4_Execute(o,kind);
			dest->q = o.d.u64[0];
			dest->fpu.e = 0xFFFF;
			break;
		}

		SSE_PROLOGUE();
		o.d = XMM_G(reg);
		if (kind == SSE4_TO) {
			SSE4_Execute(o,kind);
			if (rm >= 0xc0) MEDIA_SET_E(o.value,o.size == 8 ? 8 : 4);
			else if (o.size == 1) { SaveMb(ea,(uint8_t)o.value); }
			else if (o.size == 2) { SaveMw(ea,(uint16_t)o.value); }
			else if (o.size == 4) { SaveMd(ea,(uint32_t)o.value); }
			else { SaveMq(ea,o.value); }
			break;
		}
		if (kind == SSE4_FROM) {
			if (rm >= 0xc0) MEDIA_GET_E(o.value,o.size == 8 ? 8 : 4);
			else if (o.size == 1) o.value = LoadMb(ea);
			else if (o.size == 4) o.value = LoadMd(ea);
			else o.value = LoadMq(ea);
		}
		else if (rm >= 0xc0) o.s = XMM_E(rm & 7);
		else {
			if (o.size == 16 && kind != SSE4_UNALIGNED && !SSE_REQUIRE_ALIGNMENT(ea)) SSE_ALIGN_EXCEPTION();
			o.s.u64[1] = 0;
			if (o.size == 2) o.s.u64[0] = LoadMw(ea);
			else if (o.size == 4) o.s.u64[0] = LoadMd(ea);
			else o.s.u64[0] = LoadMq(ea);
			if (o.size == 16) o.s.u64[1] = LoadMq(ea + 8u);
			if (SSE4_MAP == 0x3A && o.op == 0x21) o.imm &= 0x3Fu; /* INSERTPS */
		}
		o.rax = MEDIA_LENGTH(RAX,reg_eax);
		o.rdx = MEDIA_LENGTH(RDX,reg_edx);
		if (SSE4_Execute(o,kind)) SSE_SIMD_EXCEPTION();
		if (o.has_ecx) MEDIA_SET_ECX(o.ecx);
		if (o.has_flags) MEDIA_SET_FLAGS(o.flags);
		else XMM_G(reg) = o.d;
		break;
	}
