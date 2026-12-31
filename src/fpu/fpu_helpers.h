#ifndef DOSBOX_FPU_HELPERS_H
#define DOSBOX_FPU_HELPERS_H

#include <cmath>
#include <limits>

#include "fpu_soft80.h"

/* The host has no x87 and its long double is not the 80-bit format of one (ARMv8, for example): the registers hold a
 * double or an 80-bit value (fpu.use80), and the arithmetic uses the host's doubles or, with "fpu precision=extended",
 * the 80-bit arithmetic in software of fpu_soft80.cpp. */
#if !defined(HAS_LONG_DOUBLE) && !C_FPU_X86
#define FPU_HOST_DOUBLE 1
#endif

namespace fpu_detail {

#ifdef FPU_HOST_DOUBLE
extern bool extended_precision;
// register op as an operand of the arithmetic in software
soft80::Value SoftValue(int op);
/* If add, subtract, multiply, divide and square root have to be done in software: also with "fpu precision=double" when
 * the guest does not round to nearest. Programs do that for ceil() and floor(), and count on the direction. To change the
 * rounding direction of the host for each operation is slower (Apple M1), and the rest of the emulator needs nearest. */
inline bool SoftArithmetic()
{
    return extended_precision || fpu.cw.roundMode() != FPUControlWord::RoundMode::Nearest;
}
#endif

enum class InputClass {
    Unsupported,
    NaN,
    Normal,
    Infinity,
    Zero,
    Denormal,
};

enum class RemainderMode {
    Truncate,
    Nearest,
};

bool IsRealMode();
bool UsesPacked16BitRealEnvironment();
void SetStatusFromHostExceptions();
void ClearHostExceptions();

// a host result whose operation raised nothing the status word does not record, given that it
// records PE (inexact): finite and normal, past the smallest normal number (tininess)
template <typename T> inline bool HostResultRaisesNothingNew(const T r)
{
    return std::isfinite(r) && std::fabs(r) > std::numeric_limits<T>::min();
}
uint16_t GetTag();
InputClass ClassifyInput(int op);
void SetQNaN(int pos);
void SetInfinity(int pos, bool negative);
bool InputIsInfinity(int op);
bool InputIsNegative(int op);
bool InputIsNaN(int op);
bool InputIsZero(int op);
// FPREM and FPREM1 have nothing to calculate
bool RemainderIsDividend(int dividend, int divisor);
bool CheckInputDenormals(int op);
bool CheckInputDenormals(int op1, int op2);
bool CheckInputs(int op);
bool CheckInputs(int op1, int op2, bool propagate_nan = true);
void PartialRemainder(double& dividend, double divisor, RemainderMode mode);
#ifdef HAS_LONG_DOUBLE
void PartialRemainder(long double& dividend,
                      long double divisor,
                      RemainderMode mode);
#endif
void RaiseLoadExceptions(bool denormal, bool signaling_nan);
bool Compare(int op1, int op2, bool ordered);
void CompareToCpuFlags(int op1, int op2, bool ordered);


// what CheckException does when an exception is unmasked: ES, B, the IRQ; returns true
bool RaiseUnmaskedException();
// FNCLEX, FNINIT or a status word from memory: the exception that raised IRQ 13 is gone
void LowerIRQ();
// the whole state is another one now (a save state, or what the guest did under KVM)
void StateReplaced();
// after the masks or the flags have changed: ES, B and, without CR0.NE, IRQ 13 say whether an exception is pending now
void UpdateSummary();
// The last store of a float or integer to memory that raised something stopped at it: nothing is written, and nothing popped
extern bool store_stopped;
// Without CR0.NE: the exception is from the instruction that runs now, not from an earlier one that the program ignores
extern bool exception_new;
// For these stores: raises what the conversion found. true: an exception that is not masked stops it. Precision does not
bool StoreStops(unsigned int exceptions);
// an unmasked exception flag is set: ES, B and the FPU IRQ (without CR0.NE); true then
inline bool CheckException()
{
    if (((fpu.sw.reg & ~fpu.cw.reg) & FPUStatusWord::exceptionMask) == 0) return false;
    return RaiseUnmaskedException();
}

// the stack fault (IE, SF) of an empty register pos, which becomes a QNaN: false
bool StackFault(int pos);
inline bool StackValid(int pos)
{
    return fpu.regvalid[pos] || StackFault(pos);
}

/* Both operands of an arithmetic instruction are valid host doubles (use80 false: no long
 * double) that are finite and not subnormal, the memory operand (8) not from a denormal either:
 * CheckInputs and CheckInputDenormals find nothing, no input is an infinity. With nonzero, that
 * register is not zero either. Always false with an 80-bit host format. */
inline bool InputsOrdinary(int op1, int op2, int nonzero = -1)
{
#ifdef FPU_HOST_DOUBLE
    if (!fpu.regvalid[op1] || !fpu.regvalid[op2] || fpu.use80[op1] || fpu.use80[op2]) return false;
    if (op2 == 8 && fpu.ea_denormal) return false;
    const auto ordinary = [](uint64_t raw) {
        const auto exponent = (raw >> 52) & 0x7FFU;
        return exponent != 0x7FFU && (exponent != 0 || (raw << 1) == 0);
    };
    if (!ordinary(fpu.regs[op1].raw) || !ordinary(fpu.regs[op2].raw)) return false;
    return nonzero < 0 || (fpu.regs[nonzero].raw << 1) != 0;
#else
    (void)op1;
    (void)op2;
    (void)nonzero;
    return false;
#endif
}

} // namespace fpu_detail

/* dst = expr (an add, subtract, multiply or divide of two host values) with the status word's
 * exceptions from the host flags. Reading or writing the host flags (FPSR on ARM64) waits for the
 * floating point operations in flight, so when PE is already set and the result is finite and
 * normal (fpu_detail::HostResultRaisesNothingNew: no invalid, divide by zero, overflow or
 * underflow), the result is kept as it is; else expr is done again between clearing and reading
 * the host flags. dst is not written before that, so expr sees the same operands. */
#define FPU_HOST_OP(dst, expr) do { \
        if (fpu.sw.PE) { \
            const auto fpu_host_op_r = (expr); \
            if (fpu_detail::HostResultRaisesNothingNew(fpu_host_op_r)) { (dst) = fpu_host_op_r; break; } \
        } \
        fpu_detail::ClearHostExceptions(); \
        (dst) = (expr); \
        fpu_detail::SetStatusFromHostExceptions(); \
    } while (0)

#endif
