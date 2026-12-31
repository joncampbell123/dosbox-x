#pragma once

// #define WEAK_EXCEPTIONS

#ifdef WEAK_EXCEPTIONS
static constexpr uint16_t sw_mask = FPUStatusWord::conditionMask;
#else
static constexpr uint16_t sw_mask = FPUStatusWord::conditionAndExceptionMask;
#endif

// The host's control word for a calculation: as the guest's, with all exceptions masked but overflow and underflow. If the
// guest does not mask these, the host gives the result that it has to get then, with another exponent. Precision does not
// change the result. The operands were checked for the other ones before.
static inline uint16_t FPUD_ControlWord()
{
#if !defined(WEAK_EXCEPTIONS)
	if ((fpu.cw.reg & (FPU_EX_OVERFLOW | FPU_EX_UNDERFLOW)) != (FPU_EX_OVERFLOW | FPU_EX_UNDERFLOW)) {
		// flags of earlier calculations in the host would be exceptions as soon as they are not masked
#if defined (_MSC_VER)
		__asm fnclex
#else
		__asm__ volatile ("fnclex");
#endif
	}
	return static_cast<uint16_t>(fpu.cw.reg | FPU_EX_INVALID | FPU_EX_DENORMAL | FPU_EX_ZERODIVIDE | FPU_EX_PRECISION);
#else
	return fpu.cw.allMasked();
#endif
}

// The transcendental functions round as the guest's control word says. For the time that an object of this exists the
// host has that control word.
class FPUD_GuestControlWord {
public:
	FPUD_GuestControlWord() {
		const uint16_t guest = FPUD_ControlWord();
		uint16_t host;
#if defined (_MSC_VER)
		__asm fnstcw host
		__asm fldcw guest
#else
		__asm__ volatile ("fnstcw %0\n fldcw %1" : "=m" (host) : "m" (guest));
#endif
		saved = host;
	}
	~FPUD_GuestControlWord() {
		const uint16_t host = saved;
#if defined (_MSC_VER)
		__asm fldcw host
#else
		__asm__ volatile ("fldcw %0" : : "m" (host));
#endif
	}
private:
	FPUD_GuestControlWord(const FPUD_GuestControlWord&);
	uint16_t saved;
};

#if defined (_MSC_VER)

// NTS: Do not use EBX here. In a function that has a variable with an alignment of 16 (FPU_Reg_80), the compiler
//      keeps the stack pointer of the caller in EBX, and the function returns to a wrong address if it is changed.
//      EAX, ECX and EDX are free.

#ifdef WEAK_EXCEPTIONS
#define clx
#else
#define clx fclex
#endif

// An exception that is not masked (FPUD_ControlWord()) would come at the next instruction that waits: the result is stored
// without it. The guest gets it by the status word that was read before.
#define FPUD_CLEAR_PENDING                                  \
        __asm    test     new_sw, 80h                      \
        __asm    jz       no_exception_pending             \
        __asm    fnclex                                    \
        __asm    no_exception_pending:

// handles fsin,fcos,f2xm1,fchs,fabs
#define FPUD_TRIG(op)                                      \
        uint16_t new_sw;                                   \
        uint32_t top = TOP;                                \
        __asm {                                            \
        __asm    mov     eax, top                          \
        __asm    shl     eax, 4                            \
        __asm    fld     TBYTE PTR fpu.p_regs[eax].m1      \
        __asm    clx                                       \
        __asm    op                                        \
        __asm    fnstsw  new_sw                            \
        FPUD_CLEAR_PENDING \
        __asm    fstp    TBYTE PTR fpu.p_regs[eax].m1      \
        }                                                  \
        fpu.sw = (new_sw & sw_mask) |                      \
                 (fpu.sw & ~FPUStatusWord::conditionMask);

