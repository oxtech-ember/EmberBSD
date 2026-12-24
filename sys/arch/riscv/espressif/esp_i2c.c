/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * ESP32-S31 I2C controller, as a master.
 *
 * The controller has a list of commands and a FIFO of 32 bytes for each
 * direction.  A transfer that is longer than the FIFO goes in parts: the END
 * command holds the clock low between them.  Register layout and bus timing:
 * ESP-IDF v6.1, components/soc/esp32s31/register/soc/i2c_reg.h and
 * components/esp_hal_i2c/esp32s31/include/hal/i2c_ll.h (Apache-2.0 OR MIT).
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/bitops.h>
#include <sys/bus.h>
#include <sys/condvar.h>
#include <sys/device.h>
#include <sys/kernel.h>
#include <sys/mutex.h>
#include <sys/systm.h>

#include <dev/i2c/i2cvar.h>

#include <dev/fdt/fdtvar.h>
#include <dev/fdt/syscon.h>

#define I2C_SCL_LOW_PERIOD	0x00
#define I2C_CTR			0x04
#define  I2C_CTR_MASTER		__BIT(4)
#define  I2C_CTR_START		__BIT(5)
#define  I2C_CTR_CLK_EN		__BIT(8)
#define  I2C_CTR_FSM_RST	__BIT(10)
#define  I2C_CTR_UPDATE		__BIT(11)
#define I2C_TO			0x0c
#define  I2C_TO_EN		__BIT(5)
#define I2C_FIFO_CONF		0x18
#define  I2C_FIFO_RX_RST	__BIT(12)
#define  I2C_FIFO_TX_RST	__BIT(13)
#define  I2C_FIFO_PRT_EN	__BIT(14)
#define I2C_DATA		0x1c
#define I2C_INT_CLR		0x24
#define I2C_INT_ENA		0x28
#define I2C_INT_STATUS		0x2c
#define  I2C_INT_END		__BIT(3)
#define  I2C_INT_COMPLETE	__BIT(7)
#define  I2C_INT_TIMEOUT	__BIT(8)
#define  I2C_INT_NACK		__BIT(10)
#define  I2C_INT_SCL_TIMEOUT	__BIT(13)
#define  I2C_INT_DONE		(I2C_INT_END | I2C_INT_COMPLETE)
#define  I2C_INT_ERROR		(I2C_INT_TIMEOUT | I2C_INT_NACK | \
				 I2C_INT_SCL_TIMEOUT)
#define I2C_SDA_HOLD		0x30
#define I2C_SDA_SAMPLE		0x34
#define I2C_SCL_HIGH_PERIOD	0x38
#define  I2C_SCL_WAIT_HIGH	__BITS(15, 9)
#define I2C_SCL_START_HOLD	0x40
#define I2C_SCL_RSTART_SETUP	0x44
#define I2C_SCL_STOP_HOLD	0x48
#define I2C_SCL_STOP_SETUP	0x4c
#define I2C_FILTER_CFG		0x50
#define  I2C_FILTER_7		(__BITS(9, 8) | 0x77)
#define I2C_COMD(n)		(0x58 + 4 * (n))
#define  I2C_CMD_WRITE		(1 << 11 | __BIT(8))	/* check the ACK */
#define  I2C_CMD_STOP		(2 << 11)
#define  I2C_CMD_READ		(3 << 11)
#define  I2C_CMD_NACK		__BIT(10)		/* after a read */
#define  I2C_CMD_END		(4 << 11)
#define  I2C_CMD_RSTART		(6 << 11)
#define I2C_SCL_ST_TO		0x78
#define I2C_SCL_MAIN_ST_TO	0x7c
#define I2C_SCL_SP_CONF		0x80
#define  I2C_SCL_RST_SLV_EN	__BIT(0)
#define  I2C_SCL_RST_SLV_9	(9 << 1)

#define I2C_FIFO_LEN		32
#define I2C_SOURCE_HZ		40000000	/* the crystal */
#define I2C_WAIT_MS		50		/* 32 bytes need 3 at 100 kHz */
#define I2C_STRETCH_MAX		23		/* longer than I2C_WAIT_MS */

/* The clock register of the port, in hp_sys_clkrst. */
#define CLKRST_I2C_CTRL0(port)	(0xdc + 4 * (port))
#define  CLKRST_APB_CLK_EN	__BIT(0)
#define  CLKRST_RST_EN		__BIT(1)
#define  CLKRST_CLK_EN		__BIT(4)
#define  CLKRST_DIV		__BITS(12, 5)

