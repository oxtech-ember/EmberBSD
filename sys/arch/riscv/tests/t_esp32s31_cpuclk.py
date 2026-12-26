#!/usr/bin/env python3
"""Each rate of the ESP32-S31 processor keeps the limits of its other clocks."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument('--cc', required=True)
a = p.parse_args()
driver = (Path(__file__).resolve().parents[1] /
          'espressif/esp_cpuclk.c').read_text()


def part(first, last):
    match = re.search(first + r'.*?' + last, driver, re.S)
    assert match, first
    return match.group()


code = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
typedef unsigned int u_int;
#define __BIT(n) (1U << (n))
#define __BITS(m, n) ((__BIT((m) - (n) + 1) - 1) << (n))
#define __arraycount(a) (sizeof(a) / sizeof((a)[0]))
struct clk { const char *name; };
struct clk_domain { int unused; };
struct syscon { int unused; };
static uint32_t staged[0x200 / 4], running[6];
static int stopping;
static int locked, high, stuck;
static int splhigh(void) { assert(!high); high = 1; return 0; }
static void splx(int s) { assert(s == 0 && high && !locked); high = 0; }
#define syscon_lock(s) ((void)(s), assert(!locked), locked = 1)
#define syscon_unlock(s) ((void)(s), assert(locked), locked = 0)
static uint32_t syscon_read_4(struct syscon *s, u_int reg)
{
	(void)s;
	assert(locked);
	return staged[reg / 4];
}
static void syscon_write_4(struct syscon *s, u_int reg, uint32_t value)
{
	(void)s;
	assert(locked && (stopping || (high && reg != 0)));
	/* The rate of the processor and the clocks of others stay. */
	assert(!stopping || (reg >= 0x18 && reg < sizeof(staged) &&
	    (value & ~staged[reg / 4]) == 0));
	staged[reg / 4] = value;
	if (reg == 0x14) {
		assert(value == 1);
		if (!stuck) {
			staged[5] = 0;
			memcpy(running, staged, sizeof(running));
		}
	}
}
''' + part(r'#define\tCPUCLK_SOURCE\t', r'#define\tCPUCLK_PLL_HZ[^\n]*\n') + \
    part(r'static const struct cpuclk_rate', r'\n\};\n') + \
    part(r'static const struct \{\n\tuint16_t\treg', r'\n\};\n') + \
    part(r'struct espcpuclk_softc \{', r'\n\};\n') + \
    part(r'static void\nespcpuclk_stop_unused', r'\n\}\n') + \
    part(r'static u_int\nespcpuclk_get_rate', r'\n\}\n') + \
    part(r'static int\nespcpuclk_set_rate', r'\n\}\n') + r'''
int main(void)
{
	static struct syscon syscon;
	struct espcpuclk_softc sc = { .sc_syscon = &syscon };
	static const u_int rates[] = { 80, 320, 160, 80, 160, 320 };

	staged[0] = 1;
	assert(espcpuclk_get_rate(&sc, NULL) == 320000000);
	for (u_int i = 0; i < __arraycount(rates); i++) {
		const u_int hz = rates[i] * 1000000;

		assert(espcpuclk_set_rate(&sc, NULL, hz) == 0);
		assert(espcpuclk_get_rate(&sc, NULL) == hz && !high);
		const u_int sys = hz / (running[3] + 1);
		assert(hz / (running[2] + 1) <= 160000000);
		assert(sys <= 320000000 / 3 && sys >= 80000000);
		assert(sys / (running[4] + 1) <= 320000000 / 6);
		assert(sys / (running[4] + 1) >= 40000000);
	}
	assert(espcpuclk_set_rate(&sc, NULL, 240000000) == EINVAL);
	assert(espcpuclk_set_rate(&sc, NULL, 0) == EINVAL);
	assert(espcpuclk_get_rate(&sc, NULL) == 320000000);
	stuck = 1;
	assert(espcpuclk_set_rate(&sc, NULL, 80000000) == ETIMEDOUT && !high);
	/* The crystal: this driver does not know the rate. */
	staged[0] = 0;
	assert(espcpuclk_get_rate(&sc, NULL) == 0);

	memset(staged, 0xff, sizeof(staged));
	stopping = 1;
	espcpuclk_stop_unused(&sc);
	assert(!locked);
	/* AES, the PLL output of 160 MHz and the serial console go on. */
	assert((staged[0x058 / 4] & (__BIT(4) | __BIT(0))) ==
	    (__BIT(4) | __BIT(0)));
	assert(staged[0x180 / 4] == UINT32_MAX);
	assert(staged[0x088 / 4] == UINT32_MAX);
	assert((staged[0x080 / 4] & __BIT(0)) == 0);
	return 0;
}
'''
with tempfile.TemporaryDirectory() as td:
    c = Path(td) / 'cpuclk.c'
    out = Path(td) / 'cpuclk'
    c.write_text(code)
    subprocess.run([a.cc, '-Wall', '-Werror',
                    '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', str(c), '-o', str(out)],
                   check=True)
    subprocess.run([str(out)], check=True)
print('cpu clock: PASS')