// handles fsincos
#define FPUD_SINCOS()                                                           \
        uint16_t new_sw;                                                        \
        uint32_t top = TOP;                                                     \
        __asm {                                                                 \
        __asm    mov      eax, top                                              \
        __asm    mov      edx, eax                                              \
        __asm    dec      edx                                                   \
        __asm    and      edx, 7                                                \
        __asm    shl      eax, 4                                                \
        __asm    shl      edx, 4                                                \
        __asm    fld      TBYTE PTR fpu.p_regs[eax].m1                          \
        __asm    clx                                                            \
        __asm    fsincos                                                        \
        __asm    fnstsw   new_sw                                                \
        FPUD_CLEAR_PENDING \
        __asm    mov      cx, new_sw                                            \
        __asm    and      ch, 0x04                                              \
        __asm    jnz      argument_too_large1                                   \
        __asm    fstp     TBYTE PTR fpu.p_regs[edx].m1                          \
        __asm    fstp     TBYTE PTR fpu.p_regs[eax].m1                          \
        __asm    jmp      end_sincos                                            \
        __asm    argument_too_large1:                                           \
        __asm    fstp     st(0)                                                 \
        __asm    end_sincos:                                                    \
        }                                                                       \
        fpu.sw = (new_sw & sw_mask) | (fpu.sw & ~FPUStatusWord::conditionMask);

// handles fptan
#define FPUD_PTAN()                                         \
        uint16_t new_sw;                                    \
        uint32_t top = TOP;                                 \
        __asm {                                             \
        __asm    mov      eax, top                          \
        __asm    mov      edx, eax                          \
        __asm    dec      edx                               \
        __asm    and      edx, 7                            \
        __asm    shl      eax, 4                            \
        __asm    shl      edx, 4                            \
        __asm    fld      TBYTE PTR fpu.p_regs[eax].m1      \
        __asm    clx                                        \
        __asm    fptan                                      \
        __asm    fnstsw   new_sw                            \
        FPUD_CLEAR_PENDING \
        __asm    mov      cx, new_sw                        \
        __asm    and      ch, 0x04                          \
        __asm    jnz      argument_too_large2               \
        __asm    fstp     TBYTE PTR fpu.p_regs[edx].m1      \
        __asm    fstp     TBYTE PTR fpu.p_regs[eax].m1      \
        __asm    jmp      end_ptan                          \
        __asm    argument_too_large2:                       \
        __asm    fstp     st(0)                             \
        __asm    end_ptan:                                  \
        }                                                   \
        fpu.sw = (new_sw & sw_mask) |                       \
                 (fpu.sw & ~FPUStatusWord::conditionMask);

// handles fxtract
#ifdef WEAK_EXCEPTIONS
#define FPUD_XTRACT                                      \
        uint32_t top = TOP;                              \
        __asm {                                          \
        __asm    mov      eax, top                       \
        __asm    mov      edx, eax                       \
        __asm    dec      edx                            \
        __asm    and      edx, 7                         \
        __asm    shl      eax, 4                         \
        __asm    shl      edx, 4                         \
        __asm    fld      TBYTE PTR fpu.p_regs[eax].m1   \
        __asm    fxtract                                 \
        __asm    fstp     TBYTE PTR fpu.p_regs[edx].m1   \
        __asm    fstp     TBYTE PTR fpu.p_regs[eax].m1   \
        }
#else
#define FPUD_XTRACT                                                    \
        uint16_t new_sw;                                               \
        uint32_t top = TOP;                                            \
        __asm {                                                        \
        __asm    mov      eax, top                                     \
        __asm    mov      edx, eax                                     \
        __asm    dec      edx                                          \
        __asm    and      edx, 7                                       \
        __asm    shl      eax, 4                                       \
        __asm    shl      edx, 4                                       \
        __asm    fld      TBYTE PTR fpu.p_regs[eax].m1                 \
        __asm    fclex                                                 \
        __asm    fxtract                                               \
        __asm    fnstsw   new_sw                                       \
        __asm    fstp     TBYTE PTR fpu.p_regs[edx].m1                 \
        __asm    fstp     TBYTE PTR fpu.p_regs[eax].m1                 \
        }                                                              \
        fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
                 (fpu.sw & ~FPUStatusWord::conditionMask);
#endif

// handles fadd,fmul,fsub,fsubr
#ifdef WEAK_EXCEPTIONS
#define FPUD_ARITH1(op)						\
		uint16_t save_cw,cw_masked=fpu.cw.allMasked();						\
		__asm {								\
		__asm	fnstcw	save_cw				\
		__asm	mov		eax, op1			\
		__asm	shl		eax, 4				\
		__asm	fldcw	cw_masked           \
		__asm	mov		edx, op2			\
		__asm	shl		edx, 4				\
		__asm	fld		TBYTE PTR fpu.p_regs[eax].m1	\
		__asm	fld		TBYTE PTR fpu.p_regs[edx].m1	\
		__asm	op		st(1), st(0)		\
		__asm	fstp	TBYTE PTR fpu.p_regs[eax].m1	 \
		__asm	fldcw	save_cw				\
		}
