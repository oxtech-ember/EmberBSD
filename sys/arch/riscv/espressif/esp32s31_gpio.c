/* SPDX-License-Identifier: BSD-2-Clause */
/* ESP32-S31 GPIO matrix and IO_MUX. Register layout: ESP-IDF v6.1,
 * components/soc/esp32s31/register/soc/{gpio,io_mux,hp_sys_clkrst,
 * lp_system,usb_serial_jtag}_reg.h (Apache-2.0 OR MIT); GPIO validity
 * from soc_caps.h. USB pad handoff mirrors esp_hal_gpio/esp32s31/include/
 * hal/gpio_ll.h gpio_ll_func_sel() (Apache-2.0). */
#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");
#include <sys/param.h>
#include <sys/bus.h>
#include <sys/device.h>
#include <sys/gpio.h>
#include <sys/intr.h>
#include <sys/kmem.h>
#include <sys/mutex.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/xcall.h>
#include <dev/fdt/fdtvar.h>
#include <dev/fdt/syscon.h>
#include <dev/gpio/gpiovar.h>
#include <riscv/espressif/esp_sleepvar.h>
#include "esp32s31_gpio_logic.h"

#define GPIO_OUT 0x004
#define GPIO_OUT_SET 0x008
#define GPIO_OUT_CLR 0x00c
#define GPIO_OUT1 0x010
#define GPIO_OUT1_SET 0x014
#define GPIO_OUT1_CLR 0x018
#define GPIO_EN 0x034
#define GPIO_EN_SET 0x038
#define GPIO_EN_CLR 0x03c
#define GPIO_EN1 0x040
#define GPIO_EN1_SET 0x044
#define GPIO_EN1_CLR 0x048
#define GPIO_IN 0x064
#define GPIO_IN1 0x068
#define GPIO_STATUS_CLR 0x07c
#define GPIO_STATUS1_CLR 0x088
#define GPIO_INT 0x0a4		/* pins 0-31, enabled for interrupt 0 */
#define GPIO_INT1 0x0b4		/* pins 32-61 */
#define USB_SERIAL_JTAG_CONF0 0x018
#define USB_SERIAL_JTAG_USB_PAD_ENABLE __BIT(14)
#define GPIO_PIN(n) (0x0f4 + 4 * (n))
#define GPIO_INSEL(n) (0x2f4 + 4 * (n))
#define GPIO_OUTSEL(n) (0xaf4 + 4 * (n))
#define GPIO_PAD_OD __BIT(2)
#define GPIO_INT_TYPE __BITS(9, 7)
#define GPIO_INT_TYPE_LOW 4
#define GPIO_WAKEUP_ENA __BIT(10)
#define GPIO_INT_ENA __BITS(17, 13)
#define GPIO_INT_ENA_0 __BIT(13)
#define GPIO_IN_MATRIX __BIT(9)
#define GPIO_IN_FIELDS (__BITS(7, 0) | __BIT(8) | GPIO_IN_MATRIX)
#define GPIO_OUT_GPIO 256
#define GPIO_OUT_OEN_GPIO __BIT(10)
#define GPIO_OUT_FIELDS (__BITS(8, 0) | __BIT(9) | GPIO_OUT_OEN_GPIO | __BIT(11))
#define IOMUX_PULLDOWN __BIT(7)
#define IOMUX_PULLUP __BIT(8)
#define IOMUX_INPUT __BIT(9)
#define IOMUX_FUNC __BITS(14, 12)
#define IOMUX_GPIO __SHIFTIN(1, IOMUX_FUNC)
#define IOMUX_APB_CLK 0x15c
#define IOMUX_APB_EN __BIT(0)
#define LP_PADCTRL_REG 0x1c4
#define LP_HP_GPIO_O_HOLD_CTRL1_REG 0x270
#define LP_HP_GPIO_O_HOLD_CTRL0_REG 0x274
#define ROUTE_NONE 511
#define PIN_MAX 62

struct esp_gpio_intr {
	int (*func)(void *);
	void *arg;
	unsigned int pin;
};
struct esp_gpio_softc {
	device_t dev;
	int phandle;
	void *ih;
	struct esp_gpio_intr intr[PIN_MAX];
	bus_space_tag_t bst;
	bus_space_handle_t gpio, iomux, usb_serial_jtag;
	bool sc_usb_serial_jtag_mapped;
	struct syscon *lp_syscon;
	kmutex_t lock;
	uint64_t gpio_used;	/* the kernel */
	uint64_t gpio_user;	/* programs, through gpio(4) */
	uint64_t gpio_fixed;	/* never for programs */
	uint32_t sleep_conf[PIN_MAX];	/* the pin registers before a sleep */
	int pin_owner[PIN_MAX];
	int input_owner[256];
	struct sysctllog *sysctllog;
	struct gpio_chipset_tag gc;
	gpio_pin_t pins[PIN_MAX];
};
struct esp_gpio_pin {
	unsigned int pin;
	bool active_low;
};
struct esp_pinconf {
	struct esp32s31_route route;
	unsigned int conf;
};
#define PC_INPUT __BIT(0)
#define PC_OUTPUT __BIT(1)
#define PC_PULLUP __BIT(2)
#define PC_PULLDOWN __BIT(3)
#define PC_OD __BIT(4)
#define PC_HIGH __BIT(5)
#define PC_LOW __BIT(6)
#define GPIO_USER_CAPS (GPIO_PIN_INPUT | GPIO_PIN_OUTPUT | GPIO_PIN_INOUT | \
	GPIO_PIN_OPENDRAIN | GPIO_PIN_PUSHPULL | GPIO_PIN_TRISTATE | \
	GPIO_PIN_PULLUP | GPIO_PIN_PULLDOWN)
