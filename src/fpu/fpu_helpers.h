#ifndef DOSBOX_FPU_HELPERS_H
#define DOSBOX_FPU_HELPERS_H

#include <cmath>
#include <limits>

namespace fpu_detail {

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

bool CheckException();
bool IsRealMode();
bool UsesPacked16BitRealEnvironment();
bool UsesLinearRealModePointers();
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
bool StackValid(int pos);
void SetQNaN(int pos);
void SetInfinity(int pos, bool negative);
bool InputIsInfinity(int op);
bool InputIsNegative(int op);
bool InputIsNaN(int op);
bool InputIsZero(int op);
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
