#!/usr/bin/env python3
"""The ESP32-S31 light sleep stops the external RAM first and starts it last."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument('--cc', required=True)
a = p.parse_args()
arch = Path(__file__).resolve().parents[1]
driver = (arch / 'espressif/esp_sleep.c').read_text()


def part(first, last):
    match = re.search(first + r'.*?' + last, driver, re.S)
    assert match, first
    return match.group()


code = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
typedef unsigned int u_int;
#define __BIT(n) (1U << (n))
#define __BITS(m, n) ((uint32_t)(((1ULL << ((m) - (n) + 1)) - 1) << (n)))
#define __LOWEST(m) ((m) & -(m))
#define __SHIFTIN(v, m) ((uint32_t)((v) * __LOWEST(m)))
#define __arraycount(a) (sizeof(a) / sizeof((a)[0]))
#undef __used
#define __used
#define SLEEP_CODE
''' + part(r'#define\tPMU_HP_ACTIVE_CNTL', r'\n\};\n') + \
    part(r'#define\tSPI2_CMD\t', r'(?=\nSLEEP_CODE static void\nespsleep_hold)') + r'''
#define REG(addr) (*reg(addr))
static struct { uint32_t addr, value; } regs[64];
static u_int nregs, sleeps, source;

static uint32_t *slot(uint32_t addr)
{
	u_int i;

	for (i = 0; i < nregs; i++)
		if (regs[i].addr == addr)
			return &regs[i].value;
	assert(nregs < __arraycount(regs));
	regs[nregs].addr = addr;
	return &regs[nregs++].value;
}

static bool held(void)
{
	u_int n, count = 0;

	for (n = 0; n < PSRAM_PINS; n++)
		count += (*slot(PSRAM_PIN(n)) & (n == PSRAM_PIN_DQS ?
		    PSRAM_PIN_DQS_HOLD : PSRAM_PIN_HOLD)) != 0;
	return count == PSRAM_PINS;
}

/* The state of the chip before each access. */
static uint32_t *reg(uint32_t addr)
{
	uint32_t * const cal = slot(HPCLK_PLL_CAL);

	if (*slot(HPCLK_UPDATE) == HPCLK_UPDATE_START) {
		*slot(HPCLK_UPDATE) = 0;
		source = *slot(HPCLK_SOURCE);
		/* The processor needs a calibrated PLL. */
		assert(source == 0 || (*cal & (HPCLK_PLL_CAL_CPU_END |
		    HPCLK_PLL_CAL_CPU_STOP)) == (HPCLK_PLL_CAL_CPU_END |
		    HPCLK_PLL_CAL_CPU_STOP));
	}
	if ((*cal & HPCLK_PLL_CAL_CPU_STOP) == 0)
		*cal |= HPCLK_PLL_CAL_CPU_END;
	if ((*cal & HPCLK_PLL_CAL_MEM_STOP) == 0 &&
	    *slot(LPCLK_MEM_PLL) == (7U | 24U << 3))
		*cal |= HPCLK_PLL_CAL_MEM_END;
	if (*slot(PMU_SLEEP) == PMU_SLEEP_START) {
		*slot(PMU_SLEEP) = 0;
		assert(*slot(PMU_INT_CLR) == (PMU_INT_WAKEUP | PMU_INT_REJECT));
		assert(held() && source == 0);
		assert((*slot(HPCLK_PSRAM) & (HPCLK_PSRAM_SOURCE |
		    HPCLK_PSRAM_EN)) == 0);
		*cal &= ~(HPCLK_PLL_CAL_CPU_END | HPCLK_PLL_CAL_MEM_END);
		*slot(PMU_INT_RAW) = PMU_INT_WAKEUP;
		sleeps++;
	}
	/* The external RAM must not lose its clock while its pins are free. */
	if (!held() && *slot(HPCLK_PSRAM) != 0)
		assert((*slot(HPCLK_PSRAM) & HPCLK_PSRAM_EN) == HPCLK_PSRAM_EN &&
		    (sleeps == 0 || (*cal & HPCLK_PLL_CAL_MEM_END) != 0));
	return slot(addr);
}

''' + part(r'SLEEP_CODE static void\nespsleep_hold', r'(?=\nvoid\tespsleep_enter)') + r'''

static uint32_t table(u_int number)
{
	u_int i;

	for (i = 0; i < __arraycount(espsleep_pmu_regs); i++)
		if (espsleep_pmu_regs[i].reg == number)
			return espsleep_pmu_regs[i].value;
	assert(0);
	return 0;
}

int main(void)
{
	const uint32_t psram = HPCLK_PSRAM_EN | __BIT(5) | 1U << 12;
	u_int i;

	*slot(PSRAM_AXI_STATE) = PSRAM_AXI_STATE_IDLE;
	*slot(HPCLK_PLL_CAL) = HPCLK_PLL_CAL_CPU_END | HPCLK_PLL_CAL_CPU_STOP |
	    HPCLK_PLL_CAL_MEM_END | HPCLK_PLL_CAL_MEM_STOP;
	*slot(LPCLK_MEM_PLL) = 7U | 24U << 3;
	*slot(HPCLK_PSRAM) = psram;
	for (i = 0; i < HPCLK_NREGS; i++)
		*slot(HPCLK_SOURCE + 4 * i) = i + 1;
	source = 1;

	espsleep_core();

	(void)reg(HPCLK_SOURCE);
	assert(sleeps == 1 && source == 1);
	assert(*slot(HPCLK_PSRAM) == psram);
	assert(*slot(LPCLK_MEM_PLL) == (7U | 24U << 3));
	for (i = 0; i < PSRAM_PINS; i++)
		assert(*slot(PSRAM_PIN(i)) == 0);
	for (i = 0; i < HPCLK_NREGS; i++)
		assert(*slot(HPCLK_SOURCE + 4 * i) == i + 1);

	/* The bus to the low-power part, and the power of the external RAM. */
	assert(table(PMU_HP_ACTIVE_CNTL) == PMU_HP_CNTL_LP_BUS);
	assert(table(PMU_HP_ACTIVE_SYSCLK) == PMU_HP_SYSCLK_EN);
	assert((table(0x0a0) & __BIT(30)) == 0);
	assert((table(0x0ec) & __BIT(30)) == 0);
	return 0;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / 'sleep.c'
    program = Path(tmp) / 'sleep'
    source.write_text(code)
    subprocess.run([a.cc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-O1',
                    '-o', program, source], check=True)
    subprocess.run([program], check=True)

# The watchdog counts pairs of cycles in 32 bits, also with a fast oscillator.
limit = [eval(re.search(r'#define\tESPSLEEP_' + name + r'\t+([\d ()*]+)', driver)[1])
         for name in ('MAX_SECONDS', 'WDT_SECONDS', 'SLOW_HZ')]
assert (limit[0] + limit[1]) * limit[2] * 5 // 4 // 2 < 2 ** 32
assert '((uint64_t)seconds + ESPSLEEP_WDT_SECONDS) * sc->sc_slow_hz' in driver

# The code and its stack must be in the internal RAM.
fast = (arch / 'conf/esp32s31.fasttext').read_text()
assert '*esp_sleep.o(.text.espsleep)' in fast
assert '__section(".text.espsleep")' in driver
assert '.pushsection .text.espsleep,' in driver
print('ESP32-S31 light sleep passed')
