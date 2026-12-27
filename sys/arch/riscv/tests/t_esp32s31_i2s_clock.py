#!/usr/bin/env python3
"""The sound unit of the ESP32-S31 has its clocks only while it needs them."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument('--cc', required=True)
a = p.parse_args()
driver = (Path(__file__).resolve().parents[1] /
          'espressif/esp_i2s.c').read_text()


def function(name):
    match = re.search(r'static \w+\n' + name + r'\(.*?\n\}\n', driver, re.S)
    assert match, name
    return match.group()


code = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef size_t bus_size_t;
#define __arraycount(a) (sizeof(a) / sizeof((a)[0]))
#define __BIT(n) (1U << (n))
struct syscon { int locked; };
struct esp_i2s_softc {
	struct syscon *syscon;
	struct { bool broken; } play, record;
	bool configured, opened;
};
static uint32_t hw[0x100 / 4];
#define syscon_lock(s) (assert(!(s)->locked), (s)->locked = 1)
#define syscon_unlock(s) (assert((s)->locked), (s)->locked = 0)
#define syscon_read_4(s, r) (assert((s)->locked), hw[(r) / 4])
#define syscon_write_4(s, r, v) (assert((s)->locked), hw[(r) / 4] = (v))
""" + ''.join(re.findall(
    r'^#define I2S(?:0_[RT]X_CTRL0|_CLK_ENABLE)\t.*\n', driver, re.M)) + \
    function('esp_i2s_clock') + function('esp_i2s_open') + \
    function('esp_i2s_close') + r"""
#define ON() ((hw[0xe8 / 4] & hw[0xf0 / 4] & 1) != 0)
#define OFF() (((hw[0xe8 / 4] | hw[0xf0 / 4]) & 1) == 0)
int main(void)
{
	static struct syscon syscon;
	struct esp_i2s_softc sc = { .syscon = &syscon };

	hw[0xe8 / 4] = 0x818;
	hw[0xf0 / 4] = 0x18;
	assert(esp_i2s_open(&sc, 0) == EIO && OFF());
	sc.configured = true;
	assert(esp_i2s_open(&sc, 0) == 0 && ON());
	esp_i2s_close(&sc);
	assert(OFF());
	/* The dividers and the source of the codec clock stay. */
	assert(hw[0xe8 / 4] == 0x818 && hw[0xf0 / 4] == 0x18);
	/* The DMA of a broken stream can still run. */
	assert(esp_i2s_open(&sc, 0) == 0);
	sc.record.broken = true;
	esp_i2s_close(&sc);
	assert(ON() && !syscon.locked);
	return 0;
}
"""
with tempfile.TemporaryDirectory() as td:
    c = Path(td) / 'i2s.c'
    out = Path(td) / 'i2s'
    c.write_text(code)
    subprocess.run([a.cc, '-Wall', '-Werror',
                    '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', str(c), '-o', str(out)],
                   check=True)
    subprocess.run([str(out)], check=True)
print('i2s clock: PASS')
