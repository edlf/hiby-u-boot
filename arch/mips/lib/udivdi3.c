/* SPDX-License-Identifier: GPL-2.0 */
/*
 * 64-bit division helpers gcc calls on 32-bit MIPS: unsigned and signed
 * quotient and remainder (__udivdi3, __umoddi3, __divdi3, __moddi3).
 * A divisor that fits 32 bits goes through __div64_32(); a wider one,
 * whose quotient then fits 32 bits, by shift and subtract.
 */

#include "libgcc.h"

#if BITS_PER_LONG == 32

#include <div64.h>
#include <linux/types.h>

static u64 udivmod64(u64 n, u64 d, u64 *rem)
{
	u64 q = 0, bit = 1;

	if (!d) {
		/* as the hardware would trap: nothing sensible to return */
		if (rem)
			*rem = n;
		return 0;
	}

	if (!(d >> 32)) {
		u64 t = n;
		u32 r = __div64_32(&t, (u32)d);

		if (rem)
			*rem = r;
		return t;
	}

	while (!(d >> 63) && d < n) {
		d <<= 1;
		bit <<= 1;
	}
	while (bit) {
		if (n >= d) {
			n -= d;
			q |= bit;
		}
		d >>= 1;
		bit >>= 1;
	}
	if (rem)
		*rem = n;
	return q;
}

unsigned long long __udivdi3(unsigned long long a, unsigned long long b)
{
	return udivmod64(a, b, NULL);
}

unsigned long long __umoddi3(unsigned long long a, unsigned long long b)
{
	u64 r;

	udivmod64(a, b, &r);
	return r;
}

/*
 * C semantics: the quotient truncates toward zero, the remainder takes
 * the dividend's sign
 */
long long __divdi3(long long a, long long b)
{
	bool neg = (a < 0) != (b < 0);
	u64 q = udivmod64(a < 0 ? -(u64)a : a, b < 0 ? -(u64)b : b, NULL);

	return neg ? -(long long)q : (long long)q;
}

long long __moddi3(long long a, long long b)
{
	u64 r;

	udivmod64(a < 0 ? -(u64)a : a, b < 0 ? -(u64)b : b, &r);
	return a < 0 ? -(long long)r : (long long)r;
}

#endif /* BITS_PER_LONG == 32 */