#define DTFLAG_PULL_UP 0x10U
#define DTFLAG_PULL_DOWN 0x20U

static struct esp_gpio_softc *esp_gpio_sc;

static void *esp_gpio_acquire(device_t, const void *, size_t, int);
static void esp_gpio_release(device_t, void *);
static int esp_gpio_read(device_t, void *, bool);
static void esp_gpio_write(device_t, void *, int, bool);
static int esp_gpio_set_config(device_t, const void *, size_t);
static const struct fdtbus_gpio_controller_func gpio_funcs = {
    .acquire = esp_gpio_acquire,
    .release = esp_gpio_release,
    .read = esp_gpio_read,
    .write = esp_gpio_write,
};
static const struct fdtbus_pinctrl_controller_func pinctrl_funcs = {
    .set_config = esp_gpio_set_config,
};
static const struct device_compatible_entry compat[] = {
    {.compat = "espressif,esp32s31-gpio"}, DEVICE_COMPAT_EOL};

/* OUT/EN/mux fields describe programming. IN samples can be disabled by
 * IO_MUX FUN_IE and none of these fields directly measures pad voltage. */
static int
esp_gpio_sysctl_registers(SYSCTLFN_ARGS)
{
	struct esp_gpio_softc *sc = rnode->sysctl_data;
	struct sysctlnode node = *rnode;
	uint32_t iomux[PIN_MAX], outsel[PIN_MAX], pinreg[PIN_MAX];
	uint32_t out, out1, en, en1, in, in1;
	uint32_t hold0, hold1, padctrl;
	const size_t capacity = 4096;
	char *buf;
	size_t used;
	int error, n;

	buf = kmem_alloc(capacity, KM_SLEEP);
	mutex_enter(&sc->lock);
	out = bus_space_read_4(sc->bst, sc->gpio, GPIO_OUT);
	out1 = bus_space_read_4(sc->bst, sc->gpio, GPIO_OUT1);
	en = bus_space_read_4(sc->bst, sc->gpio, GPIO_EN);
	en1 = bus_space_read_4(sc->bst, sc->gpio, GPIO_EN1);
	in = bus_space_read_4(sc->bst, sc->gpio, GPIO_IN);
	in1 = bus_space_read_4(sc->bst, sc->gpio, GPIO_IN1);
	for (unsigned int pin = 0; pin < PIN_MAX; pin++) {
		if (!esp32s31_pin_valid(pin))
			continue;
		iomux[pin] = bus_space_read_4(sc->bst, sc->iomux, pin * 4);
		outsel[pin] = bus_space_read_4(sc->bst, sc->gpio, GPIO_OUTSEL(pin));
		pinreg[pin] = bus_space_read_4(sc->bst, sc->gpio, GPIO_PIN(pin));
	}
	mutex_exit(&sc->lock);
	if (sc->lp_syscon != NULL) {
		/* Snapshot LP_SYS hold state; this path does not alter registers. */
		syscon_lock(sc->lp_syscon);
		padctrl = syscon_read_4(sc->lp_syscon, LP_PADCTRL_REG);
		hold1 = syscon_read_4(sc->lp_syscon,
		    LP_HP_GPIO_O_HOLD_CTRL1_REG);
		hold0 = syscon_read_4(sc->lp_syscon,
		    LP_HP_GPIO_O_HOLD_CTRL0_REG);
		syscon_unlock(sc->lp_syscon);
		used = snprintf(buf, capacity,
		    "out=%08x,%08x en=%08x,%08x in=%08x,%08x "
		    "hp_hold1=%08x hp_hold0=%08x lp_padctrl=%08x\n",
		    out, out1, en, en1, in, in1, hold1, hold0, padctrl);
	} else {
		used = snprintf(buf, capacity,
		    "out=%08x,%08x en=%08x,%08x in=%08x,%08x "
		    "lp_syscon=unavailable\n",
		    out, out1, en, en1, in, in1);
	}
	for (unsigned int pin = 0; pin < PIN_MAX; pin++) {
		if (!esp32s31_pin_valid(pin))
			continue;
		n = snprintf(buf + used, capacity - used,
		    "%u: mux=%08x outsel=%08x pin=%08x\n", pin,
		    iomux[pin], outsel[pin], pinreg[pin]);
		if (n < 0 || (size_t)n >= capacity - used) {
			kmem_free(buf, capacity);
			return EOVERFLOW;
		}
		used += (size_t)n;
	}
	node.sysctl_data = buf;
	node.sysctl_size = used + 1;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	kmem_free(buf, capacity);
	return error;
}

