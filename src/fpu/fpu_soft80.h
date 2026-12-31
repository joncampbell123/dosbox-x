#ifndef DOSBOX_FPU_SOFT80_H
#define DOSBOX_FPU_SOFT80_H

/* The arithmetic of the x87 on 80-bit numbers with integers only, for hosts that have no x87 (ARMv8 for example).
 * The results are the same bits as those of an x87, with the precision and rounding control, denormals, the exception
 * flags and C1. Nothing here depends on the rest of the emulator: src/tools/fpu80test compares it with a host's x87.
 *
 * The callers have dealt with NaNs, unsupported numbers and the operations that are invalid or divide by zero. */

#include <cstdint>

namespace soft80 {

struct Value {
    uint64_t m;     // significand with the integer bit
    uint16_t se;    // sign and exponent
};

struct Result {
    Value    v;
    uint16_t exceptions;    // FPU_EX_*, DE is left to the caller
    bool     c1;            // rounded up (away from zero)
};

struct RemainderResult {
    Value    v;
    uint16_t exceptions;
    uint8_t  quotient;      // the lowest three bits
    bool     partial;       // C2: not done yet
};

// cw is the x87 control word: rounding and precision control, the masks of overflow and underflow
Result add(Value a, Value b, uint16_t cw);
Result sub(Value a, Value b, uint16_t cw);
Result mul(Value a, Value b, uint16_t cw);
Result div(Value a, Value b, uint16_t cw);              // b is not zero
Result sqrt(Value a, uint16_t cw);                      // a is not negative, or -0
Result roundToInteger(Value a, uint16_t cw);
Result scale(Value a, Value b, uint16_t cw);            // a * 2^trunc(b), also finds the invalid ones
// FPREM, or FPREM1 with nearest. a and b are finite and not zero
RemainderResult remainder(Value a, Value b, bool nearest, uint16_t cw);
// -1, 0 or 1
int compare(Value a, Value b);
// FXTRACT of a finite number that is not zero
void extract(Value a, Value& significand, int& exponent);


/* The transcendental instructions, always rounded to 64 bits. The results are the correctly rounded ones, those of real
 * CPUs can differ from them in the last bit. The special cases are those of an AMD CPU (Zen 4). As in all of Intel's and
 * AMD's CPUs, large angles are reduced with a pi of 66 bits. */

// too large for FSIN, FCOS, FSINCOS and FPTAN, which set C2 then
bool angleTooLarge(Value a);
Result sine(Value a, uint16_t cw);                      // these three: finite and not too large
Result cosine(Value a, uint16_t cw);
Result tangent(Value a, uint16_t cw);
Result arctangent(Value y, Value x, uint16_t cw);       // FPATAN
Result exponential(Value a, uint16_t cw);               // F2XM1. Not defined above 1, where a itself comes back
// FYL2X, x is not negative. These two also find the invalid operations and the division by zero
Result logarithm(Value y, Value x, uint16_t cw);
Result logarithm1p(Value y, Value x, uint16_t cw);      // FYL2XP1. Not defined for x of -1 and below, x comes back

} // namespace soft80

#endif
