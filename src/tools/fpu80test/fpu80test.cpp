/* Compares the x87 arithmetic in software (src/fpu/fpu_soft80.cpp) with the x87 of this computer (x86 only): results,
 * exception flags and condition codes, with random and edge values and all precisions, rounding modes and masks of
 * overflow and underflow. See README.md. */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <quadmath.h>
#include "fpu_soft80.h"

using soft80::Value;

static uint64_t state = 1;
static uint64_t Random()
{
    state += 0x9E3779B97F4A7C15ULL;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

struct alignas(16) Memory { // an 80-bit operand of an x87 instruction
    uint64_t m;
    uint16_t se;
};
static Memory Mem(Value v) { Memory r; memset(&r, 0, sizeof r); r.m = v.m; r.se = v.se; return r; }

static uint64_t RandomSignificand()
{
    uint64_t m = Random();
    switch (Random() % 8) {
    case 0: m = 0; break;
    case 1: m = ~0ULL; break;
    case 2: m &= ~0ULL << (Random() & 63); break;                  // few bits
    case 3: m = ~0ULL << (Random() & 63); break;
    case 4: m = (m & (~0ULL << 11)) | (Random() % 3 ? 0x400 : Random() & 0x7FF); break; // halves of 53 bits
    case 5: m = (m & (~0ULL << 40)) | (Random() % 3 ? 0x8000000000ULL : Random() & 3); break; // and of 24 bits
    case 6: m ^= m >> (Random() & 63); break;
    default: break;
    }
    if (Random() % 8 == 0) m += static_cast<uint64_t>(static_cast<int64_t>(Random() % 5) - 2);
    return m | 0x8000000000000000ULL;
}

// a number that is no NaN and is supported; near: an exponent for which the two operands meet
static Value RandomValue(int near)
{
    const uint16_t sign = (Random() & 1) ? 0x8000 : 0;
    const uint64_t m = RandomSignificand();
    int e;
    switch (Random() % 16) {
    case 0: return {0, sign};
    case 1: return {0x8000000000000000ULL, static_cast<uint16_t>(sign | 0x7FFF)};
    case 2: { // denormal, or a pseudo-denormal
        const uint64_t d = Random() % 8 ? m >> (1 + Random() % 63) : m;
        return {d, sign};
    }
    case 3: e = 1 + static_cast<int>(Random() % 70); break;
    case 4: e = 0x7FFE - static_cast<int>(Random() % 70); break;
    case 5: e = 1 + static_cast<int>(Random() % 0x7FFE); break;
    case 6: e = 0x3FFF + static_cast<int>(Random() % 40) - 20; break;
    case 7: e = 0x1FFF + static_cast<int>(Random() % 140) - 70; break;
    case 8: e = 0x5FFF + static_cast<int>(Random() % 140) - 70; break;
    default: e = near + static_cast<int>(Random() % (Random() % 4 ? 6 : 270)) - (Random() % 2 ? 3 : 135); break;
    }
    if (e < 1) e = 1;
    if (e > 0x7FFE) e = 0x7FFE;
    return {m, static_cast<uint16_t>(sign | e)};
}

struct Host {
    Value    v;
    uint16_t sw;
};

#define HOST2(NAME, INSN)                                                               \
    static Host NAME(Value a, Value b, uint16_t cw) {                                   \
        Memory x = Mem(a), y = Mem(b), r; uint16_t sw, old;                             \
        __asm__ volatile("fnstcw %1\n fldcw %5\n fldt %4\n fldt %3\n fnclex\n" INSN "\n" \
                         "fnstsw %2\n fnclex\n fstpt %0\n fstp %%st(0)\n fnclex\n fldcw %1\n"            \
                         : "=m"(r), "=m"(old), "=m"(sw) : "m"(x), "m"(y), "m"(cw)       \
                         : "st", "st(1)");                                              \
        return {{r.m, r.se}, sw};                                                       \
    }
// ST(0) = a, ST(1) = b
HOST2(h_add, "fadd %%st(1),%%st")
HOST2(h_sub, "fsub %%st(1),%%st")
HOST2(h_mul, "fmul %%st(1),%%st")
HOST2(h_div, "fdiv %%st(1),%%st")
HOST2(h_sqrt, "fsqrt")
HOST2(h_rndint, "frndint")
HOST2(h_scale, "fscale")
HOST2(h_prem, "fprem")
HOST2(h_prem1, "fprem1")
HOST2(h_com, "fucom %%st(1)")
HOST2(h_xtract, "fxtract\n fstp %%st(1)")   // only the significand

static Host h_xtracte(Value a, Value, uint16_t cw)
{
    Memory x = Mem(a), r; uint16_t sw, old;
    __asm__ volatile("fnstcw %1\n fldcw %4\n fldt %3\n fnclex\n fxtract\n fnstsw %2\n fnclex\n fstp %%st(0)\n fstpt %0\n fldcw %1\n"
                     : "=m"(r), "=m"(old), "=m"(sw) : "m"(x), "m"(cw) : "st", "st(1)");
    return {{r.m, r.se}, sw};
}

enum { C0 = 0x100, C1 = 0x200, C2 = 0x400, C3 = 0x4000 };

static Host Soft(const soft80::Result& r) { return {r.v, static_cast<uint16_t>(r.exceptions | (r.c1 ? C1 : 0))}; }
static Host s_add(Value a, Value b, uint16_t cw) { return Soft(soft80::add(a, b, cw)); }
static Host s_sub(Value a, Value b, uint16_t cw) { return Soft(soft80::sub(a, b, cw)); }
static Host s_mul(Value a, Value b, uint16_t cw) { return Soft(soft80::mul(a, b, cw)); }
static Host s_div(Value a, Value b, uint16_t cw) { return Soft(soft80::div(a, b, cw)); }
static Host s_sqrt(Value a, Value, uint16_t cw) { return Soft(soft80::sqrt(a, cw)); }
static Host s_rndint(Value a, Value, uint16_t cw) { return Soft(soft80::roundToInteger(a, cw)); }
static Host s_scale(Value a, Value b, uint16_t cw) { return Soft(soft80::scale(a, b, cw)); }
static Host Remainder(const soft80::RemainderResult& r)
{
    return {r.v, static_cast<uint16_t>(r.exceptions | (r.partial ? C2 : 0) | ((r.quotient & 1) ? C1 : 0) |
                                       ((r.quotient & 2) ? C3 : 0) | ((r.quotient & 4) ? C0 : 0))};
}
static Host s_prem(Value a, Value b, uint16_t cw) { return Remainder(soft80::remainder(a, b, false, cw)); }
static Host s_prem1(Value a, Value b, uint16_t cw) { return Remainder(soft80::remainder(a, b, true, cw)); }
static Host s_com(Value a, Value b, uint16_t)
{
    const int c = soft80::compare(a, b);
    return {a, static_cast<uint16_t>(c == 0 ? C3 : c < 0 ? C0 : 0)};
}
static Host s_xtract(Value a, Value, uint16_t) { Value s; int e; soft80::extract(a, s, e); return {s, 0}; }
static Host s_xtracte(Value a, Value, uint16_t)
{
    Value s; int e; soft80::extract(a, s, e);
    const Value i = {static_cast<uint64_t>(e < 0 ? -e : e), 0x3FFF + 63};
    uint64_t m = i.m; int x = i.se;
    if (!m) return {{0, 0}, 0};
    while (!(m >> 63)) { m <<= 1; --x; }
    return {{m, static_cast<uint16_t>(x | (e < 0 ? 0x8000 : 0))}, 0};
}

static bool Zero(Value a) { return !(a.se & 0x7FFF) && !a.m; }
static bool Infinite(Value a) { return (a.se & 0x7FFF) == 0x7FFF; }
static bool Negative(Value a) { return (a.se & 0x8000) != 0; }
static bool Any(Value, Value) { return true; }
static bool AddOK(Value a, Value b) { return !(Infinite(a) && Infinite(b) && Negative(a) != Negative(b)); }
static bool SubOK(Value a, Value b) { return !(Infinite(a) && Infinite(b) && Negative(a) == Negative(b)); }
static bool MulOK(Value a, Value b) { return !((Infinite(a) && Zero(b)) || (Zero(a) && Infinite(b))); }
static bool DivOK(Value a, Value b) { return !Zero(b) && !(Infinite(a) && Infinite(b)); }
static bool SqrtOK(Value a, Value) { return !Negative(a) || Zero(a); }
static bool RemOK(Value a, Value b) { return !Infinite(a) && !Infinite(b) && !Zero(a) && !Zero(b); }
static bool ExtractOK(Value a, Value) { return !Infinite(a) && !Zero(a); }

struct Operation {
    const char* name;
    Host (*host)(Value, Value, uint16_t);
    Host (*soft)(Value, Value, uint16_t);
    bool (*valid)(Value, Value);
    uint16_t mask;  // which bits of the status word are compared (never DE, that is the caller's)
};
static const uint16_t EX = 0x3D;
static const Operation operations[] = {
    {"FADD", h_add, s_add, AddOK, EX | C1},
    {"FSUB", h_sub, s_sub, SubOK, EX | C1},
    {"FMUL", h_mul, s_mul, MulOK, EX | C1},
    {"FDIV", h_div, s_div, DivOK, EX | C1},
    {"FSQRT", h_sqrt, s_sqrt, SqrtOK, EX | C1},
    {"FRNDINT", h_rndint, s_rndint, Any, EX | C1},
    {"FSCALE", h_scale, s_scale, Any, EX | C1},
    {"FPREM", h_prem, s_prem, RemOK, EX | C0 | C1 | C2 | C3},
    {"FPREM1", h_prem1, s_prem1, RemOK, EX | C0 | C1 | C2 | C3},
    {"FUCOM", h_com, s_com, Any, EX | C0 | C2 | C3},
    {"FXTRACT", h_xtract, s_xtract, ExtractOK, 0},
    {"FXTRACT exponent", h_xtracte, s_xtracte, ExtractOK, EX},
};

/* ---- The transcendental functions ---- */

HOST2(h_sin, "fsin")
HOST2(h_cos, "fcos")
HOST2(h_tan, "fptan\n fstp %%st(0)")
HOST2(h_2xm1, "f2xm1")
// ST(0) = x, ST(1) = y: the arguments are changed so that a is y here too, and one more number makes up for the pop
#define HOSTPOP(NAME, INSN)                                                             \
    static Host NAME(Value y, Value x, uint16_t cw) {                                   \
        Memory a = Mem(y), b = Mem(x), r; uint16_t sw, old;                             \
        __asm__ volatile("fnstcw %1\n fldcw %5\n fldt %3\n fldt %4\n fnclex\n" INSN "\n" \
                         "fnstsw %2\n fnclex\n fstpt %0\n fnclex\n fldcw %1\n"           \
                         : "=m"(r), "=m"(old), "=m"(sw) : "m"(a), "m"(b), "m"(cw)       \
                         : "st", "st(1)");                                              \
        return {{r.m, r.se}, sw};                                                       \
    }
HOSTPOP(h_atan, "fpatan")
HOSTPOP(h_yl2x, "fyl2x")
HOSTPOP(h_yl2xp1, "fyl2xp1")

static Host s_sin(Value a, Value, uint16_t cw) { return Soft(soft80::sine(a, cw)); }
static Host s_cos(Value a, Value, uint16_t cw) { return Soft(soft80::cosine(a, cw)); }
static Host s_tan(Value a, Value, uint16_t cw) { return Soft(soft80::tangent(a, cw)); }
static Host s_2xm1(Value a, Value, uint16_t cw) { return Soft(soft80::exponential(a, cw)); }
static Host s_atan(Value y, Value x, uint16_t cw) { return Soft(soft80::arctangent(y, x, cw)); }
static Host s_yl2x(Value y, Value x, uint16_t cw) { return Soft(soft80::logarithm(y, x, cw)); }
static Host s_yl2xp1(Value y, Value x, uint16_t cw) { return Soft(soft80::logarithm1p(y, x, cw)); }

typedef __float128 Quad;
static Quad ToQuad(Value a)
{
    const int e = a.se & 0x7FFF;
    const Quad v = ldexpq(static_cast<Quad>(a.m), (e ? e : 1) - 16383 - 63);
    return Negative(a) ? -v : v;
}

// with the pi of 66 bits. fmodq is exact
static Quad Reduced(Quad x, int& quadrant)
{
    const Quad half_pi = ldexpq(static_cast<Quad>(0xC90FDAA22168C234ULL), -63) + ldexpq(static_cast<Quad>(3), -65);
    const Quad rest = fmodq(x, 4 * half_pi);
    const Quad n = rintq(rest / half_pi);
    quadrant = static_cast<int>(n) & 3;
    return rest - n * half_pi;
}
static Quad q_sin(Value a, Value)
{
    int q; const Quad r = Reduced(ToQuad(a), q);
    const Quad v = (q & 1) ? cosq(r) : sinq(r);
    return (q & 2) ? -v : v;
}
static Quad q_cos(Value a, Value)
{
    int q; const Quad r = Reduced(ToQuad(a), q);
    const Quad v = (q & 1) ? -sinq(r) : cosq(r);
    return (q & 2) ? -v : v;
}
static Quad q_tan(Value a, Value)
{
    int q; const Quad r = Reduced(ToQuad(a), q);
    return (q & 1) ? -cosq(r) / sinq(r) : sinq(r) / cosq(r);
}
static Quad q_2xm1(Value a, Value) { return expm1q(ToQuad(a) * M_LN2q); }
static Quad q_atan(Value y, Value x) { return atan2q(ToQuad(y), ToQuad(x)); }
static Quad q_yl2x(Value y, Value x)
{
    const Quad v = ToQuad(x);
    return ToQuad(y) * ((v > 0.5Q && v < 2 ? log1pq(v - 1) : logq(v)) / M_LN2q);
}
static Quad q_yl2xp1(Value y, Value x) { return ToQuad(y) * log1pq(ToQuad(x)) / M_LN2q; }

// v rounded to 64 bits; false: too near to a border to say, or not in the normal range. up: 0, 1, or -1 if it cannot say
static bool RoundQuad(Quad v, uint16_t cw, Value& result, int& up)
{
    if (!finiteq(v) || v == 0) return false;
    const bool sign = v < 0;
    int e;
    const Quad m = ldexpq(frexpq(sign ? -v : v, &e), 64);
    if (e < -16300 || e > 16380) return false;
    const Quad below = floorq(m), rest = m - below, near = 1e-11Q;
    const int rounding = (cw >> 10) & 3;
    if (rounding == 0 ? fabsq(rest - 0.5Q) < near : (rest < near || rest > 1 - near)) return false;
    up = rounding == 0 ? rest > 0.5Q : rounding == (sign ? 1 : 2);
    const bool unknown = rest < near || rest > 1 - near;
    uint64_t bits = static_cast<uint64_t>(below);
    int exponent = e + 16382;
    if (up && ++bits == 0) { bits = 0x8000000000000000ULL; ++exponent; }
    result = {bits, static_cast<uint16_t>(exponent | (sign ? 0x8000 : 0))};
    if (unknown) up = -1;
    return true;
}

static Value WithExponent(int e) { return {RandomSignificand(), static_cast<uint16_t>((e + 16383) | ((Random() & 1) ? 0x8000 : 0))}; }
static int Range(int from, int to) { return from + static_cast<int>(Random() % static_cast<unsigned>(to - from + 1)); }

static void AngleArguments(Value& a, Value&)
{
    switch (Random() % 8) {
    case 0: a = WithExponent(Range(-70, -1)); break;
    case 1: a = WithExponent(Range(2, 62)); break;
    case 2: case 3: { // near a multiple of pi/2
        const Quad v = static_cast<Quad>(1 + Random() % (Random() % 2 ? 12 : 100000)) * M_PI_2q;
        int up;
        if (!RoundQuad(v, 0x37F, a, up)) a = {0, 0};
        a.m += Random() % 3;
        break;
    }
    case 4: a = RandomValue(1); if ((a.se & 0x7FFF) >= 16383 + 63) a.se = 0x3FFF; break;
    default: a = WithExponent(Range(-4, 5)); break;
    }
}
static void ExponentialArguments(Value& a, Value&)
{
    switch (Random() % 8) {
    case 0: a = RandomValue(0x3FFE); break;
    case 1: a = WithExponent(Range(-80, -1)); break;
    case 2: a = {static_cast<uint64_t>(1 + Random() % 31) << 59, 0x3FFF}; // k/16 +- a little
        while (!(a.m >> 63)) { a.m <<= 1; --a.se; }
        a.m += Random() % 3; if (Random() & 1) a.se |= 0x8000;
        break;
    default: a = WithExponent(Range(-6, -1)); break;
    }
}
static void ArctangentArguments(Value& y, Value& x)
{
    if (Random() % 6 == 0) { y = RandomValue(0x3FFF); x = RandomValue(0x3FFF); return; }
    const int e = Range(-8000, 8000);
    y = WithExponent(e);
    x = WithExponent(e + (Random() % 4 ? Range(-7, 7) : Range(-130, 130)));
    if (Random() % 16 == 0) x.m = y.m;
}
static void LogarithmArguments(Value& y, Value& x)
{
    y = Random() % 8 ? WithExponent(Range(-20, 20)) : RandomValue(0x3FFF);
    switch (Random() % 8) {
    case 0: x = RandomValue(0x3FFF); break;
    case 1: x = {0x8000000000000000ULL + (Random() >> Range(1, 63)), 0x3FFF}; break;        // a little above 1
    case 2: x = {~(Random() >> Range(1, 63)), 0x3FFE}; break;                               // and below
    case 3: x = WithExponent(Range(-16000, 16000)); break;
    case 4: x = {Random() | 0x8000000000000000ULL, static_cast<uint16_t>(0x3FFE + Random() % 2)}; break;
    default: x = WithExponent(Range(-10, 10)); break;
    }
    x.se &= 0x7FFF;
}
static void Logarithm1pArguments(Value& y, Value& x)
{
    y = Random() % 8 ? WithExponent(Range(-20, 20)) : RandomValue(0x3FFF);
    switch (Random() % 8) {
    case 0: x = RandomValue(0x3FFF); break;
    case 1: x = WithExponent(Range(-16000, 16000)); break;
    case 2: x = WithExponent(Range(-130, 130)); break;
    default: x = WithExponent(Range(-10, -1)); break;
    }
}

struct Function {
    const char* name;
    Host (*host)(Value, Value, uint16_t);
    Host (*soft)(Value, Value, uint16_t);
    Quad (*exact)(Value, Value);
    void (*arguments)(Value&, Value&);
};
static const Function functions[] = {
    {"FSIN", h_sin, s_sin, q_sin, AngleArguments},
    {"FCOS", h_cos, s_cos, q_cos, AngleArguments},
    {"FPTAN", h_tan, s_tan, q_tan, AngleArguments},
    {"F2XM1", h_2xm1, s_2xm1, q_2xm1, ExponentialArguments},
    {"FPATAN", h_atan, s_atan, q_atan, ArctangentArguments},
    {"FYL2X", h_yl2x, s_yl2x, q_yl2x, LogarithmArguments},
    {"FYL2XP1", h_yl2xp1, s_yl2xp1, q_yl2xp1, Logarithm1pArguments},
};

/* Two checks: the result has to be the correctly rounded one of the 113-bit function (where that can say it), and not more
 * than one unit in the last place from the one of the CPU, with the same exception flags */
static unsigned long TestFunctions(unsigned long count, const char* only)
{
    unsigned long wrong_all = 0;
    for (const auto& f : functions) {
        if (only && strcmp(only, f.name)) continue;
        unsigned long rounded = 0, wrong = 0, same = 0, near = 0, far = 0, flags = 0;
        for (unsigned long i = 0; i < count; i++) {
            Value a = {0, 0}, b = {0, 0};
            f.arguments(a, b);
            const uint16_t cw = 0x37F | static_cast<uint16_t>((Random() & 3) << 10);
            const Host s = f.soft(a, b, cw), h = f.host(a, b, cw);
            const auto print = [&](const char* what, Value v, unsigned sw) {
                printf("%s cw=%04X  %04X:%016llX  %04X:%016llX  %s %04X:%016llX %04X  soft %04X:%016llX %04X\n", f.name, cw,
                       a.se, (unsigned long long)a.m, b.se, (unsigned long long)b.m, what, v.se, (unsigned long long)v.m, sw,
                       s.v.se, (unsigned long long)s.v.m, s.sw);
            };
            Value v; int up;
            const bool defined = !(f.soft == s_2xm1 && (a.se & 0x7FFF) >= 0x3FFF) && !(f.soft == s_yl2xp1 && b.se >= 0xBFFF);
            if (defined && (s.sw & 0x20) && !Infinite(a) && !Infinite(b) && RoundQuad(f.exact(a, b), cw, v, up)) {
                ++rounded;
                if (v.m != s.v.m || v.se != s.v.se || (up >= 0 && up != ((s.sw & C1) != 0))) {
                    if (++wrong <= 5) print("exact", v, up > 0 ? C1 : 0);
                }
            }
            const int64_t distance = static_cast<int64_t>(h.v.m - s.v.m);
            if (h.v.m == s.v.m && h.v.se == s.v.se) ++same;
            else if ((h.v.se == s.v.se && (distance == 1 || distance == -1)) ||
                     (h.v.m == ~0ULL && s.v.m == 1ULL << 63 && s.v.se == h.v.se + 1) ||
                     (s.v.m == ~0ULL && h.v.m == 1ULL << 63 && h.v.se == s.v.se + 1)) ++near;
            else if (++far <= 5) print("x87", h.v, h.sw & EX);
            if ((h.sw ^ s.sw) & EX && ++flags <= 5) print("x87 flags", h.v, h.sw & EX);
        }
        printf("%-8s %lu tests: %lu checked with 113 bits, %lu wrong; x87: %lu the same, %lu one bit apart, %lu more, "
               "%lu with other flags\n", f.name, count, rounded, wrong, same, near, far, flags);
        wrong_all += wrong + far;
    }
    return wrong_all;
}

int main(int argc, char** argv)
{
    unsigned long count = argc > 1 ? strtoul(argv[1], nullptr, 0) : 2000000;
    state = argc > 2 ? strtoull(argv[2], nullptr, 0) : 1;
    const char* only = argc > 3 ? argv[3] : nullptr;
    unsigned long wrong_all = 0;

    if (argc > 1 && !strcmp(argv[1], "bench")) { // ns for one operation, operands from a table
        static Value table[1024];
        for (auto& v : table) v = {RandomSignificand(), static_cast<uint16_t>(0x3FFF + Random() % 40 - 20)};
        for (const auto& op : operations) {
            for (int host = 0; host < 2; host++) {
                const auto f = host ? op.host : op.soft;
                uint64_t sum = 0;
                const clock_t start = clock();
                for (int i = 0; i < 5000000; i++) sum += f(table[i & 1023], table[(i * 7 + 1) & 1023], 0x37F).v.m;
                printf("%-17s %-4s %6.1f ns%s", op.name, host ? "x87" : "soft",
                       double(clock() - start) / CLOCKS_PER_SEC / 5000000 * 1e9, host ? (sum ? "\n" : " \n") : "   ");
            }
        }
        for (const auto& f : functions) {
            for (int host = 0; host < 2; host++) {
                const auto function = host ? f.host : f.soft;
                for (auto& v : table) v = {RandomSignificand(), static_cast<uint16_t>(0x3FFE - Random() % 4)};
                uint64_t sum = 0;
                const clock_t start = clock();
                for (int i = 0; i < 1000000; i++) sum += function(table[i & 1023], table[(i * 7 + 1) & 1023], 0x37F).v.m;
                printf("%-17s %-4s %6.1f ns%s", f.name, host ? "x87" : "soft",
                       double(clock() - start) / CLOCKS_PER_SEC / 1000000 * 1e9, host ? (sum ? "\n" : " \n") : "   ");
            }
        }
        return 0;
    }

    for (const auto& op : operations) {
        if (only && strcmp(only, op.name)) continue;
        unsigned long tests = 0, wrong = 0;
        while (tests < count) {
            const int near = 1 + static_cast<int>(Random() % 0x7FFE);
            const Value a = RandomValue(near), b = RandomValue(near);
            if (!op.valid(a, b)) continue;
            ++tests;
            uint16_t cw = 0x7F | static_cast<uint16_t>((Random() & 3) << 10);
            static const uint16_t precision[4] = {0x300, 0x300, 0x200, 0};
            cw |= precision[Random() & 3];
            if (Random() % 4 == 0) cw &= ~static_cast<uint16_t>((Random() & 3) << 3); // overflow, underflow not masked
            const Host h = op.host(a, b, cw), s = op.soft(a, b, cw);
            if (h.v.m == s.v.m && h.v.se == s.v.se && !((h.sw ^ s.sw) & op.mask)) continue;
            if (++wrong <= 10)
                printf("%s cw=%04X  %04X:%016llX  %04X:%016llX  x87 %04X:%016llX %04X  soft %04X:%016llX %04X\n", op.name, cw,
                       a.se, (unsigned long long)a.m, b.se, (unsigned long long)b.m, h.v.se, (unsigned long long)h.v.m,
                       h.sw & op.mask, s.v.se, (unsigned long long)s.v.m, s.sw & op.mask);
        }
        printf("%-17s %lu tests, %lu wrong\n", op.name, tests, wrong);
        wrong_all += wrong;
    }
    wrong_all += TestFunctions(count, only);
    return wrong_all != 0;
}