static void
esp_gpio_sysctl_init(struct esp_gpio_softc *sc)
{
	const struct sysctlnode *node;
	int error;

	error = sysctl_createv(&sc->sysctllog, 0, NULL, &node,
	    CTLFLAG_READONLY, CTLTYPE_NODE, device_xname(sc->dev),
	    SYSCTL_DESCR("ESP32-S31 GPIO controller"), NULL, 0, NULL, 0,
	    CTL_HW, CTL_CREATE, CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&sc->sysctllog, 0, NULL, NULL,
		    CTLFLAG_READONLY, CTLTYPE_STRING, "registers",
		    SYSCTL_DESCR("GPIO, IO_MUX and LP_SYS hold register snapshot"),
		    esp_gpio_sysctl_registers, 0, (char *)sc, 0,
		    CTL_HW, node->sysctl_num, CTL_CREATE, CTL_EOL);
	if (error != 0) {
		sysctl_teardown(&sc->sysctllog);
		aprint_error_dev(sc->dev, "cannot publish registers: %d\n", error);
	}
}

static void
esp_gpio_level(struct esp_gpio_softc *sc, unsigned int pin, bool high)
{
	bus_size_t reg = pin < 32 ? (high ? GPIO_OUT_SET : GPIO_OUT_CLR)
	                          : (high ? GPIO_OUT1_SET : GPIO_OUT1_CLR);
	bus_space_write_4(sc->bst, sc->gpio, reg, __BIT(pin % 32));
}
static void
esp_gpio_enable(struct esp_gpio_softc *sc, unsigned int pin, bool enable)
{
	bus_size_t reg = pin < 32 ? (enable ? GPIO_EN_SET : GPIO_EN_CLR)
	                          : (enable ? GPIO_EN1_SET : GPIO_EN1_CLR);
	bus_space_write_4(sc->bst, sc->gpio, reg, __BIT(pin % 32));
}
static bool
esp_gpio_usb_pad_available(const struct esp_gpio_softc *sc, unsigned int pin)
{
	return (pin != 33 && pin != 34) || sc->sc_usb_serial_jtag_mapped;
}

static int
esp_gpio_pad(struct esp_gpio_softc *sc, unsigned int pin, unsigned int conf)
{
	uint32_t v;

	/* IDF gpio_ll_func_sel() first hands these pads from USB Serial/JTAG
	 * back to GPIO. Keep that handoff in the common pin-selection path so
	 * both GPIO consumers and pinctrl users get the same ownership rule. */
	if (!esp_gpio_usb_pad_available(sc, pin))
		return ENXIO;
	if (pin == 33 || pin == 34) {
		v = bus_space_read_4(sc->bst, sc->usb_serial_jtag,
		    USB_SERIAL_JTAG_CONF0);
		bus_space_write_4(sc->bst, sc->usb_serial_jtag,
		    USB_SERIAL_JTAG_CONF0, v & ~USB_SERIAL_JTAG_USB_PAD_ENABLE);
	}

	v = bus_space_read_4(sc->bst, sc->iomux, pin * 4);
	v &= ~(IOMUX_PULLDOWN | IOMUX_PULLUP | IOMUX_INPUT | IOMUX_FUNC);
	v |= IOMUX_GPIO;
	if (conf & PC_INPUT)
		v |= IOMUX_INPUT;
	if (conf & PC_PULLUP)
		v |= IOMUX_PULLUP;
	if (conf & PC_PULLDOWN)
		v |= IOMUX_PULLDOWN;
	bus_space_write_4(sc->bst, sc->iomux, pin * 4, v);
	v = bus_space_read_4(sc->bst, sc->gpio, GPIO_PIN(pin));
	v = conf & PC_OD ? v | GPIO_PAD_OD : v & ~GPIO_PAD_OD;
	bus_space_write_4(sc->bst, sc->gpio, GPIO_PIN(pin), v);
	return 0;
}

static void
esp_gpio_route_output(struct esp_gpio_softc *sc, unsigned int pin,
    unsigned int signal)
{
	uint32_t v = bus_space_read_4(sc->bst, sc->gpio, GPIO_OUTSEL(pin));

	v &= ~GPIO_OUT_FIELDS;
	v |= signal;
	if (signal == GPIO_OUT_GPIO)
		v |= GPIO_OUT_OEN_GPIO;
	bus_space_write_4(sc->bst, sc->gpio, GPIO_OUTSEL(pin), v);
}