#else
#define FPUD_ARITH1(op)						\
		uint16_t new_sw,save_cw,cw_masked=FPUD_ControlWord();				\
		__asm {								\
		__asm	fnstcw	save_cw				\
		__asm	fldcw	cw_masked			\
		__asm	mov		eax, op1			\
		__asm	shl		eax, 4				\
		__asm	mov		edx, op2			\
		__asm	shl		edx, 4				\
		__asm	fld		TBYTE PTR fpu.p_regs[eax].m1	\
		__asm	fld		TBYTE PTR fpu.p_regs[edx].m1	\
		__asm	clx							\
		__asm	op		st(1), st(0)		\
		__asm	fnstsw	new_sw				\
		FPUD_CLEAR_PENDING \
		__asm	fstp	TBYTE PTR fpu.p_regs[eax].m1	 \
		__asm	fldcw	save_cw				\
		}									\
		fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
		         (fpu.sw & ~FPUStatusWord::conditionMask);
#endif

// handles fsqrt,frndint
#ifdef WEAK_EXCEPTIONS
#define FPUD_ARITH2(op)                                   \
        uint16_t save_cw,cw_masked=fpu.cw.allMasked();    \
        uint32_t top = TOP;                               \
        __asm {                                           \
        __asm    fnstcw  save_cw                          \
        __asm    mov     eax, top                         \
        __asm    fldcw   cw_masked                        \
        __asm    shl     eax, 4                           \
        __asm    fld     TBYTE PTR fpu.p_regs[eax].m1     \
        __asm    op                                       \
        __asm    fstp    TBYTE PTR fpu.p_regs[eax].m1     \
        __asm    fldcw   save_cw                          \
        }
#else
#define FPUD_ARITH2(op)                                                \
        uint16_t new_sw,save_cw,cw_masked=FPUD_ControlWord();          \
        uint32_t top = TOP;                                            \
        __asm {                                                        \
        __asm    fnstcw   save_cw                                      \
        __asm    fldcw    cw_masked                                    \
        __asm    mov      eax, top                                     \
        __asm    shl      eax, 4                                       \
        __asm    fld      TBYTE PTR fpu.p_regs[eax].m1                 \
        __asm    clx                                                   \
        __asm    op                                                    \
        __asm    fnstsw   new_sw                                       \
        FPUD_CLEAR_PENDING \
        __asm    fstp     TBYTE PTR fpu.p_regs[eax].m1                 \
        __asm    fldcw    save_cw                                      \
        }                                                              \
        fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
                 (fpu.sw & ~FPUStatusWord::conditionMask);
#endif

// handles fdiv,fdivr
// (This is identical to FPUD_ARITH1 but without a WEAK_EXCEPTIONS variant)
#define FPUD_ARITH3(op)						\
		uint16_t new_sw,save_cw,cw_masked=FPUD_ControlWord();				\
		__asm {								\
		__asm	fnstcw	save_cw				\
		__asm	fldcw	cw_masked			\
		__asm	mov		eax, op1			\
		__asm	shl		eax, 4				\
		__asm	mov		edx, op2			\
		__asm	shl		edx, 4				\
		__asm	fld		TBYTE PTR fpu.p_regs[eax].m1	\
		__asm	fld		TBYTE PTR fpu.p_regs[edx].m1	\
		__asm	fclex						\
		__asm	op		st(1), st(0)		\
		__asm	fnstsw	new_sw				\
		FPUD_CLEAR_PENDING \
		__asm	fstp	TBYTE PTR fpu.p_regs[eax].m1	 \
		__asm	fldcw	save_cw				\
		}									\
		fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
		         (fpu.sw & ~FPUStatusWord::conditionMask);

