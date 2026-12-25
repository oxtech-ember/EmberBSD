/*	$NetBSD: s_fmaf.c,v 1.3 2017/05/06 18:02:52 christos Exp $	*/

/*-
 * Copyright (c) 2005-2011 David Schultz <das@FreeBSD.ORG>
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

#include <sys/cdefs.h>
#if 0
__FBSDID("$FreeBSD: src/lib/msun/src/s_fmaf.c,v 1.3 2011/10/15 04:16:58 das Exp $");
#else
__RCSID("$NetBSD: s_fmaf.c,v 1.3 2017/05/06 18:02:52 christos Exp $");
#endif

#include "namespace.h"

#include <fenv.h>

#include "math.h"
#include "math_private.h"

#if defined(__arm__) && defined(__ARM_PCS_VFP)
__strong_alias(_fmaf, fmaf)
#endif

/*
 * Fused multiply-add: Compute x * y + z with a single rounding error.
 *
 * The product is exact in double.  The sum is rounded to odd: when it is
 * inexact, take the one of the two enclosing doubles whose last bit is
 * set.  Such a value is never a halfway case of a shorter format, so the
 * conversion to float rounds correctly, to subnormal numbers too, where
 * fewer bits remain than in a normal float.
 */
float
fmaf(float x, float y, float z)
{
	volatile double sum, t, ez, exy;
	double xy, result, err;
	uint32_t hr, lr;

	xy = (double)x * y;
	sum = xy + z;
	result = sum;
	EXTRACT_WORDS(hr, lr, result);
	if ((lr & 1) != 0 ||			/* odd already */
	    (hr & 0x7ff00000) == 0x7ff00000 ||	/* Inf or NaN */
	    fegetround() != FE_TONEAREST)	/* rounds twice the same way */
		return (result);

	/* The error of the sum (Knuth's TwoSum); its sign is used. */
	t = sum - xy;
	ez = z - t;
	exy = sum - t;
	exy = xy - exy;
	err = exy + ez;
	if (err == 0)
		return (result);

	/* Step to the neighbour on the side of the exact sum. */
	if ((err > 0) == (result > 0))
		lr++;
	else if (lr-- == 0)
		SET_HIGH_WORD(result, hr - 1);
	SET_LOW_WORD(result, lr);
	return (result);
}