static void
esp_gpio_route_input(struct esp_gpio_softc *sc, unsigned int signal,
    unsigned int pin)
{
	uint32_t v = bus_space_read_4(sc->bst, sc->gpio, GPIO_INSEL(signal));

	v &= ~GPIO_IN_FIELDS;
	v |= GPIO_IN_MATRIX | pin;
	bus_space_write_4(sc->bst, sc->gpio, GPIO_INSEL(signal), v);
}
/* Take the pull flags of dt-bindings/gpio/gpio.h from a specifier. */
static int
esp_gpio_pulls(unsigned int *dtflags)
{
	int flags = 0;

	if (*dtflags & DTFLAG_PULL_UP)
		flags |= GPIO_PIN_PULLUP;
	if (*dtflags & DTFLAG_PULL_DOWN)
		flags |= GPIO_PIN_PULLDOWN;
	*dtflags &= ~(DTFLAG_PULL_UP | DTFLAG_PULL_DOWN);
	return flags;
}

/* Report whether the kernel or a program has the pin. */
static bool
esp_gpio_busy(const struct esp_gpio_softc *sc, unsigned int pin)
{
	return ((sc->gpio_used | sc->gpio_user) & (UINT64_C(1) << pin)) != 0 ||
	    sc->pin_owner[pin] != 0;
}

/* gpio(4) asks for the capabilities before a change of the configuration, and
 * for pin_mapped before a change of the level. */
static void
esp_gpio_publish(struct esp_gpio_softc *sc, unsigned int pin)
{
	gpio_pin_t *p = &sc->pins[pin];

	KASSERT(mutex_owned(&sc->lock));
	p->pin_mapped = ((sc->gpio_used | sc->gpio_fixed) &
	    (UINT64_C(1) << pin)) != 0 || sc->pin_owner[pin] != 0;
	p->pin_caps = p->pin_mapped ? 0 : GPIO_USER_CAPS;
}

static void *
esp_gpio_acquire(device_t dev, const void *data, size_t len, int flags)
{
	struct esp_gpio_softc *sc = device_private(dev);
	const uint32_t *cells = data;
	struct esp_gpio_pin *p;
	unsigned int pin, dtflags, conf = 0;

	if (len != 3 * sizeof(uint32_t))
		return NULL;
	pin = be32toh(cells[1]);
	dtflags = be32toh(cells[2]);
	flags |= esp_gpio_pulls(&dtflags);
	if (!esp32s31_pin_valid(pin) || (dtflags & ~7U) ||
	    ((dtflags & 6U) != 0 && (dtflags & 6U) != 6U) ||
	    !(flags & (GPIO_PIN_INPUT | GPIO_PIN_OUTPUT)))
		return NULL;
	p = kmem_zalloc(sizeof(*p), KM_SLEEP);
	p->pin = pin;
	p->active_low = dtflags & 1;
	if (flags & GPIO_PIN_INPUT)
		conf |= PC_INPUT;
	if ((flags & GPIO_PIN_OPENDRAIN) || (dtflags & 6U))
		conf |= PC_OD;
	if (flags & GPIO_PIN_PULLUP)
		conf |= PC_PULLUP;
	if (flags & GPIO_PIN_PULLDOWN)
		conf |= PC_PULLDOWN;
	if ((conf & (PC_PULLUP | PC_PULLDOWN)) == (PC_PULLUP | PC_PULLDOWN)) {
		kmem_free(p, sizeof(*p));
		return NULL;
	}
	if (!esp_gpio_usb_pad_available(sc, pin)) {
		kmem_free(p, sizeof(*p));
		return NULL;
	}
	mutex_enter(&sc->lock);
	if (esp_gpio_busy(sc, pin)) {
		mutex_exit(&sc->lock);
		kmem_free(p, sizeof(*p));
		return NULL;
	}
	sc->gpio_used |= UINT64_C(1) << pin;
	esp_gpio_enable(sc, pin, false);
	if (esp_gpio_pad(sc, pin, conf) != 0) {
		sc->gpio_used &= ~(UINT64_C(1) << pin);
		mutex_exit(&sc->lock);
		kmem_free(p, sizeof(*p));
		return NULL;
	}
	esp_gpio_route_output(sc, pin, GPIO_OUT_GPIO);
	if (flags & GPIO_PIN_OUTPUT) {
		esp_gpio_level(sc, pin, (conf & PC_OD) != 0 || p->active_low);
		esp_gpio_enable(sc, pin, true);
	}
	esp_gpio_publish(sc, pin);
	mutex_exit(&sc->lock);
	return p;
}
static void
esp_gpio_release(device_t dev, void *priv)
{
	struct esp_gpio_softc *sc = device_private(dev);
	struct esp_gpio_pin *p = priv;
	mutex_enter(&sc->lock);
	esp_gpio_enable(sc, p->pin, false);
	sc->gpio_used &= ~(UINT64_C(1) << p->pin);
	esp_gpio_publish(sc, p->pin);
	mutex_exit(&sc->lock);
	kmem_free(p, sizeof(*p));
}
static int
esp_gpio_read(device_t dev, void *priv, bool raw)
{
	struct esp_gpio_softc *sc = device_private(dev);
	struct esp_gpio_pin *p = priv;
	uint32_t v = bus_space_read_4(sc->bst, sc->gpio,
	                              p->pin < 32 ? GPIO_IN : GPIO_IN1);
	int result = !!(v & __BIT(p->pin % 32));
	return !raw && p->active_low ? !result : result;
}
static void
esp_gpio_write(device_t dev, void *priv, int value, bool raw)
{
	struct esp_gpio_softc *sc = device_private(dev);
	struct esp_gpio_pin *p = priv;
	if (!raw && p->active_low)
		value = !value;
	esp_gpio_level(sc, p->pin, value != 0);
}

