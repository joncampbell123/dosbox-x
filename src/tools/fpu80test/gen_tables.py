#!/usr/bin/env python3
"""Makes src/fpu/fpu_soft80_tables.h, the constants of the sine, arctangent, logarithm and exponential functions in
fpu_soft80.cpp. Needs mpmath. usage: gen_tables.py > ../../fpu/fpu_soft80_tables.h"""
from mpmath import mp, mpf, atan, factorial, log, nint, pi
mp.prec = 300

def fixed(v):  # units of 2^-128
    n = int(nint(v * mpf(2) ** 128))
    assert 0 <= n < 1 << 128
    return '{0x%016XULL, 0x%016XULL}' % (n >> 64, n & (1 << 64) - 1)

def table(name, comment, values):
    print('// ' + comment)
    print('constexpr Wide %s[%d] = {' % (name, len(values)))
    for v in values:
        print('    %s,' % fixed(v))
    print('};\n')

print('''// Made by src/tools/fpu80test/gen_tables.py. Numbers are in units of 2^-128, if nothing else is said

#ifndef DOSBOX_FPU_SOFT80_TABLES_H
#define DOSBOX_FPU_SOFT80_TABLES_H
''')
table('SineSeries', '1/3!, 1/5!, 1/7! ...', [1 / factorial(2 * k + 1) for k in range(1, 18)])
table('CosineSeries', '1/2!, 1/4!, 1/6! ...', [1 / factorial(2 * k) for k in range(1, 18)])
table('ExponentialSeries', '1/2!, 1/3!, 1/4! ...', [1 / factorial(k + 1) for k in range(1, 20)])
table('OddSeries', '1/3, 1/5, 1/7 ...', [mpf(1) / (2 * k + 1) for k in range(1, 15)])
table('Arctangent', 'atan(j/16)', [atan(mpf(j) / 16) for j in range(17)])
table('Logarithm', '|log2(j/32)| from j = 22 on', [abs(log(mpf(j) / 32, 2)) for j in range(22, 47)])
table('Power', '|2^(j/16) - 1| from j = -16 on', [abs(mpf(2) ** (mpf(j) / 16) - 1) for j in range(-16, 16)])
print('constexpr Wide Ln2 = %s;' % fixed(log(2)))
print('constexpr Wide TwoOverLn2 = %s;    // units of 2^-126' % fixed(2 / log(2) / 4))
print('constexpr Wide Pi = %s;            // units of 2^-126' % fixed(pi / 4))
print('\n#endif')