// handles fprem,fprem1,fscale
#define FPUD_REMAINDER(op)                                         \
    uint16_t new_sw, save_cw, cw_masked = FPUD_ControlWord();      \
    uint32_t top = TOP;                                            \
    __asm {                                                        \
    __asm   fnstcw  save_cw                                        \
    __asm   fldcw   cw_masked                                      \
    __asm   mov     eax, top                                       \
    __asm   mov     edx, eax                                       \
    __asm   inc     edx                                            \
    __asm   and     edx, 7                                         \
    __asm   shl     edx, 4                                         \
    __asm   shl     eax, 4                                         \
    __asm   fld     TBYTE PTR fpu.p_regs[edx].m1                   \
    __asm   fld     TBYTE PTR fpu.p_regs[eax].m1                   \
    __asm   fclex                                                  \
    __asm   op                                                     \
    __asm   fnstsw  new_sw                                         \
    FPUD_CLEAR_PENDING \
    __asm   fstp    TBYTE PTR fpu.p_regs[eax].m1                   \
    __asm   fstp    st(0)                                          \
    __asm   fldcw   save_cw                                        \
    }                                                              \
    fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
                 (fpu.sw & ~FPUStatusWord::conditionMask);

// handles fcom,fucom
#define FPUD_COMPARE(op)			\
		uint16_t new_sw;				\
		__asm {						\
		__asm	mov		edx, op2	\
		__asm	mov		eax, op1	\
		__asm	shl		edx, 4		\
		__asm	shl		eax, 4		\
		__asm	fld		TBYTE PTR fpu.p_regs[edx].m1	\
		__asm	fld		TBYTE PTR fpu.p_regs[eax].m1	\
		__asm	clx					\
		__asm	op					\
		__asm	fnstsw	new_sw		\
		}							\
		fpu.sw = (new_sw & sw_mask) | \
		         (fpu.sw & ~FPUStatusWord::conditionMask);

// handles fpatan,fyl2xp1
#ifdef WEAK_EXCEPTIONS
#define FPUD_WITH_POP(op)                               \
        uint32_t top = TOP;                             \
        __asm {                                         \
        __asm    mov    eax, top                        \
        __asm    mov    edx, eax                        \
        __asm    inc    edx                             \
        __asm    and    edx, 7                          \
        __asm    shl    edx, 4                          \
        __asm    shl    eax, 4                          \
        __asm    fld    TBYTE PTR fpu.p_regs[edx].m1    \
        __asm    fld    TBYTE PTR fpu.p_regs[eax].m1    \
        __asm    op                                     \
        __asm    fstp   TBYTE PTR fpu.p_regs[edx].m1    \
        }                            \
        FPU_FPOP();
#else
#define FPUD_WITH_POP(op)                                              \
        uint16_t new_sw;                                               \
        uint32_t top = TOP;                                            \
        __asm {                                                        \
        __asm    mov      eax, top                                     \
        __asm    mov      edx, eax                                     \
        __asm    inc      edx                                          \
        __asm    and      edx, 7                                       \
        __asm    shl      edx, 4                                       \
        __asm    shl      eax, 4                                       \
        __asm    fld      TBYTE PTR fpu.p_regs[edx].m1                 \
        __asm    fld      TBYTE PTR fpu.p_regs[eax].m1                 \
        __asm    fclex                                                 \
        __asm    op                                                    \
        __asm    fnstsw   new_sw                                       \
        FPUD_CLEAR_PENDING \
        __asm    fstp     TBYTE PTR fpu.p_regs[edx].m1                 \
        }                                                              \
        fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
                 (fpu.sw & ~FPUStatusWord::conditionMask);             \
        (void)fpu_detail::CheckException(); /* FPU_FPOP() needs it */ \
        FPU_FPOP();
#endif

// handles fyl2x
#ifdef WEAK_EXCEPTIONS
#define FPUD_FYL2X(op)                                  \
        uint32_t top = TOP;                             \
        __asm {                                         \
        __asm    mov    eax, top                        \
        __asm    mov    edx, eax                        \
        __asm    inc    edx                             \
        __asm    and    edx, 7                          \
        __asm    shl    edx, 4                          \
        __asm    shl    eax, 4                          \
        __asm    fld    TBYTE PTR fpu.p_regs[edx].m1    \
        __asm    fld    TBYTE PTR fpu.p_regs[eax].m1    \
        __asm    op                                     \
        __asm    fstp   TBYTE PTR fpu.p_regs[edx].m1    \
        }                                               \
        FPU_FPOP();
