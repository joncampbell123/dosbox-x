#include "dosbox.h"
#if C_FPU

#include <cfenv>
#include <cstdint>
#include <cmath>

#include "cpu.h"
#include "cpu/lazyflags.h"
#include "fpu.h"
#include "fpu_float80.h"
#include "fpu_helpers.h"
#include "fpu_state.h"
#include "fpu_types.h"
#include "mem.h"
#include "pic.h"
#if C_FPU_X86
#include "fpu_x86_assembly.h"
#endif

namespace fpu_detail {

namespace {

constexpr Bitu fpu_irq = 13;

template <typename T>
InputClass Classify(const T& input)
{
    if (IsZero(input))      return InputClass::Zero;
    if (IsSubnormal(input)) return InputClass::Denormal;
    if (IsInfinity(input))  return InputClass::Infinity;
    if (IsNaN(input))       return InputClass::NaN;
    if (IsNormal(input))    return InputClass::Normal;
    return InputClass::Unsupported;
}

bool InputIsSignalingNaN(int op)
{
#if C_FPU_X86 || defined(HAS_LONG_DOUBLE)
    return IsSNaN(fpu.regs_80[op]);
#else
    return fpu.use80[op] ? IsSNaN(fpu.regs_80[op]) : IsSNaN(fpu.regs[op]);
#endif
}

bool InputIsSubnormal(int op)
{
    if (op == 8 && fpu.ea_denormal) return true;
#if C_FPU_X86 || defined(HAS_LONG_DOUBLE)
    return IsSubnormal(fpu.regs_80[op]);
#else
    return fpu.use80[op] ? IsSubnormal(fpu.regs_80[op]) :
                           IsSubnormal(fpu.regs[op]);
#endif
}

void QuietInputNaN(int op)
{
#if C_FPU_X86 || defined(HAS_LONG_DOUBLE)
    float80::setQuietBit(fpu.regs_80[op]);
#else
    if (fpu.use80[op]) {
        float80::setQuietBit(fpu.regs_80[op]);
    } else {
        constexpr uint64_t quiet_nan_bit = 0x0008'0000'0000'0000ULL;
        fpu.regs[op].f.mantissa |= quiet_nan_bit;
    }
#endif
}

bool InputIsUnsupported(int op)
{
    // The 8087 and 287 accept unnormals as operands; the 387 and later reject them.
    if (FPU_ArchitectureType < FPU_ARCHTYPE_387) return false;
#if C_FPU_X86 || defined(HAS_LONG_DOUBLE)
    return IsUnsupported(fpu.regs_80[op]);
#else
    return fpu.use80[op] && IsUnsupported(fpu.regs_80[op]);
#endif
}

void SetComparisonFlags(bool unordered, bool equal, bool less)
{
    fpu.sw.C1 = 0;
    fpu.sw.C3 = unordered || equal;
    fpu.sw.C2 = unordered;
    fpu.sw.C0 = unordered || less;
}

template <typename T>
void CalculatePartialRemainder(T& dividend, T divisor, RemainderMode mode)
{
    constexpr auto partial_reduction_width = 63;
    const auto exponent_difference = std::ilogb(dividend) - std::ilogb(divisor);

    if (exponent_difference >= 64) {
        const auto shift = exponent_difference - partial_reduction_width;
        const auto quotient = std::trunc(std::scalbn(dividend, -shift) / divisor);
        dividend -= std::scalbn(quotient * divisor, shift);
        fpu.sw.C2 = 1;
        return;
    }

    const auto division = dividend / divisor;
    auto quotient = std::trunc(division);
    if (mode == RemainderMode::Nearest) {
        const auto fraction = std::fabs(division - quotient);
        if (fraction > 0.5 ||
            (fraction == 0.5 && std::fmod(std::fabs(quotient), 2) != 0)) {
            quotient += std::copysign(static_cast<T>(1), division);
        }
    }
    dividend -= quotient * divisor;

    auto quotient_bits = static_cast<uint8_t>(std::fmod(std::fabs(quotient), 8));
    if (std::signbit(quotient) && quotient_bits)
        quotient_bits = 8 - quotient_bits;

    fpu.sw.C0 = (quotient_bits & 4) != 0;
    fpu.sw.C3 = (quotient_bits & 2) != 0;
    fpu.sw.C1 = (quotient_bits & 1) != 0;
    fpu.sw.C2 = 0;
}

} // namespace

#ifdef FPU_HOST_DOUBLE
bool extended_precision = false;

soft80::Value SoftValue(int op)
{
    if (!fpu.use80[op]) {
        FPU_Reg_64 source = {};
        FPU_Reg_80 value = {};
        source.raw = fpu.regs[op].raw;
        float80::convertFrom(value, source);
        return {value.raw.l, value.raw.h};
    }

    soft80::Value value = {fpu.regs_80[op].raw.l, fpu.regs_80[op].raw.h};
    if (IsUnsupported(fpu.regs_80[op])) {
        // only the 8087 and 287 calculate with an unnormal
        const uint16_t sign = value.se & 0x8000U;
        auto exponent = value.se & 0x7FFFU;
        if (value.m == 0) return {0, sign};
        while (!(value.m >> 63) && exponent > 1) {
            value.m <<= 1;
            --exponent;
        }
        value.se = static_cast<uint16_t>(sign | ((value.m >> 63) ? exponent : 0));
    }
    return value;
}
#endif

bool store_stopped = false;

// IRQ 13 was raised for the exception that is pending now. The flags stay set until FNCLEX, and the
// interrupt comes once for them, also after the handler has lowered the line (port F0h)
static bool irq_raised = false;
bool exception_new = false;

bool RaiseUnmaskedException()
{
    store_stopped = false;
    fpu.sw.ES = true;
    fpu.sw.B = true;

    if (!(cpu.cr0 & CR0_NUMERICERROR) && !irq_raised) {
        irq_raised = true;
        exception_new = true;
        PIC_ActivateIRQ(fpu_irq);
    }

    return true;
}

void LowerIRQ()
{
    if (fpu.sw.ES && !(cpu.cr0 & CR0_NUMERICERROR)) PIC_DeActivateIRQ(fpu_irq);
    irq_raised = exception_new = false;
}

void StateReplaced()
{
    if (!fpu.sw.ES) irq_raised = false;
    exception_new = false;
}

void UpdateSummary()
{
    // Without CR0.NE an exception that is not masked any more raises IRQ 13, and one that is masked now lowers it
    // (checked on a Pentium MMX and a Zen 4)
    if (FPU_UnmaskedExceptionPending()) {
        RaiseUnmaskedException();
        exception_new = false;
    } else {
        LowerIRQ();
        fpu.sw.ES = fpu.sw.B = false;
    }
}

bool StoreStops(unsigned int exceptions)
{
    if (!exceptions) return false;

    const bool stops = (exceptions & ~fpu.cw.reg & (FPU_EX_INVALID | FPU_EX_OVERFLOW | FPU_EX_UNDERFLOW)) != 0;
    if (stops) { // nothing is rounded then
        exceptions &= ~static_cast<unsigned int>(FPU_EX_PRECISION);
        fpu.sw.C1 = 0;
    }
    FPU_SetException(static_cast<uint16_t>(exceptions));
    (void)CheckException();
    store_stopped = stops;
    return store_stopped;
}

bool IsRealMode()
{
    return !cpu.pmode || (reg_flags & FLAG_VM);
}

bool UsesPacked16BitRealEnvironment()
{
    // The 8087 and 387-compatible real/v86 layouts pack two 20-bit linear
    // pointers and the 11-bit FOP into the final four words. The 287 instead
    // uses its segmented 16:16 layout in both modes.
    return IsRealMode() && FPU_ArchitectureType != FPU_ARCHTYPE_287;
}

/* Before a host operation whose exceptions SetStatusFromHostExceptions() adds to the status word.
 * The host flags are sticky like the status word's, so one already set whose status bit is set
 * too cannot change what SetStatusFromHostExceptions() gives: only clear them when a set flag's
 * status bit is not set (after FCLEX, FINIT, FLDENV and the like, or other host code). Clearing
 * writes FPSR, which is slow on some hosts (ARM64); testing only reads it. */
void ClearHostExceptions()
{
    int recorded = 0;
    if (fpu.sw.IE) recorded |= FE_INVALID;
    if (fpu.sw.ZE) recorded |= FE_DIVBYZERO;
    if (fpu.sw.OE) recorded |= FE_OVERFLOW;
    if (fpu.sw.UE) recorded |= FE_UNDERFLOW;
    if (fpu.sw.PE) recorded |= FE_INEXACT;
    if (std::fetestexcept(FE_ALL_EXCEPT) & ~recorded) std::feclearexcept(FE_ALL_EXCEPT);
}

void SetStatusFromHostExceptions()
{
    const auto exceptions = std::fetestexcept(FE_ALL_EXCEPT);

    if (exceptions & FE_INVALID)   fpu.sw.IE = 1;
    if (exceptions & FE_DIVBYZERO) fpu.sw.ZE = 1;
    if (exceptions & FE_OVERFLOW)  fpu.sw.OE = 1;
    if (exceptions & FE_UNDERFLOW) fpu.sw.UE = 1;
    if (exceptions & FE_INEXACT)   fpu.sw.PE = 1;
}

uint16_t GetTag()
{
    uint16_t tags = 0;
    for (auto i = 0; i < 8; ++i) {
        FPUTag tag;
        if (!fpu.regvalid[i]) {
            tag = FPUTag::Empty;
#if C_FPU_X86 || defined(HAS_LONG_DOUBLE)
        } else if (IsZero(fpu.regs_80[i])) {
            tag = FPUTag::Zero;
        } else if (IsSpecial(fpu.regs_80[i])) {
            tag = FPUTag::Special;
#else
        } else if (fpu.use80[i] ? IsZero(fpu.regs_80[i]) : IsZero(fpu.regs[i])) {
            tag = FPUTag::Zero;
        } else if (fpu.use80[i] ? IsSpecial(fpu.regs_80[i]) : IsSpecial(fpu.regs[i])) {
            tag = FPUTag::Special;
#endif
        } else {
            tag = FPUTag::Valid;
        }
        tags |= static_cast<uint8_t>(tag) << (2 * i);
    }
    return tags;
}

InputClass ClassifyInput(int op)
{
    if (InputIsUnsupported(op)) return InputClass::Unsupported; // also a pseudo-NaN
#if C_FPU_X86 || defined(HAS_LONG_DOUBLE)
    return Classify(fpu.regs_80[op]);
#else
    return fpu.use80[op] ? Classify(fpu.regs_80[op]) :
                           Classify(fpu.regs[op]);
#endif
}

void SetQNaN(int pos)
{
    fpu.regs_80[pos] = FPU_Reg_80::QNaN;
#ifndef HAS_LONG_DOUBLE
    fpu.regs[pos] = FPU_Reg_64::QNaN;
    fpu.use80[pos] = true;
#endif
}

void SetInfinity(int pos, bool negative)
{
    fpu.regs_80[pos] = {};
    fpu.regs_80[pos].f.mantissa = 0x8000'0000'0000'0000ULL;
    fpu.regs_80[pos].f.exponent = 0x7FFFU;
    fpu.regs_80[pos].f.sign = negative;
#ifndef HAS_LONG_DOUBLE
    fpu.regs[pos] = {};
    fpu.regs[pos].f.exponent = 0x7FFU;
    fpu.regs[pos].f.sign = negative;
    fpu.use80[pos] = true;
#endif
}

bool StackFault(int pos)
{
    fpu.sw.IE = 1;
    fpu.sw.SF = 1;
    fpu.sw.C1 = 0;
    (void)CheckException();
    fpu.regvalid[pos] = true;
    SetQNaN(pos);
    return false;
}

bool InputIsInfinity(int op)
{
#if C_FPU_X86 || defined(HAS_LONG_DOUBLE)
    return IsInfinity(fpu.regs_80[op]);
#else
    return fpu.use80[op] ? IsInfinity(fpu.regs_80[op]) :
                           IsInfinity(fpu.regs[op]);
#endif
}

bool InputIsNegative(int op)
{
#if C_FPU_X86 || defined(HAS_LONG_DOUBLE)
    return fpu.regs_80[op].f.sign;
#else
    return fpu.use80[op] ? fpu.regs_80[op].f.sign : fpu.regs[op].f.sign;
#endif
}

bool InputIsNaN(int op)
{
#if C_FPU_X86 || defined(HAS_LONG_DOUBLE)
    return IsNaN(fpu.regs_80[op]);
#else
    return fpu.use80[op] ? IsNaN(fpu.regs_80[op]) : IsNaN(fpu.regs[op]);
#endif
}

bool InputIsZero(int op)
{
#if C_FPU_X86 || defined(HAS_LONG_DOUBLE)
    return IsZero(fpu.regs_80[op]);
#else
    return fpu.use80[op] ? IsZero(fpu.regs_80[op]) : IsZero(fpu.regs[op]);
#endif
}

bool RemainderIsDividend(int dividend, int divisor)
{
    if (InputIsZero(dividend)) return true;
#if C_FPU_X86
    // an underflow if that is not masked, but not on a Pentium MMX
    if (CPU_IsOpteron() && InputIsSubnormal(dividend)) return false;
#elif defined(FPU_HOST_DOUBLE)
    if (extended_precision && CPU_IsOpteron() && InputIsSubnormal(dividend)) return false;
#endif
    return InputIsInfinity(divisor);
}

bool CheckInputDenormals(int op)
{
    if (!InputIsSubnormal(op)) return false;

    fpu.sw.DE = 1;
    return CheckException();
}

bool CheckInputDenormals(int op1, int op2)
{
    if (!InputIsSubnormal(op1) && !InputIsSubnormal(op2)) return false;

    fpu.sw.DE = 1;
    return CheckException();
}

void PartialRemainder(double& dividend, double divisor, RemainderMode mode)
{
    CalculatePartialRemainder(dividend, divisor, mode);
}

#ifdef HAS_LONG_DOUBLE
void PartialRemainder(long double& dividend, long double divisor, RemainderMode mode)
{
    CalculatePartialRemainder(dividend, divisor, mode);
}
#endif

bool CheckInputs(int op)
{
    if (!StackValid(op)) return true;

    // Unnormal, pseudo-NaN or pseudo-infinity: invalid operation, the result is
    // the default NaN (checked on a real Pentium MMX).
    if (InputIsUnsupported(op)) {
        fpu.sw.IE = 1;
        if (CheckException()) return true;
        SetQNaN(op);
        return true;
    }

    const auto is_nan = InputIsNaN(op);
    const auto is_signaling_nan = InputIsSignalingNaN(op);

    if (is_signaling_nan) {
        fpu.sw.IE = 1;
        if (CheckException()) return true;
        QuietInputNaN(op);
    }
    return is_nan;
}

// The NaN an x87 returns for two operands, at least one of them a NaN: a NaN
// operand, quieted. Of two NaNs a QNaN wins over an SNaN, otherwise the larger
// significand wins and on a tie the positive one.
static FPU_Reg_80 PropagatedNaN(int op1, int op2)
{
    auto a = fpu.regs_80[op1];
    auto b = fpu.regs_80[op2];
    const auto a_nan = InputIsNaN(op1);
    const auto b_nan = InputIsNaN(op2);
    const auto a_snan = InputIsSignalingNaN(op1);
    const auto b_snan = InputIsSignalingNaN(op2);
#ifndef HAS_LONG_DOUBLE
    const auto from64 = [](FPU_Reg_80& value, int op) {
        FPU_Reg_64 source = {};
        source.raw = fpu.regs[op].raw;
        float80::convertFrom(value, source);
    };
    if (!fpu.use80[op1]) from64(a, op1);
    if (!fpu.use80[op2]) from64(b, op2);
#endif
    float80::setQuietBit(a);
    float80::setQuietBit(b);

    if (!b_nan) return a;
    if (!a_nan) return b;
    if (a_snan != b_snan) return a_snan ? b : a;
    if (a.f.mantissa != b.f.mantissa) return a.f.mantissa > b.f.mantissa ? a : b;
    return a.f.sign ? b : a;
}

bool CheckInputs(int op1, int op2, bool propagate_nan)
{
    fpu.sw.C1 = 0; // stays so if nothing is rounded
    const auto op2_valid = StackValid(op2);
    const auto op1_valid = StackValid(op1);
    if (!op1_valid || !op2_valid) return true;

    if (InputIsUnsupported(op1) || InputIsUnsupported(op2)) {
        fpu.sw.IE = 1;
        if (CheckException()) return true;
        if (propagate_nan) SetQNaN(op1);
        return true;
    }

    const auto op1_is_nan = InputIsNaN(op1);
    const auto op2_is_nan = InputIsNaN(op2);
    if (!op1_is_nan && !op2_is_nan) return false;

    if (InputIsSignalingNaN(op1) || InputIsSignalingNaN(op2)) {
        fpu.sw.IE = 1;
        if (CheckException()) return true;
    }
    // The result goes to op1 only: the other operand (ST(i) or the memory
    // operand) keeps its value, a signaling NaN in it included.
    if (propagate_nan) {
        fpu.regs_80[op1] = PropagatedNaN(op1, op2);
#ifndef HAS_LONG_DOUBLE
        fpu.use80[op1] = true;
#endif
    }
    return true;
}

void RaiseLoadExceptions(bool denormal, bool signaling_nan)
{
    if (denormal) {
        fpu.sw.DE = 1;
        (void)CheckException();
    } else if (signaling_nan) {
        fpu.sw.IE = 1;
        (void)CheckException();
    }
}

bool Compare(int op1, int op2, bool ordered)
{
    const auto has_nan = CheckInputs(op1, op2, false);
    // The condition codes are set also with an exception that is not masked (checked on a Pentium MMX and a
    // Zen 4; Intel's manual says otherwise)
    if (has_nan && CheckException()) {
        SetComparisonFlags(true, false, false);
        return true;
    }
    if (!has_nan && (InputIsSubnormal(op1) || InputIsSubnormal(op2))) fpu.sw.DE = 1;

    // An 8087/287 compares infinities as equal regardless of their signs.
    if (FPU_ArchitectureType < FPU_ARCHTYPE_387 &&
        InputIsInfinity(op1) && InputIsInfinity(op2)) {
        SetComparisonFlags(false, true, false);
        return false;
    }

#if C_FPU_X86
    if (ordered) {
        FPUD_COMPARE(fcompp);
    } else {
        FPUD_COMPARE(fucompp);
    }
#else
 #ifdef HAS_LONG_DOUBLE
    const auto a = fpu.regs_80[op1].v;
    const auto b = fpu.regs_80[op2].v;
 #else
    if (extended_precision) {
        if (has_nan) {
            if (ordered)
                fpu.sw.IE = 1;
            SetComparisonFlags(true, false, false);
        } else {
            const auto order = soft80::compare(SoftValue(op1), SoftValue(op2));
            SetComparisonFlags(false, order == 0, order < 0);
        }
        return CheckException();
    }
    if (fpu.use80[op1]) fpu.regs[op1].v = float80::convertToDouble(fpu.regs_80[op1]);
    if (fpu.use80[op2]) fpu.regs[op2].v = float80::convertToDouble(fpu.regs_80[op2]);
    const auto a = fpu.regs[op1].v;
    const auto b = fpu.regs[op2].v;
 #endif
    if (std::isnan(a) || std::isnan(b)) {
        if (ordered)
            fpu.sw.IE = 1;
        SetComparisonFlags(true, false, false);
    } else {
        SetComparisonFlags(false, a == b, a < b);
    }
#endif

    return CheckException();
}

void CompareToCpuFlags(int op1, int op2, bool ordered)
{
    FillFlags();
    SETFLAGBIT(OF, false);
    SETFLAGBIT(SF, false);
    SETFLAGBIT(AF, false);

    // not auto: that copies the whole status word, and back again below
    const bool old_c0 = fpu.sw.C0;
    // Intel's CPUs clear C1, AMD's leave it as it is (checked on a Zen 4)
    const bool new_c1 = CPU_ArchitectureType == CPU_ARCHTYPE_OPTERON && fpu.sw.C1;
    const bool old_c2 = fpu.sw.C2;
    const bool old_c3 = fpu.sw.C3;

    Compare(op1, op2, ordered); // the flags are set also with an exception that is not masked

    const bool compare_c0 = fpu.sw.C0;
    const bool compare_c2 = fpu.sw.C2;
    const bool compare_c3 = fpu.sw.C3;

    // FCOMI and FUCOMI leave C0, C2, and C3 unchanged.
    fpu.sw.C0 = old_c0;
    fpu.sw.C1 = new_c1;
    fpu.sw.C2 = old_c2;
    fpu.sw.C3 = old_c3;

    const auto unordered = compare_c0 && compare_c2 && compare_c3;
    SETFLAGBIT(ZF, unordered || compare_c3);
    SETFLAGBIT(PF, unordered);
    SETFLAGBIT(CF, unordered || compare_c0);
}

} // namespace fpu_detail


