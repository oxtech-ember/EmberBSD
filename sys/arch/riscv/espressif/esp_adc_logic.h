/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * The numbers of the ESP32-S31 ADC, apart from the registers, for the host test.
 *
 * A result goes from 0 (-2 V) to 4393 (+2 V), and the middle is 0 V.  The even
 * channels are the negative inputs of the converter, and the odd channels are
 * the positive inputs, so an even channel counts down from the middle.
 *
 * The factory measured the line x = k * V + b of the inputs.  Block 9 of the
 * eFuses has k in 1/10000 and b in 1/10000 mV, if the version of the block in the
 * eFuses is 2 to 99.  The formats are those of ESP-IDF v6.1,
 * components/efuse/esp32s31/{esp_efuse_table.csv,esp_efuse_rtc_calib.c} and
 * components/esp_adc/esp32s31/adc_cali_line_fitting.c (Apache-2.0).
 */
#ifndef _RISCV_ESPRESSIF_ESP_ADC_LOGIC_H_
#define _RISCV_ESPRESSIF_ESP_ADC_LOGIC_H_

#define ESPADC_FULL	4393	/* the result of +2 V */
#define ESPADC_ZERO	2197	/* the result of 0 V */
#define ESPADC_MAX	2000000	/* microvolts */
#define ESPADC_SCALE	10000

struct espadc_line {
	int32_t	k;
	int32_t	b;
};

/* mac3 is word 3 of the eFuse block 1; cal has the words 0 and 1 of block 9. */
static inline struct espadc_line
espadc_line(uint32_t mac3, const uint32_t cal[2], bool negative)
{
	const uint32_t minor = (mac3 >> 26) & 7, major = (mac3 >> 29) & 3;
	struct espadc_line line = { ESPADC_SCALE, 0 };
	uint32_t k, b;

	if (major != 0 || minor < 2)
		return line;
	if (negative) {
		k = cal[1] >> 10;
		b = cal[1] >> 21;
	} else {
		k = cal[0] >> 21;
		b = cal[1];
	}
	line.k = 8500 + (int32_t)(k & 0x7ff);
	line.b = (int32_t)(b & 0x1ff);
	if (b & 0x200)
		line.b = -line.b;
	return line;
}

/*
 * sum is the sum of n results.  The converter does not see how much a voltage is
 * above its range, so the end of the range is always 2 V, with each line.
 */
static inline int32_t
espadc_microvolts(uint32_t sum, uint32_t n, bool negative,
    struct espadc_line line)
{
	const int64_t middle = (int64_t)ESPADC_ZERO * n;
	int64_t v = negative ? middle - sum : (int64_t)sum - middle;

	/* A small offset can put a result of 0 V at the other side. */
	if (v < 0)
		v = 0;
	if (v >= (int64_t)(ESPADC_FULL - ESPADC_ZERO) * n)
		return ESPADC_MAX;
	/* One step is 4000 / 4393 mV. */
	v = v * 4000000 / ESPADC_FULL;
	v = (v * ESPADC_SCALE - (int64_t)line.b * 1000 * n) / line.k / n;
	return v < 0 ? 0 : v > ESPADC_MAX ? ESPADC_MAX : (int32_t)v;
}

#endif