static int
esp_gpio_intr(void *arg)
{
	struct esp_gpio_softc *sc = arg;
	uint32_t status[2];
	int handled = 0;

	status[0] = bus_space_read_4(sc->bst, sc->gpio, GPIO_INT);
	status[1] = bus_space_read_4(sc->bst, sc->gpio, GPIO_INT1);
	/* Clear first, so that an edge during a handler is not lost. */
	bus_space_write_4(sc->bst, sc->gpio, GPIO_STATUS_CLR, status[0]);
	bus_space_write_4(sc->bst, sc->gpio, GPIO_STATUS1_CLR, status[1]);
	for (unsigned int i = 0; i < __arraycount(status); i++) {
		while (status[i] != 0) {
			const unsigned int bit = ffs32(status[i]) - 1;
			const unsigned int pin = i * 32 + bit;

			status[i] &= ~__BIT(bit);
			if (pin < PIN_MAX && sc->intr[pin].func != NULL)
				handled |=
				    (*sc->intr[pin].func)(sc->intr[pin].arg);
		}
	}
	return handled;
}

static void *
esp_gpio_intr_establish(device_t dev, u_int *specifier, int ipl, int flags,
    int (*func)(void *), void *arg, const char *xname)
{
	struct esp_gpio_softc *sc = device_private(dev);
	const unsigned int pin = be32toh(specifier[0]);
	const int type = esp32s31_intr_type(be32toh(specifier[1]));
	struct esp_gpio_intr *ih;
	uint32_t v;

	/* All pins have one interrupt at IPL_VM. A level would come again at
	 * once, because nobody can mask the pin during a slow bus transfer. */
	if (!esp32s31_pin_valid(pin) || type < 0 || func == NULL ||
	    arg == NULL || ipl > IPL_VM || (flags & FDT_INTR_MPSAFE) == 0) {
		aprint_error_dev(dev, "invalid interrupt of pin %u\n", pin);
		return NULL;
	}
	if (sc->ih == NULL)
		sc->ih = fdtbus_intr_establish_xname(sc->phandle, 0, IPL_VM,
		    FDT_INTR_MPSAFE, esp_gpio_intr, sc, device_xname(dev));
	if (sc->ih == NULL)
		return NULL;
	ih = &sc->intr[pin];
	mutex_enter(&sc->lock);
	if (esp_gpio_busy(sc, pin)) {
		mutex_exit(&sc->lock);
		return NULL;
	}
	esp_gpio_enable(sc, pin, false);
	/* An interrupt line can be open drain. */
	if (esp_gpio_pad(sc, pin, PC_INPUT | PC_PULLUP) != 0) {
		mutex_exit(&sc->lock);
		return NULL;
	}
	sc->gpio_used |= UINT64_C(1) << pin;
	esp_gpio_publish(sc, pin);
	*ih = (struct esp_gpio_intr){ .func = func, .arg = arg, .pin = pin };
	v = bus_space_read_4(sc->bst, sc->gpio, GPIO_PIN(pin));
	v &= ~(GPIO_INT_TYPE | GPIO_INT_ENA);
	v |= __SHIFTIN(type, GPIO_INT_TYPE);
	bus_space_write_4(sc->bst, sc->gpio, GPIO_PIN(pin), v);
	bus_space_write_4(sc->bst, sc->gpio,
	    pin < 32 ? GPIO_STATUS_CLR : GPIO_STATUS1_CLR, __BIT(pin % 32));
	bus_space_write_4(sc->bst, sc->gpio, GPIO_PIN(pin), v | GPIO_INT_ENA_0);
	mutex_exit(&sc->lock);
	return ih;
}

