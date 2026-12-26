#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Run the ESP32-S31 ADC driver with a model of its registers."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

HERE = Path(__file__).resolve().parents[1] / 'espressif'
MODEL = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef unsigned int u_int;
typedef uint32_t bus_size_t;
#define __BIT(n) (UINT32_C(1) << (n))
#define __BITS(m, n) ((__BIT(m) - 1 + __BIT(m)) & ~(__BIT(n) - 1))
#define __LOWEST_SET_BIT(m) ((m) & -(m))
#define __SHIFTIN(v, m) ((uint32_t)(v) * __LOWEST_SET_BIT(m))
#define __SHIFTOUT(v, m) (((v) & (m)) / __LOWEST_SET_BIT(m))
enum { ENVSYS_SVALID = 1, ENVSYS_SINVALID };
typedef struct { int state; int32_t value_cur, private; } envsys_data_t;
struct sysmon_envsys { void *sme_cookie; };
struct syscon { uint32_t regs[0x400]; };
struct espadc_softc { struct espadc_line sc_line[2]; };
static uint32_t adc[0x100], ana[0x400], raw = 2197;
static uint8_t sar1[256] = { 0x1d, 0x80, 8 };
static unsigned starts, now, ref_on;
static bool dead, deaf, powered;
static void delay(u_int us) { now += us; }
static uint32_t adc_read(uint32_t r) { return adc[r / 4]; }
static void adc_write(uint32_t r, uint32_t v);
static uint32_t ana_read(uint32_t r) { return ana[r / 4]; }
static void ana_write(uint32_t r, uint32_t v);
#define ADC_READ(sc, r) ((void)(sc), adc_read(r))
#define ADC_WRITE(sc, r, v) ((void)(sc), adc_write(r, v))
#define ANA_READ(sc, r) ((void)(sc), ana_read(r))
#define ANA_WRITE(sc, r, v) ((void)(sc), ana_write(r, v))
#define syscon_lock(s) ((void)(s))
#define syscon_unlock(s) ((void)(s))
#define syscon_read_4(s, r) ((s)->regs[(r) / 4])
#define syscon_write_4(s, r, v) ((s)->regs[(r) / 4] = (v))
'''
MAIN = r'''
static void
adc_write(uint32_t r, uint32_t v)
{
	if (r == ADC_INT_CLR) {
		adc[ADC_INT_RAW / 4] &= ~v;
		return;
	}
	if (r == ADC_REF_CONTROL && (v & ADC_REF_ON) != 0 && (v & ADC_REF_DELAY) == 0)
		ref_on = now;
	if (r == ADC_REF_CONTROL && (v & ADC_REF_DELAY) != 0)
		assert(now - ref_on >= 600);
	adc[r / 4] = v;
	if (r != ADC_CTRL0)
		return;
	powered = (v & ADC_POWER) == ADC_POWER_ON;
	if ((v & ADC_START) == 0)
		return;
	assert(powered && (v & ADC_TRIGGER) == ADC_TRIGGER_SOFTWARE);
	assert((v & (ADC_STOP | ADC_CONTINUE | ADC_PATTERN_LEN | ADC_PATTERN_CLEAR)) == 0);
	assert((adc[ADC_INT_RAW / 4] & ADC_INT_DONE) == 0);
	starts++;
	if (!dead) {
		adc[ADC_DATA / 4] = raw | __BIT(20);
		adc[ADC_INT_RAW / 4] |= ADC_INT_DONE;
	}
}

static void
ana_write(uint32_t r, uint32_t v)
{
	const bool host0 = (ana[ANA_BLOCK_HOST0 / 4] & ANA_BLOCK_HOST0_SAR1) != 0;

	ana[r / 4] = v;
	if (r != ANA_CMD(0) && r != ANA_CMD(1))
		return;
	assert(r == ANA_CMD(host0 ? 0 : 1));
	assert((ana[ANA_CLK_CONF / 4] & ANA_CLK_BUS) != 0);
	assert(ana[ANA_BLOCK_OFF / 4] == 0xfffdff && (v & ANA_CMD_BLOCK) == ANA_SAR1);
	assert(powered);
	if (deaf) {
		ana[r / 4] |= ANA_CMD_BUSY;
		return;
	}
	if ((v & ANA_CMD_WRITE) != 0)
		sar1[__SHIFTOUT(v, ANA_CMD_REG)] = __SHIFTOUT(v, ANA_CMD_DATA);
	ana[r / 4] = (v & 0xffff) | (uint32_t)sar1[__SHIFTOUT(v, ANA_CMD_REG)] << 16;
}

static int32_t
measure(struct espadc_softc *sc, int channel, uint32_t code)
{
	struct sysmon_envsys sme = { .sme_cookie = sc };
	envsys_data_t data = { .private = channel };

	raw = code;
	espadc_refresh(&sme, &data);
	assert(adc[ADC_PATTERN1 / 4] == (uint32_t)channel << 20);
	return data.state == ENVSYS_SVALID ? data.value_cur : -1;
}

