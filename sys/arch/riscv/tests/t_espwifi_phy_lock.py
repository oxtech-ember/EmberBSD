#!/usr/bin/env python3
"""The timer that tracks the PLL uses the lock of esp_phy_enable().

It acquires a copy of phy_get_lock() each second.  A NULL copy made a new lock
in each call, and the memory was lost.
"""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument('--cc', required=True)
a = p.parse_args()
arch = Path(__file__).resolve().parents[1]
glue = (arch / 'espressif/wifi/glue.c').read_text()
kernel = (arch / 'espressif/esp_wifi_os.c').read_text()


def part(source, pattern):
    match = re.search(pattern + r'.*?\n\}\n', source, re.S)
    assert match, pattern
    return match.group()


get_lock = part(glue, r'static _lock_t phy_lock;\n')
enable = part(glue, r'\nvoid\nesp_phy_enable\(')
disable = part(glue, r'\nvoid\nesp_phy_disable\(')
acquire = part(kernel, r'\nvoid\nespwifi_os_lock_acquire\(')
release = part(kernel, r'\nvoid\nespwifi_os_lock_release\(')
# The vendor part of the timer, from ESP-IDF components/esp_phy/src/phy_common.c.
code = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
typedef void *_lock_t;
typedef int esp_phy_modem_t;
typedef struct { uint8_t mac[6]; } esp_phy_calibration_data_t;
#define PHY_RF_CAL_FULL 2
static int created, held, modem, phy_init_data;
static bool phy_calibrated, clocks, radio;
static int timers;
static struct { int depth; } locks[4];
static void *espwifi_os_mutex_create(void)
{ return created < 4 ? &locks[created++] : NULL; }
static int espwifi_os_mutex_lock(void *m)
{ assert(m == &locks[0]); held++; return 1; }
static int espwifi_os_mutex_unlock(void *m)
{ assert(m == &locks[0]); held--; return 1; }
static void espwifi_os_panic(const char *s) { (void)s; abort(); }
#define espwifi_os_log(...) ((void)0)
#define espwifi_os_error(...) ((void)0)
#define get_phy_version_str() ""
static int phy_get_modem_flag(void) { return modem; }
static void phy_set_modem_flag(int m) { modem |= m; }
static void phy_clr_modem_flag(int m) { modem &= ~m; }
static void esp_phy_common_clock_enable(void) { assert(!clocks); clocks = true; }
static void esp_phy_common_clock_disable(void)
{ assert(clocks && !radio); clocks = false; }
static void phy_close_rf(void) { assert(held == 1 && clocks); radio = false; }
static void phy_xpd_tsens(void) { assert(clocks); }
static void phy_wait_freq_hw_hop_done(void) { assert(clocks); }
static void phy_module_enable(void) { }
static void phy_module_disable(void) { }
static void phy_init_param_set(int v) { (void)v; }
static void efuse_mac(uint8_t *m) { m[0] = 0; }
static int register_chipv7_phy(void *d, void *c, int m)
{ (void)d; (void)c; (void)m; assert(clocks); radio = true; return 0; }
static void phy_wakeup_init(void) { assert(clocks); radio = true; }
static void phy_track_pll(void) { assert(held == 1); }
''' + get_lock + r'''
static void phy_track_pll_init(void) { assert(phy_get_lock() != NULL); timers++; }
''' + acquire + release + enable + disable + r'''
static void timer_callback(void)
{
	_lock_t lock = phy_get_lock();
	espwifi_os_lock_acquire(&lock);
	assert(held == 1);
	espwifi_os_lock_release(&lock);
}
int main(void)
{
	esp_phy_enable(1);
	assert(timers == 1 && held == 0 && created == 1);
	for (int i = 0; i < 100; i++)
		timer_callback();
	esp_phy_enable(1);
	assert(held == 0 && created == 1);
	/* The radio sleeps and wakes with the same timer and lock. */
	for (int i = 0; i < 100; i++) {
		esp_phy_disable(1);
		assert(!radio && !clocks && modem == 0);
		timer_callback();
		esp_phy_enable(1);
		assert(radio && clocks && modem == 1);
	}
	/* Another modem keeps the radio on. */
	esp_phy_enable(2);
	esp_phy_disable(1);
	assert(radio && clocks && modem == 2);
	assert(timers == 1 && held == 0 && created == 1);
	return 0;
}
'''
with tempfile.TemporaryDirectory() as td:
    c = Path(td) / 'lock.c'
    out = Path(td) / 'lock'
    c.write_text(code)
    subprocess.run([a.cc, '-Werror', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', str(c), '-o', str(out)], check=True)
    subprocess.run([str(out)], check=True)
print('PLL timer uses one lock')