static void
esp_gpio_intr_disestablish(device_t dev, void *cookie)
{
	struct esp_gpio_softc *sc = device_private(dev);
	struct esp_gpio_intr *ih = cookie;
	uint32_t v;

	mutex_enter(&sc->lock);
	v = bus_space_read_4(sc->bst, sc->gpio, GPIO_PIN(ih->pin));
	bus_space_write_4(sc->bst, sc->gpio, GPIO_PIN(ih->pin),
	    v & ~(GPIO_INT_TYPE | GPIO_INT_ENA));
	mutex_exit(&sc->lock);
	/* A handler on the other processor can still run. */
	xc_barrier(0);
	mutex_enter(&sc->lock);
	ih->func = NULL;
	sc->gpio_used &= ~(UINT64_C(1) << ih->pin);
	esp_gpio_publish(sc, ih->pin);
	mutex_exit(&sc->lock);
}

static bool
esp_gpio_intrstr(device_t dev, u_int *specifier, char *buf, size_t buflen)
{
	snprintf(buf, buflen, "%s pin %u", device_xname(dev),
	    be32toh(specifier[0]));
	return true;
}

static const struct fdtbus_interrupt_controller_func intr_funcs = {
    .establish = esp_gpio_intr_establish,
    .disestablish = esp_gpio_intr_disestablish,
    .intrstr = esp_gpio_intrstr,
};

static int
esp_gpio_set_config(device_t dev, const void *data, size_t len)
{
	struct esp_gpio_softc *sc = device_private(dev);
	struct esp_pinconf entries[PIN_MAX];
	uint64_t pins = 0;
	uint32_t inputs[8] = {0};
	unsigned int n = 0;
	int phandle, group;

	if (len != sizeof(uint32_t))
		return EINVAL;
	phandle = fdtbus_get_phandle_from_native(be32dec(data));
	if (phandle < 0)
		return EINVAL;
	for (group = OF_child(phandle); group; group = OF_peer(group)) {
		const uint32_t *cells;
		unsigned int conf = 0;
		int bytes;
		cells = fdtbus_get_prop(group, "pinmux", &bytes);
		if (cells == NULL || bytes <= 0 || bytes % 4 != 0)
			return EINVAL;
		if (of_hasprop(group, "input-enable"))
			conf |= PC_INPUT;
		if (of_hasprop(group, "output-enable"))
			conf |= PC_OUTPUT;
		if (of_hasprop(group, "bias-pull-up"))
			conf |= PC_PULLUP;
		if (of_hasprop(group, "bias-pull-down"))
			conf |= PC_PULLDOWN;
		if (of_hasprop(group, "drive-open-drain"))
			conf |= PC_OD;
		if (of_hasprop(group, "output-high"))
			conf |= PC_OUTPUT | PC_HIGH;
		if (of_hasprop(group, "output-low"))
			conf |= PC_OUTPUT | PC_LOW;
		if ((of_hasprop(group, "input-disable") && (conf & PC_INPUT)) ||
		    (of_hasprop(group, "output-disable") && (conf & PC_OUTPUT)) ||
		    (of_hasprop(group, "drive-push-pull") && (conf & PC_OD)) ||
		    (of_hasprop(group, "bias-disable") &&
		    (conf & (PC_PULLUP | PC_PULLDOWN))))
			return EINVAL;
		if (((conf & (PC_PULLUP | PC_PULLDOWN)) ==
		     (PC_PULLUP | PC_PULLDOWN)) ||
		    ((conf & (PC_HIGH | PC_LOW)) == (PC_HIGH | PC_LOW)))
			return EINVAL;
		for (int i = 0; i < bytes / 4; i++) {
			struct esp32s31_route route;
			if (n == PIN_MAX ||
			    !esp32s31_route_decode(be32toh(cells[i]), &route) ||
			    (pins & (UINT64_C(1) << route.pin)))
				return EINVAL;
			if (route.input != ROUTE_NONE) {
				if (!(conf & PC_INPUT) ||
				    (inputs[route.input / 32] &
				     __BIT(route.input % 32)))
					return EINVAL;
				inputs[route.input / 32] |=
				    __BIT(route.input % 32);
			}
			if ((conf & PC_OUTPUT) && route.output == ROUTE_NONE)
				return EINVAL;
			if ((conf & (PC_HIGH | PC_LOW)) &&
			    route.output != GPIO_OUT_GPIO)
				return EINVAL;
			pins |= UINT64_C(1) << route.pin;
			entries[n++] =
			    (struct esp_pinconf){.route = route, .conf = conf};
		}
	}
	if (n == 0)
		return EINVAL;
	/* Reject the whole pinctrl group before changing any pin if USB pad
	 * ownership cannot be handed off. */
	for (unsigned int i = 0; i < n; i++) {
		unsigned int pin = entries[i].route.pin;
		if (!esp_gpio_usb_pad_available(sc, pin))
			return ENXIO;
	}
	mutex_enter(&sc->lock);
	for (unsigned int i = 0; i < n; i++) {
		unsigned int pin = entries[i].route.pin;
		if (((sc->gpio_used | sc->gpio_user) &
		    (UINT64_C(1) << pin)) != 0 ||
		    (sc->pin_owner[pin] && sc->pin_owner[pin] != phandle) ||
		    (entries[i].route.input != ROUTE_NONE &&
		     sc->input_owner[entries[i].route.input] &&
		     sc->input_owner[entries[i].route.input] != phandle)) {
			mutex_exit(&sc->lock);
			return EBUSY;
		}
	}
	for (unsigned int i = 0; i < n; i++) {
		struct esp_pinconf *p = &entries[i];
		unsigned int pin = p->route.pin;
		esp_gpio_enable(sc, pin, false);
		if (p->conf & (PC_HIGH | PC_LOW))
			esp_gpio_level(sc, pin, p->conf & PC_HIGH);
		if (esp_gpio_pad(sc, pin, p->conf) != 0) {
			mutex_exit(&sc->lock);
			return ENXIO;
		}
		if (p->route.input != ROUTE_NONE) {
			esp_gpio_route_input(sc, p->route.input, pin);
			sc->input_owner[p->route.input] = phandle;
		}
		if (p->route.output != ROUTE_NONE)
			esp_gpio_route_output(sc, pin, p->route.output);
		else
			/* Do not retain a previous peripheral output-enable. */
			esp_gpio_route_output(sc, pin, GPIO_OUT_GPIO);
		if (p->conf & PC_OUTPUT)
			esp_gpio_enable(sc, pin, true);
		sc->pin_owner[pin] = phandle;
		esp_gpio_publish(sc, pin);
	}
	mutex_exit(&sc->lock);
	return 0;
}

