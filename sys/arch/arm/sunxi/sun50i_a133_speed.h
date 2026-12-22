/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#ifndef _SUN50I_A133_SPEED_H
#define _SUN50I_A133_SPEED_H

/*
 * Origin: EmberBSD (AI-assisted); A133 CPU speed class.
 * The rules reproduce sun50iw10_nvmem_xlate() of the factory Linux 4.9.170
 * kernel of the YS-M33 board (checked by disassembly; the same rules are in
 * the Allwinner linux-4.9 BSP).  The class selects the voltage column
 * "opp-microvolt-<class>" of the vendor operating points.
 */

/* SID EFUSE words that the class uses (byte offsets). */
#define	A133_SID_SPEED		0x00
#define	A133_SID_BIN		0x1c	/* bits 15:12 bin, 11:0 ICPU */
#define	A133_SID_PCPU		0x20	/* bits 11:0 PCPU */
/* SoC revision: system controller register, bits 2:0. */
#define	A133_SYSCON_VER_ADDR	0x03000024

#define	A133_CLASS_LEN		3

/*
 * Write the class name to name.  Return false when the speed code is not one
 * that the factory kernel knows; the caller must then stay at safe points.
 */
static inline bool
sun50i_a133_speed_decode(uint32_t speed_word, uint32_t bin_word,
    uint32_t pcpu_word, uint32_t rev, char name[A133_CLASS_LEN])
{
	/* The factory kernel calls revisions 0, 3 and 4 older than "F". */
	const u_int ver = rev & 7;
	const bool old = ver == 0 || ver == 3 || ver == 4;
	const u_int speed = speed_word & 0xffff;
	const u_int bin = (bin_word & 0xffff) >> 12;
	const u_int icpu = bin_word & 0xfff;
	const u_int pcpu = pcpu_word & 0xfff;
	char family = 'b';
	bool known = true;
	u_int value;

	value = bin == 4 ? (old ? 1 : 3) : (old ? 0 : 2);

	switch (speed) {
	case 0x8000:
		family = 'c';
		value = 0;
		break;
	case 0x0800:
		if (!old && pcpu > 3050 && icpu >= 140 && icpu < 240) {
			family = 'c';
			value = 0;
		}
		break;
	case 0x0200:
	case 0x0600:
	case 0x0620:
	case 0x0640:
	case 0x1000:
	case 0x1400:
	case 0x2000:
	case 0x4000:
		break;
	default:
		known = speed == 0x0400;
		family = 'a';
		if (!old && pcpu >= 2900 && icpu >= 260 && icpu < 360)
			value = 6;
		else if (bin == 2)
			value = old ? 1 : 4;
		else if (bin == 4)
			value = old ? 2 : 5;
		else
			value = old ? 0 : 3;
		if (old && icpu >= 84 && icpu < 160 &&
		    pcpu >= 2900 && pcpu < 3100)
			value = 0;
		break;
	}

	name[0] = family;
	name[1] = '0' + value;
	name[2] = '\0';
	return known;
}

/* Points above this need a known class and calibrated sensors. */
#define	A133_SAFE_HZ		1008000000ULL

/* "a3" has the highest voltages up to A133_SAFE_HZ. */
static inline const char *
sun50i_a133_opp_column(const char *name, bool known)
{

	return known ? name : "a3";
}

static inline bool
sun50i_a133_opp_allowed(uint64_t rate, bool has_voltage, bool known,
    bool sensors)
{

	if (!has_voltage)
		return false;
	return rate <= A133_SAFE_HZ || (known && sensors);
}

#if defined(_KERNEL)
int	sun50i_a133_speed_class(char [A133_CLASS_LEN], bool *, uint32_t [4]);
#endif

#endif /* !_SUN50I_A133_SPEED_H */
