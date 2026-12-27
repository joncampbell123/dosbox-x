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

} // namespace soft80

#endif
