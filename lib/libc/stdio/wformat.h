/*-
 * Copyright (c) 2026 The aiBSD contributors
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * Parse the part after 'w' in a C23 wN or wfN modifier.
 * The caller supplies its format pointer type and length flags.
 * Exact and least-width types have the same sizes on these targets.
 */
static int
__wparse(wfmt_t *fmtp, int hh, int h, int l, int ll)
{
	wfmt_t fmt = *fmtp;
	int bits = 0, fast = *fmt == 'f';

	if (fast)
		fmt++;
	if (*fmt < '1' || *fmt > '9')
		return -1;
	do {
		bits = bits * 10 + (*fmt++ - '0');
		if (bits > 64)
			return -1;
	} while (*fmt >= '0' && *fmt <= '9');
	*fmtp = fmt;

/* Match the declared type even when int and long have the same size. */
#define WFLAG(t) _Generic((t)0, signed char: hh, short: h, int: 0, \
    long: l, long long: ll)
	switch (bits) {
	case 8:
		return fast ? WFLAG(int_fast8_t) : WFLAG(int8_t);
	case 16:
		return fast ? WFLAG(int_fast16_t) : WFLAG(int16_t);
	case 32:
		return fast ? WFLAG(int_fast32_t) : WFLAG(int32_t);
	case 64:
		return fast ? WFLAG(int_fast64_t) : WFLAG(int64_t);
	default:
		return -1;
	}
#undef WFLAG
}