/* The caller has the interrupts off. */
void
esp32s31_gpio_wakeup(unsigned int pin, bool enable)
{
	struct esp_gpio_softc *sc = esp_gpio_sc;
	uint32_t v;

	if (sc == NULL || !esp32s31_pin_valid(pin))
		return;
	/*
	 * The interrupt of the low level stays, so the driver of the pin looks
	 * at its device after the sleep.
	 */
	if (enable) {
		v = bus_space_read_4(sc->bst, sc->gpio, GPIO_PIN(pin));
		sc->sleep_conf[pin] = v;
		v &= ~GPIO_INT_TYPE;
		v |= __SHIFTIN(GPIO_INT_TYPE_LOW, GPIO_INT_TYPE) |
		    GPIO_WAKEUP_ENA;
	} else
		v = sc->sleep_conf[pin];
	bus_space_write_4(sc->bst, sc->gpio, GPIO_PIN(pin), v);
}

/* The pins for programs: gpio(4). The kernel keeps its own pins. */
static int
esp_gpio_user_read(void *cookie, int pin)
{
	struct esp_gpio_softc *sc = cookie;

	return (bus_space_read_4(sc->bst, sc->gpio, pin < 32 ? GPIO_IN :
	    GPIO_IN1) & __BIT(pin % 32)) != 0 ? GPIO_PIN_HIGH : GPIO_PIN_LOW;
}

static void
esp_gpio_user_write(void *cookie, int pin, int value)
{
	struct esp_gpio_softc *sc = cookie;

	mutex_enter(&sc->lock);
	if (sc->pins[pin].pin_caps != 0)
		esp_gpio_level(sc, pin, value != GPIO_PIN_LOW);
	mutex_exit(&sc->lock);
}

static void
esp_gpio_user_ctl(void *cookie, int pin, int flags)
{
	struct esp_gpio_softc *sc = cookie;
	const bool off = (flags & GPIO_PIN_TRISTATE) != 0 ||
	    (flags & (GPIO_PIN_INPUT | GPIO_PIN_OUTPUT | GPIO_PIN_INOUT)) == 0;
	const bool output = !off &&
	    (flags & (GPIO_PIN_OUTPUT | GPIO_PIN_INOUT)) != 0;
	unsigned int conf = 0;

	/* The input of an output shows the level at the pad. */
	if (!off)
		conf |= PC_INPUT;
	if (flags & GPIO_PIN_OPENDRAIN)
		conf |= PC_OD;
	if (flags & GPIO_PIN_PULLUP)
		conf |= PC_PULLUP;
	else if (flags & GPIO_PIN_PULLDOWN)
		conf |= PC_PULLDOWN;
	mutex_enter(&sc->lock);
	/* A driver can have taken the pin after the check in gpio(4). */
	if (sc->pins[pin].pin_caps == 0) {
		mutex_exit(&sc->lock);
		return;
	}
	if (!output)
		esp_gpio_enable(sc, pin, false);
	if (esp_gpio_pad(sc, pin, conf) == 0) {
		esp_gpio_route_output(sc, pin, GPIO_OUT_GPIO);
		if (output)
			esp_gpio_enable(sc, pin, true);
	}
	if (off)
		sc->gpio_user &= ~(UINT64_C(1) << pin);
	else
		sc->gpio_user |= UINT64_C(1) << pin;
	mutex_exit(&sc->lock);
}

