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

enum : uint16_t { IE = 0x01, ZE = 0x04, OE = 0x08, UE = 0x10, PE = 0x20 };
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

#include "fpu_soft80_tables.h"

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


/* ---- The transcendental functions ----
 *
 * They calculate with about 128 bits: the argument is reduced to a small one, and a series with tables from
 * fpu_soft80_tables.h gives the function. "fixed" is a Wide in units of 2^-128. */

namespace {

// a positive number of 128 bits: m / 2^127 * 2^e, normalized (the highest bit is set), or zero
struct Big {
    Wide m;
    int  e;
};

struct SignedBig {
    bool neg;
    Big  v;
};

constexpr Big One = {{IntegerBit, 0}, 0};

inline bool Less(Wide a, Wide b) { return a.hi < b.hi || (a.hi == b.hi && a.lo < b.lo); }
inline bool IsZero(Wide a) { return (a.hi | a.lo) == 0; }
inline Wide Add(Wide a, Wide b)
{
    const uint64_t lo = a.lo + b.lo;
    return {a.hi + b.hi + (lo < a.lo ? 1u : 0u), lo};
}
inline Wide Subtract(Wide a, Wide b) { return {a.hi - b.hi - (a.lo < b.lo ? 1u : 0u), a.lo - b.lo}; }
inline Wide ShiftLeft(Wide v, unsigned n) // n below 128
{
    if (n == 0) return v;
    if (n >= 64) return {v.lo << (n - 64), 0};
    return {(v.hi << n) | (v.lo >> (64 - n)), v.lo << n};
}
inline Wide ShiftRight(Wide v, unsigned n)
{
    if (n == 0) return v;
    if (n >= 128) return {0, 0};
    if (n >= 64) return {0, v.hi >> (n - 64)};
    return {v.hi >> n, (v.hi << (64 - n)) | (v.lo >> n)};
}

// the upper half of the product
inline Wide MultiplyHigh(Wide a, Wide b)
{
    const auto high = Multiply(a.hi, b.hi);
    const auto m1 = Multiply(a.hi, b.lo);
    const auto m2 = Multiply(a.lo, b.hi);
    const auto low = Multiply(a.lo, b.lo);
    const auto middle = Add(Add({0, m1.lo}, {0, m2.lo}), {0, low.hi});
    return Add(Add(high, {0, m1.hi}), Add({0, m2.hi}, {0, middle.hi}));
}

inline Big NormalizeBig(Wide m, int e)
{
    if (IsZero(m)) return {m, 0};
    const auto shift = m.hi ? LeadingZeros(m.hi) : 64 + LeadingZeros(m.lo);
    return {ShiftLeft(m, shift), e - static_cast<int>(shift)};
}

inline Big ToBig(Value a) // not zero
{
    const auto n = Normalize(a);
    return {{n.m, 0}, n.e - Bias};
}

inline Big Multiply(Big a, Big b)
{
    return NormalizeBig(MultiplyHigh(a.m, b.m), a.e + b.e + 1);
}

// n / d, the lowest bit is set if there is a rest
Big Divide(Big n, Big d)
{
    int e = n.e - d.e;
    Wide rest = n.m;
    bool lost = false;
    if (Less(rest, d.m)) {
        --e;
    } else { // below 2: the half of it, below 1
        lost = (rest.lo & 1) != 0;
        rest = ShiftRight(rest, 1);
    }
    const auto digit = [&rest, d]() {
        uint64_t q, r;
        bool carry = false;
        if (rest.hi >= d.m.hi) {
            q = ~0ULL;
            r = rest.lo + d.m.hi;
            carry = r < rest.lo;
        } else {
            q = soft80::Divide(rest, d.m.hi, r);
        }
        const auto product = Multiply(q, d.m.lo);
        Wide left = {r, 0};
        // at most two too much
        bool negative = !carry && Less(left, product);
        left = Subtract(left, product);
        while (negative) {
            --q;
            const auto next = Add(left, d.m);
            negative = !Less(next, left);
            left = next;
        }
        rest = left;
        return q;
    };
    const uint64_t hi = digit();
    const uint64_t lo = digit();
    return {{hi, lo | ((lost || !IsZero(rest)) ? 1u : 0u)}, e};
}

SignedBig AddSigned(SignedBig a, SignedBig b)
{
    if (IsZero(a.v.m)) return b;
    if (IsZero(b.v.m)) return a;
    if (a.v.e < b.v.e || (a.v.e == b.v.e && Less(a.v.m, b.v.m))) {
        const auto t = a;
        a = b;
        b = t;
    }
    const auto small = ShiftRight(b.v.m, static_cast<unsigned>(a.v.e - b.v.e));
    if (a.neg != b.neg) return {a.neg, NormalizeBig(Subtract(a.v.m, small), a.v.e)};
    auto sum = Add(a.v.m, small);
    if (Less(sum, small)) {
        sum = ShiftRight(sum, 1);
        sum.hi |= IntegerBit;
        return {a.neg, {sum, a.v.e + 1}};
    }
    return {a.neg, {sum, a.v.e}};
}

// below 1, as fixed
inline Wide ToFixed(Big a)
{
    return ShiftRight(a.m, static_cast<unsigned>(-a.e - 1));
}

// 1 - z * (c[0] - z * (c[1] - ...))
template <unsigned N>
Big AlternatingSeries(Wide z, const Wide (&c)[N], unsigned terms = N)
{
    Wide sum = c[terms - 1];
    for (unsigned i = terms - 1; i-- > 0;) sum = Subtract(c[i], MultiplyHigh(z, sum));
    sum = MultiplyHigh(z, sum);
    if (IsZero(sum)) return One;
    return {Subtract({0, 0}, sum), -1}; // the sum is less than a half
}

// 1 + z * (c[0] + z * (c[1] + ...))
template <unsigned N>
Big PositiveSeries(Wide z, const Wide (&c)[N], unsigned terms = N)
{
    Wide sum = c[terms - 1];
    for (unsigned i = terms - 1; i-- > 0;) sum = Add(c[i], MultiplyHigh(z, sum));
    sum = ShiftRight(MultiplyHigh(z, sum), 1);
    sum.hi |= IntegerBit;
    return {sum, 0};
}

// None of these results is a number of 64 bits: precision is always lost, and nothing is halfway between two numbers
Result PackInexact(bool sign, Big v, uint16_t cw)
{
    v.m.lo |= 1;
    return Pack(sign, v.e + Bias, v.m, 0, cw);
}

// just below v
inline Big Below(Big v)
{
    return NormalizeBig(Subtract(v.m, {0, 1}), v.e);
}

constexpr int Tiny = -58;   // below 2^-58 x^2/6 does not change the first 116 bits of x

// The angle in the first quadrant's half around its axis: a = quadrant * pi/2 +- r with r up to pi/4
struct Angle {
    Big      r;
    bool     neg;
    unsigned quadrant;
};

Angle Reduce(Value a)
{
    Angle result = {ToBig(a), Sign(a), 0};
    const int e = result.r.e;
    if (e < -1) return result;

    // pi/2 with 66 bits and the angle in units of 2^-65: both are whole numbers, the rest is exact
    constexpr Wide half_pi = {3, 0x243F'6A88'85A3'08D3ULL};
    auto rest = ShiftLeft({0, result.r.m.hi}, static_cast<unsigned>(e + 2));
    uint64_t quotient = 0;
    for (int i = e + 1 > 62 ? 62 : e + 1; i >= 0; --i) {
        const auto multiple = ShiftLeft(half_pi, static_cast<unsigned>(i));
        if (Less(rest, multiple)) continue;
        rest = Subtract(rest, multiple);
        quotient |= 1ULL << i;
    }
    if (Less(half_pi, ShiftLeft(rest, 1))) {
        rest = Subtract(half_pi, rest);
        ++quotient;
        result.neg = !result.neg;
    }
    result.r = NormalizeBig(rest, 62);
    // a negative angle has the same rest with the other sign, in the quadrant on the other side
    result.quadrant = static_cast<unsigned>(Sign(a) ? 0 - quotient : quotient) & 3;
    return result;
}

inline Wide Square(Big r) // r below 1, as fixed
{
    return ShiftRight(MultiplyHigh(r.m, r.m), static_cast<unsigned>(-2 * r.e - 2));
}

inline Big SineOf(Big r)
{
    if (r.e < Tiny) return Below(r);
    return Multiply(r, AlternatingSeries(Square(r), SineSeries));
}

inline Big CosineOf(Big r)
{
    const auto v = AlternatingSeries(Square(r), CosineSeries);
    return v.e == 0 ? Below(v) : v;
}

// atan(u) for u up to 1/32
inline Big ArctangentOf(Big u)
{
    if (u.e < Tiny) return (u.m.lo & 1) ? u : Below(u);
    return Multiply(u, AlternatingSeries(Square(u), OddSeries));
}

// ln((1 + s) / (1 - s)) / ln 2 for s up to 1/64
inline Big LogarithmOf(Big s)
{
    return Multiply(Multiply(s, PositiveSeries(Square(s), OddSeries, 11)), {TwoOverLn2, 1});
}

// log2(m * 2^k), m in units of 2^-125, about from the root of 1/2 to the root of 2
SignedBig Log2(Wide m, int k)
{
    // the next j/32
    const auto j = static_cast<unsigned>((m.hi + (1ULL << 55)) >> 56);
    const Wide g = {static_cast<uint64_t>(j) << 56, 0};
    const bool below = Less(m, g);
    const auto difference = below ? Subtract(g, m) : Subtract(m, g);
    SignedBig result = {below, {{0, 0}, 0}};
    if (!IsZero(difference)) result.v = LogarithmOf(Divide(NormalizeBig(difference, 2), NormalizeBig(Add(m, g), 2)));
    if (j != 32) result = AddSigned({j < 32, NormalizeBig(Logarithm[j - 22], -1)}, result);
    if (k) result = AddSigned({k < 0, NormalizeBig({0, static_cast<uint64_t>(k < 0 ? -k : k)}, 127)}, result);
    return result;
}

const Result Invalid = {{0xC000'0000'0000'0000ULL, 0xFFFF}, IE, false};

// y * l, exact if l is a whole number
Result Product(Value y, SignedBig l, bool exact, uint16_t cw)
{
    const bool sign = Sign(y) != l.neg;
    const auto v = Multiply(ToBig(y), l.v);
    if (!exact) return PackInexact(sign, v, cw);
    auto result = Pack(sign, v.e + Bias, v.m, 0, cw);
    result.exceptions |= Exponent(result.v) ? PE : (UE | PE); // the CPU does not look if it is exact
    return result;
}

} // namespace

bool angleTooLarge(Value a)
{
    return Exponent(a) >= Bias + 63;
}

Result sine(Value a, uint16_t cw)
{
    if (IsZero(a)) return Exact(a);
    const auto angle = Reduce(a);
    const bool sign = (angle.quadrant & 2) != 0;
    if (angle.quadrant & 1) return PackInexact(sign, CosineOf(angle.r), cw);
    return PackInexact(sign != angle.neg, SineOf(angle.r), cw);
}

Result cosine(Value a, uint16_t cw)
{
    if (IsZero(a)) return Exact(Make(false, Bias, IntegerBit));
    const auto angle = Reduce(a);
    const bool sign = ((angle.quadrant + 1) & 2) != 0;
    if (angle.quadrant & 1) return PackInexact(sign != angle.neg, SineOf(angle.r), cw);
    return PackInexact(sign, CosineOf(angle.r), cw);
}

Result tangent(Value a, uint16_t cw)
{
    if (IsZero(a)) return Exact(a);
    const auto angle = Reduce(a);
    if (angle.quadrant & 1) { // -1 / tan(r)
        if (angle.r.e < Tiny) return PackInexact(!angle.neg, Divide(One, angle.r), cw);
        return PackInexact(!angle.neg, Divide(CosineOf(angle.r), SineOf(angle.r)), cw);
    }
    if (angle.r.e < Tiny) return PackInexact(angle.neg, angle.r, cw); // the bit it adds makes it larger than r
    return PackInexact(angle.neg, Divide(SineOf(angle.r), CosineOf(angle.r)), cw);
}

Result arctangent(Value y, Value x, uint16_t cw)
{
    const bool sign = Sign(y);
    const bool left = Sign(x);  // the angle is above pi/2
    bool steep = false;         // above pi/4 from the x axis
    Wide angle = {0, 0};        // from the next axis, in units of 2^-126

    if (IsZero(y) || (IsInfinity(x) && !IsInfinity(y))) {
        if (!left) return Exact(Zero(sign));
    } else if (IsZero(x) || (IsInfinity(y) && !IsInfinity(x))) {
        steep = true;
    } else if (IsInfinity(y)) {
        angle = ShiftRight(Pi, 2);
    } else {
        auto n = ToBig(y);
        auto d = ToBig(x);
        if (d.e < n.e || (d.e == n.e && Less(d.m, n.m))) {
            const auto t = n;
            n = d;
            d = t;
            steep = true;
        }
        // atan(n/d) = atan(j/16) +- atan(u), u = (16 n - j d) / (16 d + j n)
        const int shift = d.e - n.e;
        unsigned j = 0;
        Big rest;
        bool below = false;
        if (shift <= 6) {
            const Wide wn = {0, n.m.hi};
            const auto wd = ShiftLeft({0, d.m.hi}, static_cast<unsigned>(shift));
            // times j: j is 16 at most and wd below 2^70
            const auto times = [](Wide v, unsigned factor) {
                auto low = Multiply(v.lo, factor);
                low.hi += v.hi * factor;
                return low;
            };
            j = static_cast<unsigned>(static_cast<double>(n.m.hi >> 11) * 16 /
                                      (static_cast<double>(d.m.hi >> 11) * (1 << shift)) + 0.5);
            const auto a = times(wn, 16);
            const auto b = times(wd, j);
            below = Less(a, b);
            const auto difference = below ? Subtract(b, a) : Subtract(a, b);
            rest = {{0, 0}, 0};
            if (!IsZero(difference))
                rest = ArctangentOf(Divide(NormalizeBig(difference, 0), NormalizeBig(Add(times(wd, 16), times(wn, j)), 0)));
        } else {
            rest = ArctangentOf(Divide(n, d));
        }
        if (j == 0 && !steep && !left) return PackInexact(sign, rest, cw);

        angle = ShiftRight(Arctangent[j], 2);
        if (!IsZero(rest.m)) {
            const auto fixed = ShiftRight(ToFixed(rest), 2);
            angle = below ? Subtract(angle, fixed) : Add(angle, fixed);
        }
    }

    if (steep) {
        const auto half = ShiftRight(Pi, 1);
        angle = left ? Add(half, angle) : Subtract(half, angle);
    } else if (left) {
        angle = Subtract(Pi, angle);
    }
    return PackInexact(sign, NormalizeBig(angle, 1), cw);
}

Result exponential(Value a, uint16_t cw)
{
    const bool neg = Sign(a);
    if (IsZero(a)) return Exact(a);
    if (IsInfinity(a)) return Exact(neg ? Make(true, Bias, IntegerBit) : a);
    if (Exponent(a) >= Bias) {
        if (neg && a.se == (0x8000 | Bias) && a.m == IntegerBit) return {Make(true, Bias - 1, IntegerBit), PE, false};
        return {a, PE, false};
    }

    // 2^a - 1 = 2^(j/16) * (e^w - 1) + 2^(j/16) - 1
    auto rest = ToBig(a);
    bool rest_neg = neg;
    unsigned j = 0; // without its sign
    if (rest.e >= -5) {
        const auto fixed = ToFixed(rest);
        j = static_cast<unsigned>((fixed.hi >> 59) + 1) >> 1;
        if (!neg && j == 16) j = 15;
        if (j == 16) { // the only one that does not fit
            rest = NormalizeBig(Subtract({0, 0}, fixed), -1);
            rest_neg = false;
        } else {
            const Wide step = {static_cast<uint64_t>(j) << 60, 0};
            const bool below = Less(fixed, step);
            rest = NormalizeBig(below ? Subtract(step, fixed) : Subtract(fixed, step), -1);
            rest_neg = neg != below;
        }
    }
    SignedBig result = {rest_neg, {{0, 0}, 0}};
    if (!IsZero(rest.m)) {
        const auto w = Multiply(rest, NormalizeBig(Ln2, -1));
        const auto z = ToFixed(w);
        result.v = Multiply(w, rest_neg ? AlternatingSeries(z, ExponentialSeries) : PositiveSeries(z, ExponentialSeries));
    }
    if (j) {
        const SignedBig power = {neg, NormalizeBig(Power[neg ? 16 - j : 16 + j], -1)};
        result.v = Multiply(result.v, AddSigned({false, One}, power).v);
        result = AddSigned(power, result);
    }
    return PackInexact(result.neg, result.v, cw);
}

Result logarithm(Value y, Value x, uint16_t cw)
{
    const bool sign = Sign(y);
    if (IsZero(x)) {
        if (IsZero(y)) return Invalid;
        return {Infinity(!sign), static_cast<uint16_t>(IsInfinity(y) ? 0 : ZE), false};
    }
    const bool one = Exponent(x) == Bias && x.m == IntegerBit;
    const bool below = Exponent(x) < Bias; // the logarithm is negative
    if (IsInfinity(y)) return one ? Invalid : Exact(Infinity(sign != below));
    if (IsInfinity(x)) return IsZero(y) ? Invalid : Exact(Infinity(sign));
    if (one || IsZero(y)) return Exact(Zero(sign != below));

    const auto n = ToBig(x);
    const bool half = n.m.hi > 0xB504'F333'F9DE'6484ULL; // above the root of 2
    return Product(y, Log2(ShiftRight(n.m, half ? 3 : 2), n.e + (half ? 1 : 0)), n.m.hi == IntegerBit, cw);
}

Result logarithm1p(Value y, Value x, uint16_t cw)
{
    const bool sign = Sign(y) != Sign(x);
    if (IsInfinity(x)) return Sign(x) || IsZero(y) ? Invalid : Exact(Infinity(sign));
    if (IsInfinity(y)) return IsZero(x) ? Invalid : Exact(Infinity(sign));
    if (IsZero(x) || IsZero(y)) return Exact(Zero(sign));
    if (Sign(x) && Exponent(x) >= Bias) return {x, PE, false};

    const auto t = ToBig(x);
    if (t.e < -6) { // x / (2 + x)
        const auto sum = AddSigned({false, {{IntegerBit, 0}, 1}}, {Sign(x), t});
        return Product(y, {Sign(x), LogarithmOf(Divide(t, sum.v))}, false, cw);
    }
    // 1 + x, exact up to 2^64. Above that the 1 is no more than a rounding error of the logarithm
    const auto sum = t.e >= 120 ? t : AddSigned({false, One}, {Sign(x), t}).v;
    const bool half = sum.m.hi > 0xB504'F333'F9DE'6484ULL;
    return Product(y, Log2(ShiftRight(sum.m, half ? 3 : 2), sum.e + (half ? 1 : 0)), sum.m.hi == IntegerBit && sum.m.lo == 0, cw);
}

} // namespace soft80