namespace {

static PhysPt FPU_FindEscape(PhysPt code)
{
    for (auto i = 0; i < 15; ++i, ++code) {
        const auto byte = mem_readb(code);
        if (byte >= 0xd8 && byte <= 0xdf)
            return code;
    }
    return code;
}

} // namespace

FPU_LastInstruction fpu_last;

void FPU_ResolvePointers()
{
    if (fpu_last.insn != 0) {
        const auto mask = (fpu_last.insn & FPU_LAST_BIG) ? 0xffffffffu : 0xffffu;
        fpu.fip = (fpu_last.eip + (fpu_last.insn >> FPU_LAST_OFFSET_SHIFT)) & mask;
        fpu.fcs = static_cast<uint16_t>(fpu_last.cs);
        fpu.fop = static_cast<uint16_t>(fpu_last.insn & FPU_LAST_FOP);
        // The 8087 records the ESC byte itself, whereas later x87s record the
        // complete instruction including prefixes. (It only runs in real mode.)
        if (FPU_ArchitectureType <= FPU_ARCHTYPE_8087) {
            const auto base = static_cast<PhysPt>(fpu.fcs) << 4u;
            fpu.fip = (FPU_FindEscape(base + fpu.fip) - base) & 0xffffu;
        }
        fpu_last.insn = 0;
    }
    if (fpu_last.ds != FPU_LAST_NO_OPERAND) {
        fpu.fdp = fpu_last.ea - fpu_last.ds_base;
        fpu.fds = static_cast<uint16_t>(fpu_last.ds);
        fpu_last.ds = FPU_LAST_NO_OPERAND;
    }
}

bool FPU_UnmaskedExceptionPending()
{
    const auto raised = fpu.sw.reg & FPUStatusWord::exceptionMask;
    const auto masked = fpu.cw.reg & FPUStatusWord::exceptionMask;
    return (raised & ~masked) != 0;
}

bool FPU_IRQWaiting()
{
    fpu_detail::exception_new = false; // the next instruction
    if (CPU_ArchitectureType < CPU_ARCHTYPE_286) return false;
    return fpu.sw.ES && PIC_CanDeliverIRQ(fpu_detail::fpu_irq);
}

void FPU_RaiseIRQ()
{
    PIC_DeActivateIRQ(fpu_detail::fpu_irq);
    PIC_ActivateIRQ(fpu_detail::fpu_irq);
    fpu_detail::irq_raised = true;
    fpu_detail::exception_new = false;
}

bool FPU_NumericExceptionPending()
{
    if (!(cpu.cr0 & CR0_NUMERICERROR)) return false;

    return FPU_UnmaskedExceptionPending();
}

#endif // C_FPU
