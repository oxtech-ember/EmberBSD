#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check which S31 pins programs get, with the functions of the driver."""

import argparse
import pathlib
import re
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("--cc", required=True)
parser.add_argument("--out-dir", required=True)
args = parser.parse_args()

top = pathlib.Path(__file__).resolve().parents[1]
text = (top / "espressif/esp32s31_gpio.c").read_text()
board = (top / "dts/esp-mosaico-common.dtsi").read_text()
out_dir = pathlib.Path(args.out_dir).resolve()
out_dir.mkdir(parents=True, exist_ok=True)
fixture = out_dir / "t_esp32s31_gpio_bus.c"
binary = out_dir / "t_esp32s31_gpio_bus"


def function(name):
    match = re.search(r"static (?:int|bool|void)\n" + name + r"\(.*?\)\n\{.*?\n\}\n", text, re.S)
    assert match, f"missing {name}"
    return match[0]


# Each change of an owner changes what programs see.
for name in ("esp_gpio_release", "esp_gpio_intr_disestablish", "esp_gpio_set_config"):
    assert "esp_gpio_publish(sc, " in function(name), name
assert "gpio_user" in function("esp_gpio_set_config")
for name in ("esp_gpio_acquire", "esp_gpio_intr_establish"):
    body = re.search(r"static void \*\n" + name + r"\(.*?\)\n\{.*?\n\}\n", text, re.S)[0]
    assert body.index("esp_gpio_busy(sc, pin)") < body.index("esp_gpio_publish(sc, pin)"), name

ranges = re.search(r"gpio-reserved-ranges = ([^;]*);", board)[1]
cells = re.findall(r"\d+", ranges)
defines = "\n".join(re.findall(r"^#define (?:GPIO_(?:OUT|OUT_SET|OUT_CLR|OUT1_SET|OUT1_CLR|EN|EN_SET|EN_CLR|EN1_SET|EN1_CLR|"
                               r"IN|IN1|PIN\(n\)|OUTSEL\(n\)|PAD_OD|OUT_GPIO|OUT_OEN_GPIO|OUT_FIELDS)|IOMUX_\w+|"
                               r"USB_SERIAL_JTAG_\w+|PC_\w+|PIN_MAX|GPIO_USER_CAPS)[ \t](?:.*\\\n)*.*$", text, re.M))
header = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define __BIT(n) (1U << (n))
#define __BITS(h,l) (((~0U) >> (31 - ((h)-(l)))) << (l))
#define __SHIFTIN(v,m) (((v) * ((m) & -(m))) & (m))
#define KASSERT assert
#define mutex_owned(l) (*(l) == 1)
#define mutex_enter(l) (assert(*(l) == 0), *(l) = 1)
#define mutex_exit(l) (assert(*(l) == 1), *(l) = 0)
#define be32toh(x) (x)
#define GPIO_PIN_LOW 0
#define GPIO_PIN_HIGH 1
#define GPIO_PIN_INPUT 1
#define GPIO_PIN_OUTPUT 2
#define GPIO_PIN_INOUT 4
#define GPIO_PIN_OPENDRAIN 8
#define GPIO_PIN_PUSHPULL 16
#define GPIO_PIN_TRISTATE 32
#define GPIO_PIN_PULLUP 64
#define GPIO_PIN_PULLDOWN 128
''' + defines + r'''
typedef struct { int pin_num, pin_caps, pin_mapped; } gpio_pin_t;
typedef int bus_size_t;
struct esp_gpio_softc {
	int phandle, lock, bst, gpio, iomux, usb_serial_jtag;
	bool sc_usb_serial_jtag_mapped;
	uint64_t gpio_used, gpio_user, gpio_fixed;
	int pin_owner[PIN_MAX];
	gpio_pin_t pins[PIN_MAX];
};
static uint32_t regs[4][0x400], out[2], en[2];
static uint32_t bus_space_read_4(int t, int h, int at) { (void)t; return regs[h][at / 4]; }
static void bus_space_write_4(int t, int h, int at, uint32_t v)
{
	(void)t;
	if (h == 1) switch (at) {
	case GPIO_OUT_SET: out[0] |= v; return;
	case GPIO_OUT_CLR: out[0] &= ~v; return;
	case GPIO_OUT1_SET: out[1] |= v; return;
	case GPIO_OUT1_CLR: out[1] &= ~v; return;
	case GPIO_EN_SET: en[0] |= v; return;
	case GPIO_EN_CLR: en[0] &= ~v; return;
	case GPIO_EN1_SET: en[1] |= v; return;
	case GPIO_EN1_CLR: en[1] &= ~v; return;
	}
	regs[h][at / 4] = v;
}
static const uint32_t ranges[] = { ''' + ", ".join(cells) + r''' };
static const uint32_t *fdtbus_get_prop(int phandle, const char *name, int *size)
{
	assert(strcmp(name, "gpio-reserved-ranges") == 0);
	*size = sizeof(ranges);
	return phandle == 1 ? ranges : NULL;
}
'''
logic = (top / "espressif/esp32s31_gpio_logic.h").read_text()
names = ("esp_gpio_level", "esp_gpio_enable", "esp_gpio_usb_pad_available", "esp_gpio_pad", "esp_gpio_route_output",
         "esp_gpio_busy", "esp_gpio_publish", "esp_gpio_user_read", "esp_gpio_user_write", "esp_gpio_user_ctl",
         "esp_gpio_reserved", "esp_gpio_init_pins")
main = r'''
int main(void)
{
	static const int slots[] = { 4, 5, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 33, 34, 38, 46, 47, 48, 53, 55 };
	struct esp_gpio_softc sc = { .phandle = 1, .gpio = 1, .iomux = 2, .usb_serial_jtag = 3,
	    .sc_usb_serial_jtag_mapped = true };
	unsigned int next = 0;

	esp_gpio_init_pins(&sc);
	for (int pin = 0; pin < PIN_MAX; pin++) {
		const bool slot = next < sizeof(slots) / sizeof(slots[0]) && slots[next] == pin;

		next += slot;
		assert(sc.pins[pin].pin_num == pin);
		assert(sc.pins[pin].pin_mapped == !slot);
		assert(sc.pins[pin].pin_caps == (slot ? GPIO_USER_CAPS : 0));
	}
	assert(next == sizeof(slots) / sizeof(slots[0]));

	/* An output starts with the level that the program wrote before it. */
	esp_gpio_user_write(&sc, 38, 1);
	assert(out[1] == __BIT(6) && en[1] == 0);
	esp_gpio_user_ctl(&sc, 38, GPIO_PIN_OUTPUT);
	assert(en[1] == __BIT(6) && esp_gpio_busy(&sc, 38) && sc.pins[38].pin_caps != 0);
	assert((regs[2][38] & (IOMUX_INPUT | IOMUX_PULLUP | IOMUX_FUNC)) == (IOMUX_INPUT | IOMUX_GPIO));
	assert((regs[1][GPIO_OUTSEL(38) / 4] & GPIO_OUT_FIELDS) == (GPIO_OUT_GPIO | GPIO_OUT_OEN_GPIO));
	regs[1][GPIO_IN1 / 4] = __BIT(6);
	assert(esp_gpio_user_read(&sc, 38) == 1 && esp_gpio_user_read(&sc, 6) == 0);
	esp_gpio_user_ctl(&sc, 38, GPIO_PIN_TRISTATE);
	assert(en[1] == 0 && !esp_gpio_busy(&sc, 38) && (regs[2][38] & IOMUX_INPUT) == 0);

	esp_gpio_user_ctl(&sc, 5, GPIO_PIN_INPUT | GPIO_PIN_PULLUP | GPIO_PIN_PULLDOWN);
	assert(en[0] == 0 && (regs[2][5] & (IOMUX_PULLUP | IOMUX_PULLDOWN)) == IOMUX_PULLUP);
	esp_gpio_user_ctl(&sc, 5, GPIO_PIN_INOUT | GPIO_PIN_OPENDRAIN);
	assert(en[0] == __BIT(5) && (regs[1][GPIO_PIN(5) / 4] & GPIO_PAD_OD) != 0);
	esp_gpio_user_ctl(&sc, 5, 0);
	assert(en[0] == 0 && !esp_gpio_busy(&sc, 5));

	/* A pin of the kernel does not change, also if gpio(4) was too late. */
	mutex_enter(&sc.lock);
	sc.pin_owner[19] = 7;
	esp_gpio_publish(&sc, 19);
	mutex_exit(&sc.lock);
	assert(sc.pins[19].pin_mapped && sc.pins[19].pin_caps == 0);
	regs[2][19] = 0x55;
	esp_gpio_user_ctl(&sc, 19, GPIO_PIN_OUTPUT);
	esp_gpio_user_write(&sc, 19, 1);
	assert(regs[2][19] == 0x55 && en[0] == 0 && out[0] == 0 && !(sc.gpio_user & __BIT(19)));

	/* Without the property and the USB registers. */
	memset(&sc, 0, sizeof(sc));
	esp_gpio_init_pins(&sc);
	assert(sc.pins[6].pin_caps != 0 && sc.pins[29].pin_caps == 0 && sc.pins[33].pin_caps == 0);
	return 0;
}
'''
fixture.write_text(header + logic + "\n".join(function(name) for name in names) + main)
subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-sign-compare", "-Wno-unused-function",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all", str(fixture), "-o", str(binary)], check=True)
subprocess.run([str(binary)], check=True)
print("S31 pins for programs: reserved ranges, levels, pulls and owners passed")