#else
#define FPUD_FYL2X(op)                                                 \
        uint16_t new_sw;                                               \
        uint32_t top = TOP;                                            \
        __asm {                                                        \
        __asm    mov     eax, top                                      \
        __asm    mov     edx, eax                                      \
        __asm    inc     edx                                           \
        __asm    and     edx, 7                                        \
        __asm    shl     edx, 4                                        \
        __asm    shl     eax, 4                                        \
        __asm    fld     TBYTE PTR fpu.p_regs[edx].m1                  \
        __asm    fld     TBYTE PTR fpu.p_regs[eax].m1                  \
        __asm    fclex                                                 \
        __asm    op                                                    \
        __asm    fnstsw  new_sw                                        \
        FPUD_CLEAR_PENDING \
        __asm    fstp    TBYTE PTR fpu.p_regs[edx].m1                  \
        }                                                              \
        fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
                 (fpu.sw & ~FPUStatusWord::conditionMask);             \
        (void)fpu_detail::CheckException(); /* FPU_FPOP() needs it */ \
        FPU_FPOP();
#endif

#else

// !defined _MSC_VER

#ifdef WEAK_EXCEPTIONS
#define clx
#else
#define clx "fclex"
#endif

// An exception that is not masked (FPUD_ControlWord()) would come at the next instruction that waits: the result is stored
// without it. The guest gets it by the status word that was read before.
#define FPUD_CLEAR_PENDING(sw) "testb $0x80, %b" sw "\n jz 9f\n fnclex\n 9:\n"

// handles fsin,fcos,f2xm1,fchs,fabs
#define FPUD_TRIG(op)						\
		uint16_t new_sw;						\
		__asm__ volatile (					\
			"fldt		%1				\n"	\
			clx" 						\n"	\
			#op" 						\n"	\
			"fnstsw		%0				\n"	\
			FPUD_CLEAR_PENDING("0")\
			"fstpt		%1				"	\
			:	"=&am" (new_sw), "+m" (fpu.p_regs[TOP])		\
		);									\
		fpu.sw = (new_sw & sw_mask) |       \
		         (fpu.sw & ~FPUStatusWord::conditionMask);

// handles fsincos
#define FPUD_SINCOS()					\
		uint16_t new_sw;						\
		__asm__ volatile (					\
			"fldt		%1				\n"	\
			clx" 						\n"	\
			"fsincos					\n"	\
			"fnstsw		%0				\n"	\
			FPUD_CLEAR_PENDING("0")\
			"fstpt		%2				\n"	\
			"movw		%0, %%ax		\n"	\
			"sahf						\n"	\
			"jp			1f				\n"	\
			"fstpt		%1				\n"	\
			"1:							"	\
			:	"=m" (new_sw), "+m" (fpu.p_regs[TOP]),	\
				"=m" (fpu.p_regs[(TOP-1)&7])			\
			:								\
			:	"ax", "cc"					\
		);									\
		fpu.sw = (new_sw & sw_mask) | \
		         (fpu.sw & ~FPUStatusWord::conditionMask);

// handles fptan
#define FPUD_PTAN()						\
		uint16_t new_sw;						\
		__asm__ volatile (					\
			"fldt		%1				\n"	\
			clx" 						\n"	\
			"fptan 						\n"	\
			"fnstsw		%0				\n"	\
			FPUD_CLEAR_PENDING("0")\
			"fstpt		%2				\n"	\
			"movw		%0, %%ax		\n"	\
			"sahf						\n"	\
			"jp			1f				\n"	\
			"fstpt		%1				\n"	\
			"1:							"	\
			:	"=m" (new_sw), "+m" (fpu.p_regs[TOP]),	\
				"=m" (fpu.p_regs[(TOP-1)&7])			\
			:								\
			:	"ax", "cc"					\
		);									\
		fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
		         (fpu.sw & ~FPUStatusWord::conditionMask);

// handles fxtract
#ifdef WEAK_EXCEPTIONS
#define FPUD_XTRACT						\
		__asm__ volatile (					\
			"fldt		%0				\n"	\
			"fxtract					\n"	\
			"fstpt		%1				\n"	\
			"fstpt		%0				"	\
			:	"+m" (fpu.p_regs[TOP]), "=m" (fpu.p_regs[(TOP-1)&7])	\
		);
