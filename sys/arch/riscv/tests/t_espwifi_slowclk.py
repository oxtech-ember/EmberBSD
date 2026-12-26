#!/usr/bin/env python3
"""The Wi-Fi library gets the measured period of the slow clock in its scale."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument('--cc', required=True)
a = p.parse_args()
glue = (Path(__file__).resolve().parents[1] /
        'espressif/wifi/glue.c').read_text()
match = re.search(r'\n#define\tSLOWCLK_NOMINAL.*?'
                  r'\nslowclk_cal_get_wrapper\(void\)\n\{.*?\n\}\n', glue, re.S)
assert match, 'slow clock'
code = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#define CONFIG_XTAL_FREQ 40
#define SOC_WIFI_LIGHT_SLEEP_CLK_WIDTH 12
#define CLK_CAL_RC_SLOW 0
/* Each flag and field has a register of its own. */
enum { START, CYCLING, READY, TIMEOUT, THRES, MAX, VALUE, REGS };
static uint32_t regs[REGS], result;
static unsigned now, started, errors;
#define TIMG_RTCCALICFG_REG(n) 0
#define TIMG_RTCCALICFG1_REG(n) 0
#define TIMG_RTCCALICFG2_REG(n) 0
#define TIMG_RTC_CALI_START (1U << START)
#define TIMG_RTC_CALI_START_CYCLING (1U << CYCLING)
#define TIMG_RTC_CALI_RDY (1U << READY)
#define TIMG_RTC_CALI_TIMEOUT (1U << TIMEOUT)
#define TIMG_RTC_CALI_TIMEOUT_THRES THRES
#define TIMG_RTC_CALI_MAX MAX
#define TIMG_RTC_CALI_VALUE VALUE
static void flags(uint32_t mask, uint32_t value)
{
	for (int i = 0; i < REGS; i++)
		if ((mask & 1U << i) != 0)
			regs[i] = value;
	if ((mask & TIMG_RTC_CALI_START) != 0 && value != 0)
		started = now;
}
static uint32_t get_flag(uint32_t mask)
{
	for (int i = 0; i < REGS; i++)
		if (mask == 1U << i)
			return regs[i];
	assert(!"one flag");
	return 0;
}
#define SET_PERI_REG_MASK(r, m) ((void)(r), flags(m, 1))
#define CLEAR_PERI_REG_MASK(r, m) ((void)(r), flags(m, 0))
#define GET_PERI_REG_MASK(r, m) ((void)(r), get_flag(m))
#define REG_SET_FIELD(r, f, v) ((void)(r), regs[f] = (v))
#define REG_GET_FIELD(r, f) ((void)(r), regs[f])
static void _timg_ll_enable_bus_clock(int group, bool on)
{ assert(group == 0 && on); }
static void clk_ll_freq_calulation_set_target(int clock)
{ assert(clock == CLK_CAL_RC_SLOW); }
static void clk_ll_freq_calculation_set_divider(int d) { assert(d == 1); }
static void esp_rom_delay_us(uint32_t us)
{
	now += us;
	if (regs[CYCLING] != 0 && regs[THRES] == 1)
		regs[TIMEOUT] = 1;
	/* The new result replaces an old one when all cycles are counted. */
	if (regs[START] != 0 && result != 0 &&
	    now - started >= result / CONFIG_XTAL_FREQ) {
		regs[READY] = 1;
		regs[VALUE] = result;
	}
}
#define espwifi_os_log(...) ((void)0)
#define espwifi_os_error(...) (errors++)
''' + match.group() + r'''
static uint32_t measure(uint32_t cycles, uint32_t old)
{
	now = errors = 0;
	result = cycles;
	slowclk_period = SLOWCLK_NOMINAL;
	for (int i = 0; i < REGS; i++)
		regs[i] = 0;
	regs[CYCLING] = 1;
	regs[READY] = old != 0;
	regs[VALUE] = old;
	slowclk_calibrate();
	assert(regs[CYCLING] == 0 && regs[START] == 0 && now < 30000);
	return slowclk_cal_get_wrapper();
}
int main(void)
{
	/* 136 kHz: 7.353 us in units of 1/4096 us. */
	assert(slowclk_cal_get_wrapper() == 30117);
	/* 1024 cycles of 128 kHz are 8 ms, thus 320000 cycles of 40 MHz. */
	assert(measure(320000, 0) == 8000 * 4096 / 1024 && errors == 0);
	assert(measure(320000, 290000) == 32000 && errors == 0);
	/* No result, or the result of another clock: the nominal value. */
	assert(measure(0, 0) == 30117 && errors == 1);
	assert(measure(1000, 0) == 30117 && errors == 1);
	return 0;
}
'''
with tempfile.TemporaryDirectory() as td:
    c = Path(td) / 'slowclk.c'
    out = Path(td) / 'slowclk'
    c.write_text(code)
    subprocess.run([a.cc, '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', str(c), '-o', str(out)],
                   check=True)
    subprocess.run([str(out)], check=True)
print('slow clock: PASS')
