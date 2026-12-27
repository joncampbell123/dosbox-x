/* Compares the x87 arithmetic in software (src/fpu/fpu_soft80.cpp) with the x87 of this computer (x86 only): results,
 * exception flags and condition codes, with random and edge values and all precisions, rounding modes and masks of
 * overflow and underflow. See README.md. */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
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
    return wrong_all != 0;
}
