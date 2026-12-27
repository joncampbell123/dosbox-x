/* 80-bit floating point arithmetic with integers, see fpu_soft80.h */

#include "fpu_soft80.h"

#include <cmath>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
#include <intrin.h>
#endif

namespace soft80 {

namespace {

constexpr uint64_t IntegerBit = 0x8000'0000'0000'0000ULL;
constexpr int Bias = 16383;
constexpr int MaxExponent = 0x7FFE;     // of a finite number
constexpr int WrapBias = 24576;         // what an unmasked overflow or underflow changes the exponent by

enum : uint16_t { IE = 0x01, OE = 0x08, UE = 0x10, PE = 0x20 };
enum Rounding { Nearest = 0, Down = 1, Up = 2, Chop = 3 };

inline Rounding RoundingOf(uint16_t cw) { return static_cast<Rounding>((cw >> 10) & 3); }

// the bits of the 64-bit significand below the precision that the control word selects (the reserved value 1 is 64 bits)
inline unsigned DroppedBits(uint16_t cw)
{
    switch ((cw >> 8) & 3) {
    case 0: return 64 - 24;
    case 2: return 64 - 53;
    default: return 0;
    }
}

inline bool Sign(Value a) { return (a.se & 0x8000) != 0; }
inline int Exponent(Value a) { return a.se & 0x7FFF; }
inline bool IsZero(Value a) { return Exponent(a) == 0 && a.m == 0; }
inline bool IsInfinity(Value a) { return Exponent(a) == 0x7FFF; }

inline Value Make(bool sign, int exponent, uint64_t m)
{
    return {m, static_cast<uint16_t>((sign ? 0x8000 : 0) | exponent)};
}
inline Value Infinity(bool sign) { return Make(sign, 0x7FFF, IntegerBit); }
inline Value Zero(bool sign) { return Make(sign, 0, 0); }
inline Result Exact(Value v) { return {v, 0, false}; }

inline unsigned LeadingZeros(uint64_t v) // v is not zero
{
#if defined(__GNUC__)
    return static_cast<unsigned>(__builtin_clzll(v));
#else
    unsigned n = 0;
    for (unsigned step = 32; step; step >>= 1) {
        if (!(v >> (64 - step))) {
            n += step;
            v <<= step;
        }
    }
    return n;
#endif
}

struct Wide {
    uint64_t hi, lo;
};

inline Wide Multiply(uint64_t a, uint64_t b)
{
#if defined(__SIZEOF_INT128__)
    __extension__ typedef unsigned __int128 uint128;
    const uint128 p = static_cast<uint128>(a) * b;
    return {static_cast<uint64_t>(p >> 64), static_cast<uint64_t>(p)};
#elif defined(_MSC_VER) && defined(_M_X64)
    Wide p;
    p.lo = _umul128(a, b, &p.hi);
    return p;
#elif defined(_MSC_VER) && defined(_M_ARM64)
    return {__umulh(a, b), a * b};
#else
    const uint64_t al = a & 0xFFFFFFFFu, ah = a >> 32, bl = b & 0xFFFFFFFFu, bh = b >> 32;
    const uint64_t ll = al * bl, lh = al * bh, hl = ah * bl;
    const uint64_t middle = (ll >> 32) + (lh & 0xFFFFFFFFu) + (hl & 0xFFFFFFFFu);
    return {ah * bh + (lh >> 32) + (hl >> 32) + (middle >> 32), (middle << 32) | (ll & 0xFFFFFFFFu)};
#endif
}

// n / d with n.hi < d and the highest bit of d set: two digits of 32 bits, each estimated from the upper half of d
inline uint64_t Divide(Wide n, uint64_t d, uint64_t& remainder)
{
    const uint64_t dh = d >> 32, dl = d & 0xFFFFFFFFu;
    const auto digit = [d, dh, dl](uint64_t high, uint64_t next, uint64_t& rest) {
        uint64_t q = high / dh;
        uint64_t r = high - q * dh;
        while ((q >> 32) || q * dl > ((r << 32) | next)) {
            --q;
            r += dh;
            if (r >> 32) break;
        }
        rest = ((high << 32) | next) - q * d;
        return q;
    };
    uint64_t rest;
    const auto q1 = digit(n.hi, n.lo >> 32, rest);
    const auto q0 = digit(rest, n.lo & 0xFFFFFFFFu, rest);
    remainder = rest;
    return (q1 << 32) + q0;
}

// shift to the right, what falls out stays visible in the lowest bit
inline Wide ShiftRightSticky(Wide v, unsigned n)
{
    if (n == 0) return v;
    if (n < 64) {
        const bool lost = (v.lo << (64 - n)) != 0;
        return {v.hi >> n, (v.hi << (64 - n)) | (v.lo >> n) | (lost ? 1u : 0u)};
    }
    if (n == 64) return {0, v.hi | (v.lo ? 1u : 0u)};
    if (n < 128) {
        const bool lost = (v.hi << (128 - n)) != 0 || v.lo != 0;
        return {0, (v.hi >> (n - 64)) | (lost ? 1u : 0u)};
    }
    return {0, (v.hi | v.lo) ? 1u : 0u};
}

struct Rounded {
    uint64_t m;
    bool     inexact, up, carry;    // carry: the result is 2^64, m is 0
};

inline Rounded Round(Wide v, unsigned dropped, Rounding rounding, bool sign)
{
    const uint64_t unit = 1ULL << dropped;
    const uint64_t below = v.hi & (unit - 1);
    Rounded r = {v.hi - below, (below | v.lo) != 0, false, false};
    if (!r.inexact) return r;

    switch (rounding) {
    case Nearest:
        if (dropped) {
            const uint64_t half = unit >> 1;
            r.up = below > half || (below == half && (v.lo != 0 || (r.m & unit)));
        } else {
            r.up = v.lo > IntegerBit || (v.lo == IntegerBit && (r.m & 1));
        }
        break;
    case Down: r.up = sign; break;
    case Up: r.up = !sign; break;
    case Chop: break;
    }
    if (r.up) {
        r.m += unit;
        r.carry = r.m == 0;
    }
    return r;
}

/* The end of all operations: v (normalized, with the point after the highest bit of v.hi and a sticky lowest bit) times
 * 2^(exponent - Bias), rounded to the precision and packed */
Result Pack(bool sign, int exponent, Wide v, unsigned dropped, uint16_t cw)
{
    const auto rounding = RoundingOf(cw);
    auto r = Round(v, dropped, rounding, sign);
    int e = exponent;
    if (r.carry) {
        r.m = IntegerBit;
        ++e;
    }

    if (e >= 1 && e <= MaxExponent)
        return {Make(sign, e, r.m), static_cast<uint16_t>(r.inexact ? PE : 0), r.up};

    if (e > MaxExponent) {
        if (!(cw & OE)) {
            e -= WrapBias;
            if (e <= MaxExponent)
                return {Make(sign, e, r.m), static_cast<uint16_t>(OE | (r.inexact ? PE : 0)), r.up};
            return {Infinity(sign), OE | PE, true}; // FSCALE only, as checked on a Zen 4
        }
        const bool to_infinity = rounding == Nearest || rounding == (sign ? Down : Up);
        return {to_infinity ? Infinity(sign) : Make(sign, MaxExponent, ~0ULL << dropped), OE | PE, to_infinity};
    }

    // tiny, also after the rounding
    if (!(cw & UE)) {
        e += WrapBias;
        if (e >= 1) return {Make(sign, e, r.m), static_cast<uint16_t>(UE | (r.inexact ? PE : 0)), r.up};
        return {Zero(sign), UE | PE, false};    // the same
    }
    r = Round(ShiftRightSticky(v, static_cast<unsigned>(1 - exponent)), dropped, rounding, sign);
    return {Make(sign, (r.m & IntegerBit) ? 1 : 0, r.m),
            static_cast<uint16_t>(r.inexact ? (UE | PE) : 0), r.up};
}

// a finite number that is not zero as a significand with the highest bit set and an exponent, which can be below 1
struct Normalized {
    uint64_t m;
    int      e;
};

inline Normalized Normalize(Value a)
{
    int e = Exponent(a);
    if (e == 0) e = 1;
    if (!(a.m & IntegerBit)) {
        const auto shift = LeadingZeros(a.m);
        return {a.m << shift, e - static_cast<int>(shift)};
    }
    return {a.m, e};
}

Result AddSigned(Value a, Value b, bool b_sign, uint16_t cw)
{
    const bool a_sign = Sign(a);
    if (IsInfinity(a)) return Exact(a);
    if (IsInfinity(b)) return Exact(Infinity(b_sign));
    const auto dropped = DroppedBits(cw);
    if (IsZero(a)) {
        if (IsZero(b)) return Exact(Zero(a_sign == b_sign ? a_sign : RoundingOf(cw) == Down));
        const auto n = Normalize(b);
        return Pack(b_sign, n.e, {n.m, 0}, dropped, cw);
    }
    auto x = Normalize(a);
    if (IsZero(b)) return Pack(a_sign, x.e, {x.m, 0}, dropped, cw);
    auto y = Normalize(b);

    bool sign = a_sign;
    if (x.e < y.e || (x.e == y.e && x.m < y.m)) { // x is the larger one
        const auto t = x;
        x = y;
        y = t;
        sign = b_sign;
    }
    const Wide small = ShiftRightSticky({y.m, 0}, static_cast<unsigned>(x.e - y.e));
    int e = x.e;
    if (a_sign == b_sign) {
        Wide sum = {x.m + small.hi, small.lo};
        if (sum.hi < x.m) {
            sum = ShiftRightSticky(sum, 1);
            sum.hi |= IntegerBit;
            ++e;
        }
        return Pack(sign, e, sum, dropped, cw);
    }

    Wide difference = {x.m - small.hi - (small.lo ? 1u : 0u), 0 - small.lo};
    if (difference.hi == 0) {
        if (difference.lo == 0) return Exact(Zero(RoundingOf(cw) == Down));
        difference = {difference.lo, 0};
        e -= 64;
    }
    const auto shift = LeadingZeros(difference.hi);
    if (shift) {
        difference.hi = (difference.hi << shift) | (difference.lo >> (64 - shift));
        difference.lo <<= shift;
        e -= static_cast<int>(shift);
    }
    return Pack(sign, e, difference, dropped, cw);
}

// the square root of n >= 2^62, rounded down
inline uint64_t SquareRoot64(uint64_t n)
{
    auto s = static_cast<uint64_t>(std::sqrt(static_cast<double>(n))); // it can be off by one
    if (s > 0xFFFFFFFFu) s = 0xFFFFFFFFu;
    while (s * s > n) --s;
    while (s < 0xFFFFFFFFu && (s + 1) * (s + 1) <= n) ++s;
    return s;
}

} // namespace

Result add(Value a, Value b, uint16_t cw)
{
    return AddSigned(a, b, Sign(b), cw);
}

Result sub(Value a, Value b, uint16_t cw)
{
    return AddSigned(a, b, !Sign(b), cw);
}

Result mul(Value a, Value b, uint16_t cw)
{
    const bool sign = Sign(a) != Sign(b);
    if (IsInfinity(a) || IsInfinity(b)) return Exact(Infinity(sign));
    if (IsZero(a) || IsZero(b)) return Exact(Zero(sign));

    const auto x = Normalize(a);
    const auto y = Normalize(b);
    auto product = Multiply(x.m, y.m);
    int e = x.e + y.e - Bias + 1;
    if (!(product.hi & IntegerBit)) {
        product.hi = (product.hi << 1) | (product.lo >> 63);
        product.lo <<= 1;
        --e;
    }
    return Pack(sign, e, product, DroppedBits(cw), cw);
}

Result div(Value a, Value b, uint16_t cw)
{
    const bool sign = Sign(a) != Sign(b);
    if (IsInfinity(a)) return Exact(Infinity(sign));
    if (IsInfinity(b) || IsZero(a)) return Exact(Zero(sign));

    const auto x = Normalize(a);
    const auto y = Normalize(b);
    int e = x.e - y.e + Bias;
    Wide dividend = {x.m, 0};
    if (x.m >= y.m) {
        dividend = {x.m >> 1, x.m << 63};
    } else {
        --e;
    }
    uint64_t rest;
    const auto quotient = Divide(dividend, y.m, rest);
    // what is below the last bit: more than half of it, half or less
    uint64_t below = 0;
    if (rest) below = rest > y.m - rest ? IntegerBit | 1 : rest == y.m - rest ? IntegerBit : 1;
    return Pack(sign, e, {quotient, below}, DroppedBits(cw), cw);
}

Result sqrt(Value a, uint16_t cw)
{
    if (IsZero(a) || IsInfinity(a)) return Exact(a);

    const auto x = Normalize(a);
    const int unbiased = x.e - Bias;
    const bool odd = (unbiased & 1) != 0;
    const int e = (unbiased - (odd ? 1 : 0)) / 2 + Bias;
    const Wide n = odd ? Wide{x.m, 0} : Wide{x.m >> 1, x.m << 63};

    // the upper 32 bits of the root, the lower ones from the rest divided by twice of it
    const auto high = SquareRoot64(n.hi);
    const auto rest = n.hi - high * high;
    auto low = ((rest << 31) | (n.lo >> 33)) / high;
    if (low > 0xFFFFFFFFu) low = 0xFFFFFFFFu;
    auto root = (high << 32) + low;
    auto square = Multiply(root, root);
    while (square.hi > n.hi || (square.hi == n.hi && square.lo > n.lo)) { // at most one or two too much
        --root;
        square = Multiply(root, root);
    }
    const Wide left = {n.hi - square.hi - (n.lo < square.lo ? 1u : 0u), n.lo - square.lo};
    // (root + 1/2)^2 = root^2 + root + 1/4
    const uint64_t below = (left.hi || left.lo > root) ? IntegerBit | 1 : left.lo ? 1 : 0;
    return Pack(false, e, {root, below}, DroppedBits(cw), cw);
}

Result roundToInteger(Value a, uint16_t cw)
{
    const int e = Exponent(a);
    const bool sign = Sign(a);
    if (IsZero(a) || e >= Bias + 63) return Exact(a);

    if (e < Bias) { // below 1
        const auto r = Round(ShiftRightSticky({a.m, 0}, e == Bias - 1 ? 64 : 65), 0, RoundingOf(cw), sign);
        return {r.m ? Make(sign, Bias, IntegerBit) : Zero(sign), PE, r.up};
    }
    const auto r = Round({a.m, 0}, static_cast<unsigned>(Bias + 63 - e), RoundingOf(cw), sign);
    return {r.carry ? Make(sign, e + 1, IntegerBit) : Make(sign, e, r.m),
            static_cast<uint16_t>(r.inexact ? PE : 0), r.up};
}

Result scale(Value a, Value b, uint16_t cw)
{
    const bool sign = Sign(a);
    if (IsInfinity(b)) {
        if (Sign(b) ? IsInfinity(a) : IsZero(a)) return {{0xC000'0000'0000'0000ULL, 0xFFFF}, IE, false};
        if (IsInfinity(a) || IsZero(a)) return Exact(a);
        return Exact(Sign(b) ? Zero(sign) : Infinity(sign));
    }
    if (IsInfinity(a) || IsZero(a)) return Exact(a);

    int n = 0;
    const int e = Exponent(b);
    if (e >= Bias + 16) n = 0x10000;
    else if (e >= Bias) n = static_cast<int>(b.m >> (63 - (e - Bias)));
    const auto x = Normalize(a);
    return Pack(sign, x.e + (Sign(b) ? -n : n), {x.m, 0}, 0, cw);
}

RemainderResult remainder(Value a, Value b, bool nearest, uint16_t cw)
{
    const auto x = Normalize(a);
    const auto y = Normalize(b);
    const int difference = x.e - y.e;
    bool sign = Sign(a);

    if (difference < (nearest ? -1 : 0)) {
        const auto r = Pack(sign, x.e, {x.m, 0}, 0, cw);
        return {r.v, r.exceptions, 0, false};
    }

    uint64_t rest, quotient;
    int e = y.e;
    bool partial = false;
    if (difference >= 64) {
        // The quotient is found in steps, how many bits in one is up to the CPU (32 to 63)
        const int bits = 32 + (difference & 31);
        quotient = Divide({x.m >> (64 - bits), x.m << bits}, y.m, rest);
        e = x.e - bits;
        partial = true;
    } else if (difference >= 0) {
        quotient = Divide(difference ? Wide{x.m >> (64 - difference), x.m << difference} : Wide{0, x.m}, y.m, rest);
        if (nearest && (rest > y.m - rest || (rest == y.m - rest && (quotient & 1)))) {
            rest = y.m - rest;
            sign = !sign;
            ++quotient;
        }
    } else { // half of the divisor or more: the quotient is 1 if it is more
        quotient = x.m > y.m ? 1 : 0;
        rest = quotient ? y.m - (x.m - y.m) : x.m;
        if (quotient) sign = !sign;
        e = x.e;
    }

    RemainderResult result = {Zero(sign), 0, static_cast<uint8_t>(partial ? 0 : quotient & 7), partial};
    if (rest) {
        const auto shift = LeadingZeros(rest);
        const auto r = Pack(sign, e - static_cast<int>(shift), {rest << shift, 0}, 0, cw);
        result.v = r.v;
        result.exceptions = r.exceptions;
    }
    return result;
}

int compare(Value a, Value b)
{
    if (IsZero(a) && IsZero(b)) return 0;
    if (Sign(a) != Sign(b)) return Sign(a) ? -1 : 1;
    // a pseudo-denormal (exponent 0 with the integer bit) has the value of exponent 1
    const int ea = Exponent(a) ? Exponent(a) : 1;
    const int eb = Exponent(b) ? Exponent(b) : 1;
    if (ea == eb && a.m == b.m) return 0;
    const bool less = ea < eb || (ea == eb && a.m < b.m);
    return less != Sign(a) ? -1 : 1;
}

void extract(Value a, Value& significand, int& exponent)
{
    const auto x = Normalize(a);
    significand = Make(Sign(a), Bias, x.m);
    exponent = x.e - Bias;
}

} // namespace soft80