struct espi2c_softc {
	bus_space_tag_t		sc_bst;
	bus_space_handle_t	sc_bsh;
	struct i2c_controller	sc_ic;
	kmutex_t		sc_lock;
	kcondvar_t		sc_cv;
	uint32_t		sc_status;	/* protected by sc_lock */
	u_int			sc_ncmd;	/* commands in the list */
};

#define I2C_READ(sc, reg) \
	bus_space_read_4((sc)->sc_bst, (sc)->sc_bsh, (reg))
#define I2C_WRITE(sc, reg, val) \
	bus_space_write_4((sc)->sc_bst, (sc)->sc_bsh, (reg), (val))

static int	espi2c_match(device_t, cfdata_t, void *);
static void	espi2c_attach(device_t, device_t, void *);

CFATTACH_DECL_NEW(espi2c, sizeof(struct espi2c_softc),
    espi2c_match, espi2c_attach, NULL, NULL);

static const struct device_compatible_entry compat_data[] = {
	{ .compat = "espressif,esp32s31-i2c" },
	DEVICE_COMPAT_EOL
};

static void
espi2c_command(struct espi2c_softc *sc, uint32_t cmd)
{

	I2C_WRITE(sc, I2C_COMD(sc->sc_ncmd++), cmd);
}

/* Stop the state machine, and give a slave clocks until it releases SDA. */
static void
espi2c_reset(struct espi2c_softc *sc)
{

	I2C_WRITE(sc, I2C_CTR, I2C_READ(sc, I2C_CTR) | I2C_CTR_FSM_RST);
	I2C_WRITE(sc, I2C_SCL_SP_CONF, I2C_SCL_RST_SLV_9 | I2C_SCL_RST_SLV_EN);
	I2C_WRITE(sc, I2C_CTR, I2C_READ(sc, I2C_CTR) | I2C_CTR_UPDATE);
	for (u_int i = 0; i < 100 && (I2C_READ(sc, I2C_SCL_SP_CONF) &
	    I2C_SCL_RST_SLV_EN) != 0; i++)
		delay(10);
	I2C_WRITE(sc, I2C_SCL_SP_CONF, 0);
	I2C_WRITE(sc, I2C_CTR, I2C_READ(sc, I2C_CTR) | I2C_CTR_UPDATE);
}

/* Run the list of commands. */
static int
espi2c_run(struct espi2c_softc *sc, int flags)
{
	uint32_t status;
	int error = 0;

	sc->sc_ncmd = 0;
	I2C_WRITE(sc, I2C_INT_CLR, UINT32_MAX);
	mutex_enter(&sc->sc_lock);
	sc->sc_status = 0;
	I2C_WRITE(sc, I2C_INT_ENA, I2C_INT_DONE | I2C_INT_ERROR);
	I2C_WRITE(sc, I2C_CTR, I2C_READ(sc, I2C_CTR) | I2C_CTR_UPDATE);
	I2C_WRITE(sc, I2C_CTR, I2C_READ(sc, I2C_CTR) | I2C_CTR_START);
	if (flags & I2C_F_POLL) {
		for (u_int i = 0; i < I2C_WAIT_MS * 100 &&
		    (sc->sc_status = I2C_READ(sc, I2C_INT_STATUS)) == 0; i++)
			delay(10);
	} else {
		while (sc->sc_status == 0 && error == 0)
			error = cv_timedwait(&sc->sc_cv, &sc->sc_lock,
			    MAX(2, mstohz(I2C_WAIT_MS)));
	}
	I2C_WRITE(sc, I2C_INT_ENA, 0);
	status = sc->sc_status;
	mutex_exit(&sc->sc_lock);

	if (status & I2C_INT_NACK)
		return ENXIO;
	if (status & I2C_INT_ERROR)
		return EIO;
	return status == 0 ? ETIMEDOUT : 0;
}

static void
espi2c_fifo_reset(struct espi2c_softc *sc)
{

	I2C_WRITE(sc, I2C_FIFO_CONF,
	    I2C_FIFO_PRT_EN | I2C_FIFO_RX_RST | I2C_FIFO_TX_RST);
	I2C_WRITE(sc, I2C_FIFO_CONF, I2C_FIFO_PRT_EN);
}