#else
#define FPUD_XTRACT						\
		uint16_t new_sw;						\
		__asm__ volatile (					\
			"fldt		%1				\n"	\
			"fclex						\n"	\
			"fxtract					\n"	\
			"fnstsw		%0				\n"	\
			"fstpt		%2				\n"	\
			"fstpt		%1				"	\
			:	"=&am" (new_sw), "+m" (fpu.p_regs[TOP]),	\
				"=m" (fpu.p_regs[(TOP-1)&7])			\
		);									\
        fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
                 (fpu.sw & ~FPUStatusWord::conditionMask);
#endif

// handles fadd,fmul,fsub,fsubr
#ifdef WEAK_EXCEPTIONS
#define FPUD_ARITH1(op)						\
		uint16_t save_cw,cw_masked=fpu.cw.allMasked();						\
		__asm__ volatile (					\
			"fnstcw		%0				\n"	\
			"fldcw		%3				\n"	\
			"fldt		%2				\n"	\
			"fldt		%1				\n"	\
			#op"						\n"	\
			"fstpt		%1				\n"	\
			"fldcw		%0				"	\
			:	"=m" (save_cw), "+m" (fpu.p_regs[op1])				\
			:	"m" (fpu.p_regs[op2]), "m" (cw_masked)		\
		);
#else
#define FPUD_ARITH1(op)						\
		uint16_t new_sw,save_cw,cw_masked=FPUD_ControlWord();				\
		__asm__ volatile (					\
			"fnstcw		%1				\n"	\
			"fldcw		%4				\n"	\
			"fldt		%3				\n"	\
			"fldt		%2				\n"	\
			"fclex 						\n"	\
			#op"						\n"	\
			"fnstsw		%0				\n"	\
			FPUD_CLEAR_PENDING("0")\
			"fstpt		%2				\n"	\
			"fldcw		%1				"	\
			:	"=&am" (new_sw), "=m" (save_cw), "+m" (fpu.p_regs[op1])	\
			:	"m" (fpu.p_regs[op2]), "m" (cw_masked)		\
		);									\
		fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
		         (fpu.sw & ~FPUStatusWord::conditionMask);
#endif

// handles fsqrt,frndint
#ifdef WEAK_EXCEPTIONS
#define FPUD_ARITH2(op)						\
		uint16_t save_cw,cw_masked=fpu.cw.allMasked();						\
		__asm__ volatile (					\
			"fnstcw		%0				\n"	\
			"fldcw		%2				\n"	\
			"fldt		%1				\n"	\
			#op" 						\n"	\
			"fstpt		%1				\n"	\
			"fldcw		%0				"	\
			:	"=m" (save_cw), "+m" (fpu.p_regs[TOP])		\
			:	"m" (cw_masked)		\
		);
#else
#define FPUD_ARITH2(op)						\
		uint16_t new_sw,save_cw,cw_masked=FPUD_ControlWord();				\
		__asm__ volatile (					\
			"fnstcw		%1				\n"	\
			"fldcw		%3				\n"	\
			"fldt		%2				\n"	\
			"fclex 						\n"	\
			#op" 						\n"	\
			"fnstsw		%0				\n"	\
			FPUD_CLEAR_PENDING("0")\
			"fstpt		%2				\n"	\
			"fldcw		%1				"	\
			:	"=&am" (new_sw), "=m" (save_cw), "+m" (fpu.p_regs[TOP])	\
			:	"m" (cw_masked)		\
		);										\
		fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
		         (fpu.sw & ~FPUStatusWord::conditionMask);
#endif

// handles fdiv,fdivr
// (This is identical to FPUD_ARITH1 but without a WEAK_EXCEPTIONS variant)
#define FPUD_ARITH3(op)						\
		uint16_t new_sw,save_cw,cw_masked=FPUD_ControlWord();				\
		__asm__ volatile (					\
			"fnstcw		%1				\n"	\
			"fldcw		%4				\n"	\
			"fldt		%3				\n"	\
			"fldt		%2				\n"	\
			"fclex 						\n"	\
			#op"						\n"	\
			"fnstsw		%0				\n"	\
			FPUD_CLEAR_PENDING("0")\
			"fstpt		%2				\n"	\
			"fldcw		%1				"	\
			:	"=&am" (new_sw), "=m" (save_cw), "+m" (fpu.p_regs[op1])	\
			:	"m" (fpu.p_regs[op2]), "m" (cw_masked)		\
		);									\
		fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
		         (fpu.sw & ~FPUStatusWord::conditionMask);