/* Pins of gpio-reserved-ranges have a fixed use on the board. */
static bool
esp_gpio_reserved(int phandle, unsigned int pin)
{
	const uint32_t *cells;
	int bytes;

	cells = fdtbus_get_prop(phandle, "gpio-reserved-ranges", &bytes);
	for (int i = 0; cells != NULL && i + 1 < bytes / 4; i += 2) {
		const uint32_t first = be32toh(cells[i]);

		if (pin >= first && pin - first < be32toh(cells[i + 1]))
			return true;
	}
	return false;
}

/* The numbers of the pins are those of the chip and of the case. */
static void
esp_gpio_init_pins(struct esp_gpio_softc *sc)
{
	mutex_enter(&sc->lock);
	for (unsigned int pin = 0; pin < PIN_MAX; pin++) {
		sc->pins[pin].pin_num = (int)pin;
		if (!esp32s31_pin_valid(pin) ||
		    !esp_gpio_usb_pad_available(sc, pin) ||
		    esp_gpio_reserved(sc->phandle, pin))
			sc->gpio_fixed |= UINT64_C(1) << pin;
		esp_gpio_publish(sc, pin);
	}
	mutex_exit(&sc->lock);
}

static void
esp_gpio_attach_bus(struct esp_gpio_softc *sc)
{
	struct gpiobus_attach_args gba = {
		.gba_gc = &sc->gc, .gba_pins = sc->pins, .gba_npins = PIN_MAX
	};

	sc->gc.gp_cookie = sc;
	sc->gc.gp_pin_read = esp_gpio_user_read;
	sc->gc.gp_pin_write = esp_gpio_user_write;
	sc->gc.gp_pin_ctl = esp_gpio_user_ctl;
	config_found(sc->dev, &gba, gpiobus_print,
	    CFARGS(.devhandle = device_handle(sc->dev)));
}

static int
esp_gpio_match(device_t parent, cfdata_t match, void *aux)
{
	struct fdt_attach_args *faa = aux;
	return of_compatible_match(faa->faa_phandle, compat);
}
static void
esp_gpio_attach(device_t parent, device_t self, void *aux)
{
	struct esp_gpio_softc *sc = device_private(self);
	struct fdt_attach_args *faa = aux;
	struct syscon *syscon;
	bus_addr_t addr;
	bus_size_t size;
	bus_size_t gpio_size;
	int phandle = faa->faa_phandle;
	uint32_t v;

	sc->dev = self;
	sc->phandle = phandle;
	sc->bst = faa->faa_bst;
	sc->lp_syscon = fdtbus_syscon_acquire(phandle,
	    "espressif,lp-syscon");
	syscon = fdtbus_syscon_acquire(phandle, "espressif,syscon");
	if (syscon == NULL) {
		aprint_error(": missing clock syscon\n");
		return;
	}
	if (fdtbus_get_reg(phandle, 0, &addr, &size) || size < 0xbf0 ||
	    bus_space_map(sc->bst, addr, size, 0, &sc->gpio)) {
		aprint_error(": cannot map GPIO registers\n");
		return;
	}
	gpio_size = size;
	if (fdtbus_get_reg(phandle, 1, &addr, &size) || size < PIN_MAX * 4 ||
	    bus_space_map(sc->bst, addr, size, 0, &sc->iomux)) {
		aprint_error(": cannot map IO_MUX registers\n");
		bus_space_unmap(sc->bst, sc->gpio, gpio_size);
		return;
	}
	if (fdtbus_get_reg_byname(phandle, "usb-serial-jtag", &addr,
	    &size) == 0 &&
	    size >= USB_SERIAL_JTAG_CONF0 + sizeof(uint32_t) &&
	    bus_space_map(sc->bst, addr, size, 0, &sc->usb_serial_jtag) == 0)
		sc->sc_usb_serial_jtag_mapped = true;
	syscon_lock(syscon);
	v = syscon_read_4(syscon, IOMUX_APB_CLK);
	syscon_write_4(syscon, IOMUX_APB_CLK, v | IOMUX_APB_EN);
	syscon_unlock(syscon);
	mutex_init(&sc->lock, MUTEX_DEFAULT, IPL_VM);
	esp_gpio_init_pins(sc);
	esp_gpio_sysctl_init(sc);
	aprint_naive("\n");
	aprint_normal(": GPIO and pin controller\n");
	fdtbus_register_gpio_controller(self, phandle, &gpio_funcs);
	if (of_hasprop(phandle, "interrupt-controller"))
		fdtbus_register_interrupt_controller(self, phandle,
		    &intr_funcs);
	for (int child = OF_child(phandle); child; child = OF_peer(child))
		fdtbus_register_pinctrl_config(self, child, &pinctrl_funcs);
	esp_gpio_sc = sc;
	esp_gpio_attach_bus(sc);
}
CFATTACH_DECL_NEW(esp32s31_gpio, sizeof(struct esp_gpio_softc), esp_gpio_match,
                  esp_gpio_attach, NULL, NULL);