static int
espi2c_exec(void *priv, i2c_op_t op, i2c_addr_t addr, const void *cmdbuf,
    size_t cmdlen, void *databuf, size_t len, int flags)
{
	struct espi2c_softc * const sc = priv;
	const bool read = I2C_OP_READ_P(op);
	const uint32_t last = I2C_OP_STOP_P(op) ? I2C_CMD_STOP : I2C_CMD_END;
	const uint8_t *cmd = cmdbuf;
	uint8_t *data = databuf;
	size_t left = cmdlen + (read ? 0 : len);
	u_int n = 0;
	int error;

	if (addr > 0x7f)
		return EINVAL;
	sc->sc_ncmd = 0;
	espi2c_fifo_reset(sc);

	if (!read || cmdlen != 0) {
		espi2c_command(sc, I2C_CMD_RSTART);
		I2C_WRITE(sc, I2C_DATA, addr << 1);
		n = 1;
		for (;;) {
			/* Keep one byte for the address of the read. */
			for (; left != 0 && n < I2C_FIFO_LEN - 1; left--, n++) {
				if (cmdlen != 0) {
					I2C_WRITE(sc, I2C_DATA, *cmd++);
					cmdlen--;
				} else {
					I2C_WRITE(sc, I2C_DATA, *data++);
				}
			}
			espi2c_command(sc, I2C_CMD_WRITE | n);
			if (left == 0)
				break;
			espi2c_command(sc, I2C_CMD_END);
			error = espi2c_run(sc, flags);
			if (error != 0)
				goto fail;
			espi2c_fifo_reset(sc);
			n = 0;
		}
	}
	if (!read) {
		espi2c_command(sc, last);
		error = espi2c_run(sc, flags);
		if (error != 0)
			goto fail;
		return 0;
	}

	espi2c_command(sc, I2C_CMD_RSTART);
	I2C_WRITE(sc, I2C_DATA, addr << 1 | 1);
	espi2c_command(sc, I2C_CMD_WRITE | 1);
	do {
		n = MIN(len, I2C_FIFO_LEN);
		len -= n;
		if (len != 0) {
			espi2c_command(sc, I2C_CMD_READ | n);
			espi2c_command(sc, I2C_CMD_END);
		} else {
			if (n > 1)
				espi2c_command(sc, I2C_CMD_READ | (n - 1));
			if (n > 0)
				espi2c_command(sc,
				    I2C_CMD_READ | I2C_CMD_NACK | 1);
			espi2c_command(sc, last);
		}
		error = espi2c_run(sc, flags);
		if (error != 0)
			goto fail;
		while (n-- != 0)
			*data++ = I2C_READ(sc, I2C_DATA) & 0xff;
	} while (len != 0);
	return 0;

fail:
	if (error == ENXIO) {
		/* The controller keeps the bus after a missing ACK. */
		sc->sc_ncmd = 0;
		espi2c_command(sc, I2C_CMD_STOP);
		if (espi2c_run(sc, flags) == 0)
			return error;
	}
	espi2c_reset(sc);
	return error;
}

static int
espi2c_intr(void *priv)
{
	struct espi2c_softc * const sc = priv;
	uint32_t status;

	mutex_enter(&sc->sc_lock);
	status = I2C_READ(sc, I2C_INT_STATUS);
	if (status != 0) {
		/* The other status bits stay clear until the next list. */
		I2C_WRITE(sc, I2C_INT_ENA, 0);
		sc->sc_status |= status;
		cv_signal(&sc->sc_cv);
	}
	mutex_exit(&sc->sc_lock);
	return status != 0;
}

