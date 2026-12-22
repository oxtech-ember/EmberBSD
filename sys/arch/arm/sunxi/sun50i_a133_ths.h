/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#ifndef _SUN50I_A133_THS_H
#define _SUN50I_A133_THS_H

/*
 * Origin: EmberBSD (AI-assisted); A100/A133 thermal sensor math.
 * Values from Linux sun8i_thermal (sun50i_a100_ths).
 */

#define	A133_THS_NSENSORS	3	/* CPU, GPU, DDR */
#define	A133_THS_EFUSE_OFFSET	0x14	/* 8 bytes of calibration */
#define	A133_THS_OFFSET		187744
#define	A133_THS_SCALE		672	/* per 10 register steps */
#define	A133_THS_FT_DEVIATION	8000
#define	A133_THS_CDATA_DEFAULT	0x800
#define	A133_THS_CODE_MASK	0xfff

/* Millicelsius of a raw code, before the factory deviation. */
static inline int
sun50i_a133_ths_calc(uint32_t code)
{

	return A133_THS_OFFSET -
	    (int)(code & A133_THS_CODE_MASK) * A133_THS_SCALE / 10;
}

static inline int
sun50i_a133_ths_temp(uint32_t code)
{

	return sun50i_a133_ths_calc(code) + A133_THS_FT_DEVIATION;
}

/*
 * Calibration register value of sensor n from the two EFUSE words.
 * Returns false when the part has no calibration for it.
 */
static inline bool
sun50i_a133_ths_cdata(const uint32_t efuse[2], u_int n, uint32_t *cdata)
{
	const uint32_t ft = efuse[0] & A133_THS_CODE_MASK;
	uint32_t code;

	if ((efuse[0] & 0xffff) == 0 || n >= A133_THS_NSENSORS)
		return false;
	code = n == 0 ? efuse[0] >> 16 :
	    n == 1 ? efuse[1] : efuse[1] >> 16;
	code &= A133_THS_CODE_MASK;
	if (code == 0)
		return false;

	/* The factory temperature is in tenths of a degree. */
	const int value = A133_THS_CDATA_DEFAULT -
	    (sun50i_a133_ths_calc(code) - (int)ft * 100) * 10 /
	    A133_THS_SCALE;
	if (value < 0 || value > A133_THS_CODE_MASK)
		return false;
	*cdata = value;
	return true;
}

#if defined(_KERNEL)
/* True when all sensors run with factory calibration. */
bool	sun50i_a133_ths_ready(void);
#endif

#endif /* !_SUN50I_A133_THS_H */