int
main(void)
{
	/* Block 1 has version 0.2; the slopes are 1.0100 and 0.9900. */
	const uint32_t factory = 2 << 26;
	const uint32_t cal[2] = { UINT32_C(1600) << 21 | 0x1fffff,
	    100 | UINT32_C(1400) << 10 | UINT32_C(0x264) << 21 | UINT32_C(1) << 31 };
	struct espadc_softc sc = { .sc_line = { { 10000, 0 }, { 10000, 0 } } };
	struct syscon pmu = { { 0 } };
	struct espadc_line line;

	line = espadc_line(1 << 26, cal, false);
	assert(line.k == 10000 && line.b == 0);
	line = espadc_line(factory | 1 << 29, cal, true);
	assert(line.k == 10000 && line.b == 0);
	line = espadc_line(factory, cal, false);
	assert(line.k == 10100 && line.b == 100);
	assert(espadc_microvolts(4392 * 16, 16, false, line) == 1978835);
	/* Above the range each line gives 2 V, also a flat one. */
	assert(espadc_microvolts(4393 * 16, 16, false, line) == 2000000);
	line.k = 9700;
	assert(espadc_microvolts(4392 * 16, 16, false, line) == 2000000);
	line = espadc_line(factory, cal, true);
	assert(line.k == 9900 && line.b == -100);

	/* The bus answers only after the power of the converter. */
	espadc_power(&sc, &pmu);
	assert(pmu.regs[PMU_HP_ACTIVE_BIAS / 4] == PMU_BIAS_ON);
	assert(pmu.regs[PMU_ANA_PERI / 4] == (PMU_PERI_BUS_ON | PMU_PERI_BUS_RUN));
	assert((adc[ADC_REF_CONTROL / 4] & (ADC_REF_ON | ADC_REF_PRECHARGE |
	    ADC_REF_DELAY)) == (ADC_REF_ON | ADC_REF_DELAY));
	ana[ANA_CLK_CONF / 4] = 3;
	assert(espadc_select(&sc) && sar1[1] == 0x90 && sar1[0] == 0x1d);
	assert(ana[ANA_CLK_CONF / 4] == 3);
	ana[ANA_BLOCK_HOST0 / 4] = ANA_BLOCK_HOST0_SAR1;
	sar1[1] = 0x35;
	assert(espadc_select(&sc) && sar1[1] == 0x15);
	deaf = true;
	assert(!espadc_select(&sc) && ana[ANA_CLK_CONF / 4] == 3);

	/* Even channels are mirrored, and noise at 0 V is not negative. */
	adc[ADC_CTRL0 / 4] = UINT32_MAX;
	assert(measure(&sc, 5, 2197) == 0 && measure(&sc, 5, 2190) == 0);
	assert(starts == 2 * ESPADC_SAMPLES);
	assert(measure(&sc, 5, 4393) == 2000000 && measure(&sc, 5, 3719) == 1385841);
	assert(measure(&sc, 4, 0) == 2000000 && measure(&sc, 4, 2200) == 0);
	assert(measure(&sc, 4, 4393) == 0);
	dead = true;
	now = 0;
	assert(measure(&sc, 5, 4393) == -1 && now == ESPADC_TIMEOUT_US);
	puts("ESP32-S31 ADC: conversion, calibration, reference and timeouts passed");
	return 0;
}
'''


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--cc', required=True)
    args = parser.parse_args()
    source = (HERE / 'esp_adc.c').read_text()
    # The model has its own access macros, and the test does not run the attach.
    defines = ''.join(re.findall(r'^#define[ \t]+(?!(?:(?:ADC|ANA)_(?:READ|WRITE)|ADC_CTRL2|ADC_TIMER_EN|ADC_CTRL_DATE|ADC_CLK_EN|ESPADC_CHANNELS)\b)'
                                 r'(?:ADC|PMU|ANA|SAR1|ESPADC)_.*\n', source, re.M))
    functions = source[source.index('/* Return the last answer of the bus'):source.index('static int\nespadc_match(')]
    with tempfile.TemporaryDirectory() as work:
        file, program = Path(work) / 'test.c', Path(work) / 'test'
        logic = '#include "esp_adc_logic.h"\n'
        file.write_text(MODEL.replace('struct espadc_softc', logic + 'struct espadc_softc') + defines + functions + MAIN)
        subprocess.run([args.cc, '-std=gnu11', '-Wall', '-Wextra', '-Wunused-macros', '-Werror',
                        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', str(HERE), str(file), '-o', str(program)],
                       check=True)
        subprocess.run([str(program)], check=True)


if __name__ == '__main__':
    main()