/* The same calculation as i2c_ll_master_cal_bus_clk(). */
static void
espi2c_timing(struct espi2c_softc *sc, struct syscon *syscon, u_int port,
    u_int freq)
{
	const uint32_t div = I2C_SOURCE_HZ / (freq * 1024) + 1;
	const uint32_t half = I2C_SOURCE_HZ / div / freq / 2;
	const uint32_t wait = freq >= 80000 ? half / 2 - 2 : half / 4;

	syscon_lock(syscon);
	syscon_write_4(syscon, CLKRST_I2C_CTRL0(port),
	    CLKRST_APB_CLK_EN | CLKRST_CLK_EN | CLKRST_RST_EN);
	syscon_write_4(syscon, CLKRST_I2C_CTRL0(port),
	    CLKRST_APB_CLK_EN | CLKRST_CLK_EN | __SHIFTIN(div - 1, CLKRST_DIV));
	syscon_unlock(syscon);

	I2C_WRITE(sc, I2C_CTR, I2C_CTR_MASTER | I2C_CTR_CLK_EN);
	I2C_WRITE(sc, I2C_SCL_LOW_PERIOD, half - 1);
	I2C_WRITE(sc, I2C_SCL_HIGH_PERIOD,
	    (half - wait) | __SHIFTIN(wait, I2C_SCL_WAIT_HIGH));
	I2C_WRITE(sc, I2C_SDA_HOLD, half / 4 - 1);
	I2C_WRITE(sc, I2C_SDA_SAMPLE, half / 2 - 1);
	I2C_WRITE(sc, I2C_SCL_RSTART_SETUP, half - 1);
	I2C_WRITE(sc, I2C_SCL_STOP_SETUP, half - 1);
	I2C_WRITE(sc, I2C_SCL_START_HOLD, half - 1);
	I2C_WRITE(sc, I2C_SCL_STOP_HOLD, half - 1);
	/*
	 * The clock can stay low for this long: a fuel gauge holds it while it
	 * prepares the data, and this controller holds it between two lists.
	 * The driver has its own limit, I2C_WAIT_MS.
	 */
	I2C_WRITE(sc, I2C_TO, I2C_TO_EN | I2C_STRETCH_MAX);
	I2C_WRITE(sc, I2C_SCL_ST_TO, I2C_STRETCH_MAX);
	I2C_WRITE(sc, I2C_SCL_MAIN_ST_TO, I2C_STRETCH_MAX);
	I2C_WRITE(sc, I2C_FILTER_CFG, I2C_FILTER_7);
	I2C_WRITE(sc, I2C_INT_ENA, 0);
}

static int
espi2c_match(device_t parent, cfdata_t cf, void *aux)
{
	const struct fdt_attach_args * const faa = aux;

	return of_compatible_match(faa->faa_phandle, compat_data);
}

static void
espi2c_attach(device_t parent, device_t self, void *aux)
{
	struct espi2c_softc * const sc = device_private(self);
	const struct fdt_attach_args * const faa = aux;
	const int phandle = faa->faa_phandle;
	struct syscon *syscon;
	bus_addr_t addr;
	bus_size_t size;
	u_int freq, port;

	sc->sc_bst = faa->faa_bst;
	if (of_getprop_uint32(phandle, "clock-frequency", &freq) != 0)
		freq = 100000;
	syscon = fdtbus_syscon_acquire(phandle, "espressif,syscon");
	if (syscon == NULL || freq < 10000 || freq > 400000 ||
	    of_getprop_uint32(phandle, "espressif,port", &port) != 0 ||
	    port > 1 || fdtbus_get_reg(phandle, 0, &addr, &size) != 0 ||
	    bus_space_map(sc->sc_bst, addr, size, 0, &sc->sc_bsh) != 0) {
		aprint_error(": invalid node\n");
		return;
	}
	mutex_init(&sc->sc_lock, MUTEX_DEFAULT, IPL_VM);
	cv_init(&sc->sc_cv, device_xname(self));
	/* Give the pins to a controller that already releases both lines. */
	espi2c_timing(sc, syscon, port, freq);
	I2C_WRITE(sc, I2C_CTR, I2C_READ(sc, I2C_CTR) | I2C_CTR_UPDATE);
	if (fdtbus_pinctrl_set_config_index(phandle, 0) != 0) {
		aprint_error(": cannot configure the pins\n");
		return;
	}
	espi2c_reset(sc);
	if (fdtbus_intr_establish_xname(phandle, 0, IPL_VM, FDT_INTR_MPSAFE,
	    espi2c_intr, sc, device_xname(self)) == NULL) {
		aprint_error(": cannot establish the interrupt\n");
		return;
	}

	iic_tag_init(&sc->sc_ic);
	sc->sc_ic.ic_cookie = sc;
	sc->sc_ic.ic_exec = espi2c_exec;
	aprint_naive("\n");
	aprint_normal(": I2C, %u kHz\n", freq / 1000);
	iicbus_attach(self, &sc->sc_ic);
}