// handles fprem,fprem1,fscale
#define FPUD_REMAINDER(op)                                         \
    uint16_t new_sw, save_cw, cw_masked = FPUD_ControlWord();      \
    __asm__ volatile (                                             \
        "fnstcw     %1              \n"                            \
        "fldcw      %4              \n"                            \
        "fldt       %3              \n"                            \
        "fldt       %2              \n"                            \
        "fclex                      \n"                            \
        #op"                        \n"                            \
        "fnstsw     %0              \n"                            \
        FPUD_CLEAR_PENDING("0")\
        "fstpt      %2              \n"                            \
        "fstp       %%st(0)         \n"                            \
        "fldcw      %1                "                            \
        : "=&am" (new_sw), "=m" (save_cw), "+m" (fpu.p_regs[TOP])  \
        : "m" (fpu.p_regs[(TOP+1)&7]), "m" (cw_masked)             \
    );                                                             \
    fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
                 (fpu.sw & ~FPUStatusWord::conditionMask);

// handles fcom,fucom
#define FPUD_COMPARE(op)					\
		uint16_t new_sw;						\
		__asm__ volatile (					\
			"fldt		%2				\n"	\
			"fldt		%1				\n"	\
			clx" 						\n"	\
			#op" 						\n"	\
			"fnstsw		%0				"	\
			:	"=&am" (new_sw)				\
			:	"m" (fpu.p_regs[op1]), "m" (fpu.p_regs[op2])	\
		);									\
		fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
		         (fpu.sw & ~FPUStatusWord::conditionMask);

// handles fpatan,fyl2xp1
#ifdef WEAK_EXCEPTIONS
#define FPUD_WITH_POP(op)					\
		__asm__ volatile (					\
			"fldt		%0				\n"	\
			"fldt		%1				\n"	\
			#op" 						\n"	\
			"fstpt		%0				\n"	\
			:	"+m" (fpu.p_regs[(TOP+1)&7])	\
			:	"m" (fpu.p_regs[TOP])		\
		);									\
		FPU_FPOP();
#else
#define FPUD_WITH_POP(op)					\
		uint16_t new_sw;						\
		__asm__ volatile (					\
			"fldt		%1				\n"	\
			"fldt		%2				\n"	\
			"fclex						\n"	\
			#op" 						\n"	\
			"fnstsw		%0				\n"	\
			FPUD_CLEAR_PENDING("0")\
			"fstpt		%1				\n"	\
			:	"=&am" (new_sw), "+m" (fpu.p_regs[(TOP+1)&7])		\
			:	"m" (fpu.p_regs[TOP])		\
		);									\
		fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
		         (fpu.sw & ~FPUStatusWord::conditionMask);             \
		(void)fpu_detail::CheckException(); /* FPU_FPOP() needs it */ \
		FPU_FPOP();
#endif

// handles fyl2x
#ifdef WEAK_EXCEPTIONS
#define FPUD_FYL2X(op)						\
		__asm__ volatile (					\
			"fldt		%0				\n"	\
			"fldt		%1				\n"	\
			#op" 						\n"	\
			"fstpt		%0				\n"	\
			:	"+m" (fpu.p_regs[(TOP+1)&7])	\
			:	"m" (fpu.p_regs[TOP]) 		\
		);									\
		FPU_FPOP();
#else
#define FPUD_FYL2X(op)						\
		uint16_t new_sw;						\
		__asm__ volatile (					\
			"fldt		%1				\n"	\
			"fldt		%2				\n"	\
			"fclex						\n"	\
			#op" 						\n"	\
			"fnstsw		%0				\n"	\
			FPUD_CLEAR_PENDING("0")\
			"fstpt		%1				\n"	\
			:	"=&am" (new_sw), "+m" (fpu.p_regs[(TOP+1)&7])		\
			:	"m" (fpu.p_regs[TOP]) 		\
		);									\
		fpu.sw = (new_sw & FPUStatusWord::conditionAndExceptionMask) | \
		         (fpu.sw & ~FPUStatusWord::conditionMask);             \
		(void)fpu_detail::CheckException(); /* FPU_FPOP() needs it */ \
		FPU_FPOP();
#endif

#endif
