/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 EmberBSD contributors.
 */

/*
 * ESP32-S31 light sleep of the whole chip.
 *
 * The crystal and all PLLs stop.  The memories and the registers of all units
 * keep their contents, so the drivers have nothing to save.  The timer of the
 * low-power part or a low level at one of the "wakeup-gpios" ends the sleep.
 * See README.sleep.md.
 *
 * The register values are those of ESP-IDF for a light sleep with external
 * RAM: esp_hw_support/port/esp32s31/{pmu_init,pmu_param,pmu_sleep,rtc_clk}.c
 * and esp_hw_support/sleep_modes.c, Apache-2.0.
 */

#include <sys/cdefs.h>
__RCSID("$NetBSD$");

#include "opt_riscv_fast_text.h"

#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/bus.h>
#include <sys/cpu.h>
#include <sys/device.h>
#include <sys/intr.h>
#include <sys/kernel.h>
#include <sys/proc.h>
#include <sys/psref.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/timevar.h>

#include <net/if.h>
#include <net/if_types.h>

#include <dev/fdt/fdtvar.h>
#include <dev/fdt/syscon.h>

#include <riscv/espressif/esp_sleepvar.h>
#include <riscv/sysreg.h>

#ifndef RISCV_FAST_TEXT
#error The sleep needs code in the internal RAM: options RISCV_FAST_TEXT
#endif

/* The timer of the low-power part.  Its clock is an RC oscillator, 136 kHz. */
#define	RTCTIMER_TARGET_LO		0x00
#define	RTCTIMER_TARGET_HI		0x04
#define	 RTCTIMER_TARGET_EN			__BIT(31)
#define	RTCTIMER_UPDATE			0x10
#define	 RTCTIMER_UPDATE_NOW			__BIT(27)
#define	RTCTIMER_VALUE_LO		0x14
#define	RTCTIMER_VALUE_HI		0x18
#define	RTCTIMER_INT_CLR		0x34
#define	 RTCTIMER_INT_WAKEUP			__BIT(31)
#define	RTCTIMER_HI_MASK		__BITS(15, 0)

/* Its watchdog.  The first stage counts pairs of cycles. */
#define	RTCWDT_CONFIG			0x00
#define	 RTCWDT_CONFIG_EN			__BIT(31)
#define	 RTCWDT_CONFIG_STAGE0_RESET_ALL		__SHIFTIN(4, __BITS(30, 28))
#define	 RTCWDT_CONFIG_RESET_LENGTH		__BITS(18, 13)
#define	RTCWDT_STAGE0			0x04
#define	RTCWDT_FEED			0x14
#define	 RTCWDT_FEED_NOW			__BIT(31)
#define	RTCWDT_PROTECT			0x18
#define	 RTCWDT_PROTECT_KEY			0x50d83aa1

/* The clock of the power management unit in the sleep. */
#define	LPCLK_ROOT			0x00
#define	 LPCLK_ROOT_FAST_SEL			__BITS(27, 26)	/* 0: RC */

/* The calibration of the PLL of the radio. */
#define	ANABUS_CONF			0x818
#define	 ANABUS_CONF_PLL_CAL			__BITS(3, 2)
#define	 ANABUS_CONF_PLL_CAL_START		__SHIFTIN(2, ANABUS_CONF_PLL_CAL)
#define	 ANABUS_CONF_PLL_CAL_STOP		__SHIFTIN(1, ANABUS_CONF_PLL_CAL)
#define	 ANABUS_CONF_PLL_CAL_DONE		__BIT(24)

/* The power management unit. */
#define	PMU_HP_ACTIVE_CNTL		0x018
#define	 PMU_HP_CNTL_LP_BUS			__BIT(23)
#define	PMU_HP_ACTIVE_SYSCLK		0x030
#define	 PMU_HP_SYSCLK_EN			__BIT(27)
#define	PMU_RF_POWER			0x184
#define	PMU_WAKEUP_SOURCES		0x158
#define	 PMU_WAKEUP_GPIO			__BIT(2)
#define	 PMU_WAKEUP_TIMER			__BIT(13)
#define	PMU_WAKEUP_CAUSE		0x170

static const struct {
	uint16_t	reg;
	uint32_t	value;
} espsleep_pmu_regs[] = {
	/* Without these two, the bus to the low-power part is dead later. */
	{ PMU_HP_ACTIVE_CNTL, PMU_HP_CNTL_LP_BUS },
	{ PMU_HP_ACTIVE_SYSCLK, PMU_HP_SYSCLK_EN },
	/* The main part in the sleep: no clocks, its power stays on. */
	{ 0x084, 0 }, { 0x088, 0 }, { 0x08c, 0 }, { 0x090, 0 },	/* gates */
	{ 0x098, 0x2b800000 },		/* stop the processor, keep the pads */
	{ 0x09c, 0x00300000 },		/* no PLL */
	{ 0x0a0, 0x80000000 },		/* bias; bit 30 must be 0 for the PSRAM */
	{ 0x0a4, 0x21100200 }, { 0x0a8, 0xffffffff }, { 0x0ac, 0xffffffff },
	{ 0x0b0, 0x30000000 },		/* the crystal, if a clock is necessary */
	{ 0x0b4, 0x08040000 },		/* regulator at 0.6 V */
	{ 0x0bc, 0 },			/* no crystal */
	/* The low-power part, for the main part active and then in the sleep. */
	{ 0x0c0, 0xe0400000 }, { 0x0d0, 0x70000000 },
	{ 0x0d8, 0x60400000 }, { 0x0e0, 0 }, { 0x0e4, 0x80000000 },
	{ 0x0e8, 0x30000000 }, { 0x0ec, 0x80000000 },
	/* Times, in cycles of the 20 MHz RC oscillator or of the slow clock. */
	{ 0x114, 0x140a1fe0 }, { 0x118, 0x14287e00 }, { 0x11c, 0x14141414 },
	{ 0x14c, 0x03e81388 }, { 0x15c, 0x00023c3c }, { 0x164, 0x14027116 },
	{ 0x16c, 0x0c080000 },
	/* The state of the unit controls each power domain, and nothing else. */
	{ 0x120, 0 }, { 0x124, 0 }, { 0x128, 0 }, { 0x12c, 0 }, { 0x130, 0 },
	{ 0x134, 0 }, { 0x138, 0 },
	{ 0x13c, 0x80000000 }, { 0x140, 0xfffe0000 },	/* keep all memories */
};

#define	ESPSLEEP_NPINS		4
#define	ESPSLEEP_SLOW_HZ	136000		/* before the first measurement */
#define	ESPSLEEP_MAX_SECONDS	(12 * 60 * 60)	/* the watchdog has 32 bits */
#define	ESPSLEEP_WDT_SECONDS	10		/* more than the longest wakeup */

struct espsleep_softc {
	device_t		sc_dev;
	bus_space_tag_t		sc_bst;
	bus_space_handle_t	sc_timer;
	bus_space_handle_t	sc_wdt;
	bus_space_handle_t	sc_clock;
	bus_space_handle_t	sc_anabus;
	struct syscon		*sc_pmu;
	struct sysctllog	*sc_sysctllog;
	u_int			sc_pins[ESPSLEEP_NPINS];
	u_int			sc_npins;
	volatile u_int		sc_busy;
	uint64_t		sc_slow0;	/* the slow clock and the */
	struct bintime		sc_up0;		/* time, at the same moment */
	u_int			sc_slow_hz;
	int			sc_seconds;	/* of the last sleep */
	char			sc_wakeup[8];	/* its end: "timer" or "pin" */
};

static const struct device_compatible_entry compat_data[] = {
	{ .compat = "espressif,esp32s31-light-sleep" },
	DEVICE_COMPAT_EOL
};

/*
 * From here to espsleep_enter(), the code is in the internal RAM, and has its
 * own stack there.  The external RAM has the page tables, so the MMU is off:
 * all addresses are physical, and it is not possible to call other code.
 */
#define	SLEEP_CODE		__section(".text.espsleep") __noinline \
				__attribute__((no_stack_protector))
#define	REG(addr)		(*(volatile uint32_t *)(addr))

#define	SPI2_CMD		0x2038f000
#define	 SPI2_CMD_BUSY			__BIT(24)
#define	PSRAM_AXI_STATE		0x20502178
#define	 PSRAM_AXI_STATE_IDLE		0xfc000000
#define	PSRAM_PIN(n)		(0x2058401c + 4 * (n))
#define	 PSRAM_PINS			11
#define	 PSRAM_PIN_DQS			8
#define	 PSRAM_PIN_HOLD			__BIT(15)
#define	 PSRAM_PIN_DQS_HOLD		__BIT(22)
#define	HPCLK_SOURCE		0x20587000	/* then the dividers */
#define	 HPCLK_NREGS			5
#define	HPCLK_UPDATE		0x20587014
#define	 HPCLK_UPDATE_START		__BIT(0)
#define	HPCLK_PSRAM		0x20587068
#define	 HPCLK_PSRAM_SOURCE		__BITS(6, 5)	/* 0: crystal */
#define	 HPCLK_PSRAM_EN			(__BIT(8) | __BIT(7) | __BIT(0))
#define	HPCLK_PLL_CAL		0x20587174
#define	 HPCLK_PLL_CAL_CPU_END		__BIT(2)
#define	 HPCLK_PLL_CAL_CPU_STOP		__BIT(3)
#define	 HPCLK_PLL_CAL_MEM_END		__BIT(8)
#define	 HPCLK_PLL_CAL_MEM_STOP		__BIT(9)
#define	LPCLK_MEM_PLL		0x20701054
#define	 LPCLK_MEM_PLL_DIV		__BITS(10, 3)
#define	PMU_SLEEP		0x20704150
#define	 PMU_SLEEP_START		__BIT(31)
#define	PMU_INT_RAW		0x2070418c
#define	PMU_INT_CLR		0x20704198
#define	 PMU_INT_WAKEUP			__BIT(31)
#define	 PMU_INT_REJECT			__BIT(30)

SLEEP_CODE static void
espsleep_hold_psram(bool hold)
{
	for (u_int n = 0; n < PSRAM_PINS; n++) {
		const uint32_t bit = n == PSRAM_PIN_DQS ?
		    PSRAM_PIN_DQS_HOLD : PSRAM_PIN_HOLD;

		if (hold)
			REG(PSRAM_PIN(n)) |= bit;
		else
			REG(PSRAM_PIN(n)) &= ~bit;
	}
}

SLEEP_CODE static void
espsleep_set_clock(const uint32_t *regs)
{
	for (u_int i = HPCLK_NREGS; i-- > 0;)
		REG(HPCLK_SOURCE + 4 * i) = regs[i];
	REG(HPCLK_UPDATE) = HPCLK_UPDATE_START;
	while ((REG(HPCLK_UPDATE) & HPCLK_UPDATE_START) != 0)
		continue;
}

/* The watchdog of the low-power part ends a loop that does not end. */
SLEEP_CODE static void
espsleep_calibrate(uint32_t stop, uint32_t end)
{
	REG(HPCLK_PLL_CAL) &= ~stop;
	if (stop == HPCLK_PLL_CAL_MEM_STOP)
		REG(LPCLK_MEM_PLL) = (REG(LPCLK_MEM_PLL) &
		    ~LPCLK_MEM_PLL_DIV) | __SHIFTIN(24, LPCLK_MEM_PLL_DIV);
	while ((REG(HPCLK_PLL_CAL) & end) == 0)
		continue;
	for (volatile int i = 0; i < 100; i++)	/* 10 us */
		continue;
	REG(HPCLK_PLL_CAL) |= stop;
}

SLEEP_CODE __used static void
espsleep_core(void)
{
	/* The crystal, 40 MHz, for the processor and all buses. */
	uint32_t slow[HPCLK_NREGS], fast[HPCLK_NREGS];
	uint32_t psram;

	while ((REG(SPI2_CMD) & SPI2_CMD_BUSY) != 0)
		continue;
	while (REG(PSRAM_AXI_STATE) != PSRAM_AXI_STATE_IDLE)
		continue;
	espsleep_hold_psram(true);
	for (u_int i = 0; i < HPCLK_NREGS; i++) {
		fast[i] = REG(HPCLK_SOURCE + 4 * i);
		slow[i] = 0;
	}
	espsleep_set_clock(slow);
	psram = REG(HPCLK_PSRAM);
	REG(HPCLK_PSRAM) = psram & ~(HPCLK_PSRAM_SOURCE | HPCLK_PSRAM_EN);

	REG(PMU_INT_CLR) = PMU_INT_WAKEUP | PMU_INT_REJECT;
	REG(PMU_SLEEP) = PMU_SLEEP_START;
	while ((REG(PMU_INT_RAW) & (PMU_INT_WAKEUP | PMU_INT_REJECT)) == 0)
		continue;

	/* The PLLs run again, but at a wrong frequency. */
	espsleep_calibrate(HPCLK_PLL_CAL_CPU_STOP, HPCLK_PLL_CAL_CPU_END);
	REG(LPCLK_MEM_PLL) = (REG(LPCLK_MEM_PLL) & ~LPCLK_MEM_PLL_DIV) |
	    __SHIFTIN(9, LPCLK_MEM_PLL_DIV);
	espsleep_calibrate(HPCLK_PLL_CAL_MEM_STOP, HPCLK_PLL_CAL_MEM_END);
	REG(HPCLK_PSRAM) = psram & ~HPCLK_PSRAM_SOURCE;
	REG(HPCLK_PSRAM) = psram;
	espsleep_hold_psram(false);
	espsleep_set_clock(fast);
}

void	espsleep_enter(void);
__asm__(
"	.pushsection .text.espsleep,\"ax\",@progbits\n"
"	.balign	16\n"
"	.space	384\n"
"1:\n"
"	.globl	espsleep_enter\n"
"	.type	espsleep_enter, @function\n"
"espsleep_enter:\n"
"	addi	sp, sp, -16\n"
"	sw	ra, 0(sp)\n"
"	sw	s0, 4(sp)\n"
"	sw	s1, 8(sp)\n"
"	mv	s0, sp\n"
"	csrr	s1, satp\n"
"	lla	sp, 1b\n"
"	csrw	satp, zero\n"
"	sfence.vma\n"
"	call	espsleep_core\n"
"	csrw	satp, s1\n"
"	sfence.vma\n"
"	mv	sp, s0\n"
"	lw	ra, 0(sp)\n"
"	lw	s0, 4(sp)\n"
"	lw	s1, 8(sp)\n"
"	addi	sp, sp, 16\n"
"	ret\n"
"	.size	espsleep_enter, . - espsleep_enter\n"
"	.popsection\n");

static uint64_t
espsleep_slow_count(struct espsleep_softc *sc)
{
	bus_space_write_4(sc->sc_bst, sc->sc_timer, RTCTIMER_UPDATE,
	    RTCTIMER_UPDATE_NOW);
	const uint32_t lo = bus_space_read_4(sc->sc_bst, sc->sc_timer,
	    RTCTIMER_VALUE_LO);
	const uint32_t hi = bus_space_read_4(sc->sc_bst, sc->sc_timer,
	    RTCTIMER_VALUE_HI) & RTCTIMER_HI_MASK;

	return ((uint64_t)hi << 32) | lo;
}

/* The rate of the slow clock depends on the chip and on the temperature. */
static void
espsleep_measure(struct espsleep_softc *sc)
{
	const uint64_t slow = espsleep_slow_count(sc);
	struct bintime up;
	uint64_t us;

	binuptime(&up);
	bintime_sub(&up, &sc->sc_up0);
	us = up.sec * 1000000 + (((up.frac >> 32) * 1000000) >> 32);
	if (us >= 1000000)
		sc->sc_slow_hz = (slow - sc->sc_slow0) * 1000000 / us;
}

static void
espsleep_watchdog(struct espsleep_softc *sc, uint64_t cycles)
{
	const bus_space_tag_t bst = sc->sc_bst;
	const bus_space_handle_t bsh = sc->sc_wdt;

	bus_space_write_4(bst, bsh, RTCWDT_PROTECT, RTCWDT_PROTECT_KEY);
	bus_space_write_4(bst, bsh, RTCWDT_CONFIG, 0);
	if (cycles != 0) {
		bus_space_write_4(bst, bsh, RTCWDT_STAGE0,
		    (uint32_t)(cycles / 2));
		bus_space_write_4(bst, bsh, RTCWDT_FEED, RTCWDT_FEED_NOW);
		bus_space_write_4(bst, bsh, RTCWDT_CONFIG, RTCWDT_CONFIG_EN |
		    RTCWDT_CONFIG_STAGE0_RESET_ALL | RTCWDT_CONFIG_RESET_LENGTH);
	}
	bus_space_write_4(bst, bsh, RTCWDT_PROTECT, 0);
}

static int
espsleep_calibrate_radio(struct espsleep_softc *sc)
{
	const uint32_t conf = bus_space_read_4(sc->sc_bst, sc->sc_anabus,
	    ANABUS_CONF) & ~ANABUS_CONF_PLL_CAL;
	u_int guard = 1000;

	bus_space_write_4(sc->sc_bst, sc->sc_anabus, ANABUS_CONF,
	    conf | ANABUS_CONF_PLL_CAL_START);
	while ((bus_space_read_4(sc->sc_bst, sc->sc_anabus, ANABUS_CONF) &
	    ANABUS_CONF_PLL_CAL_DONE) == 0 && --guard != 0)
		delay(1);
	bus_space_write_4(sc->sc_bst, sc->sc_anabus, ANABUS_CONF,
	    conf | ANABUS_CONF_PLL_CAL_STOP);

	return guard != 0 ? 0 : ETIMEDOUT;
}

/* The external RAM stops in the sleep, so nobody else can use it. */
static bool
espsleep_dma_active(void)
{

	return esp_ahb_gdma_active() || esp_axi_gdma_active() ||
	    esp_ppa_active();
}

/* Sleep with the interrupts off, and give the time that the clock missed. */
static int
espsleep_sleep(struct espsleep_softc *sc, u_int seconds,
    struct timespec *missedp)
{
	struct bintime before, after, missed;
	uint64_t slow, us;
	uint32_t cause, power;
	int error;

	const int s = splhigh();
	const register_t sstatus = csr_sstatus_read();
	csr_sstatus_clear(SR_SIE);

	if (espsleep_dma_active()) {
		error = EBUSY;
		goto out;
	}
	espsleep_measure(sc);
	for (u_int i = 0; i < sc->sc_npins; i++)
		esp32s31_gpio_wakeup(sc->sc_pins[i], true);
	syscon_lock(sc->sc_pmu);
	power = syscon_read_4(sc->sc_pmu, PMU_RF_POWER);
	syscon_write_4(sc->sc_pmu, PMU_RF_POWER, 0);
	syscon_write_4(sc->sc_pmu, PMU_WAKEUP_SOURCES, PMU_WAKEUP_TIMER |
	    (sc->sc_npins != 0 ? PMU_WAKEUP_GPIO : 0));
	syscon_unlock(sc->sc_pmu);

	binuptime(&before);
	slow = espsleep_slow_count(sc);
	const uint64_t end = slow + (uint64_t)seconds * sc->sc_slow_hz;
	bus_space_write_4(sc->sc_bst, sc->sc_timer, RTCTIMER_INT_CLR,
	    RTCTIMER_INT_WAKEUP);
	bus_space_write_4(sc->sc_bst, sc->sc_timer, RTCTIMER_TARGET_LO,
	    (uint32_t)end);
	bus_space_write_4(sc->sc_bst, sc->sc_timer, RTCTIMER_TARGET_HI,
	    ((uint32_t)(end >> 32) & RTCTIMER_HI_MASK) | RTCTIMER_TARGET_EN);
	espsleep_watchdog(sc,
	    ((uint64_t)seconds + ESPSLEEP_WDT_SECONDS) * sc->sc_slow_hz);

	espsleep_enter();

	espsleep_watchdog(sc, 0);
	bus_space_write_4(sc->sc_bst, sc->sc_timer, RTCTIMER_TARGET_HI, 0);
	binuptime(&after);
	slow = espsleep_slow_count(sc) - slow;
	syscon_lock(sc->sc_pmu);
	cause = syscon_read_4(sc->sc_pmu, PMU_WAKEUP_CAUSE);
	syscon_write_4(sc->sc_pmu, PMU_RF_POWER, power);
	syscon_unlock(sc->sc_pmu);
	for (u_int i = 0; i < sc->sc_npins; i++)
		esp32s31_gpio_wakeup(sc->sc_pins[i], false);
	if (espsleep_calibrate_radio(sc) != 0)
		aprint_error_dev(sc->sc_dev, "no calibration of the radio PLL\n");
	error = 0;

	/* The system timer stopped with the crystal. */
	us = slow * 1000000 / sc->sc_slow_hz;
	missed.sec = us / 1000000;
	missed.frac = (((us % 1000000) << 32) / 1000000) << 32;
	bintime_sub(&after, &before);
	if (bintimecmp(&missed, &after, >))
		bintime_sub(&missed, &after);
	else
		missed = (struct bintime){ 0 };
	bintime2timespec(&missed, missedp);

	sc->sc_seconds = us / 1000000;
	strlcpy(sc->sc_wakeup, (cause & PMU_WAKEUP_GPIO) != 0 ? "pin" : "timer",
	    sizeof(sc->sc_wakeup));
	binuptime(&sc->sc_up0);
	sc->sc_slow0 = espsleep_slow_count(sc);
out:
	csr_sstatus_set(sstatus & SR_SIE);
	splx(s);

	return error;
}

/* The radio loses its power, so its interface goes down, and up again. */
static void
espsleep_interfaces(bool up, uint32_t *indexes)
{
	const int bound = curlwp_bind();

	if (!up)
		*indexes = 0;
	for (u_int i = 1; i < 32; i++) {
		struct psref psref;
		struct ifnet * const ifp = if_get_byindex(i, &psref);

		if (ifp == NULL)
			continue;
		if (ifp->if_type == IFT_ETHER) {
			IFNET_LOCK(ifp);
			if (!up && (ifp->if_flags & IFF_UP) != 0) {
				*indexes |= __BIT(i);
				(void)if_flags_set(ifp, ifp->if_flags & ~IFF_UP);
			} else if (up && (*indexes & __BIT(i)) != 0)
				(void)if_flags_set(ifp, ifp->if_flags | IFF_UP);
			IFNET_UNLOCK(ifp);
		}
		if_put(ifp, &psref);
	}
	curlwp_bindx(bound);
}

/* The drivers of the I2C chips that need less power in a suspend. */
static void
espsleep_chips(bool up)
{
	deviter_t di;
	device_t dev;

	KERNEL_LOCK(1, NULL);
	for (dev = deviter_first(&di, 0); dev != NULL; dev = deviter_next(&di)) {
		if (device_parent(dev) == NULL ||
		    !device_is_a(device_parent(dev), "iic"))
			continue;
		if (up)
			(void)pmf_device_resume(dev, PMF_Q_SELF);
		else
			(void)pmf_device_suspend(dev, PMF_Q_SELF);
	}
	deviter_release(&di);
	KERNEL_UNLOCK_ONE(NULL);
}

static int
espsleep_sysctl(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct espsleep_softc * const sc = node.sysctl_data;
	int error, seconds = sc->sc_seconds;
	struct timespec now, missed;
	uint32_t indexes;

	node.sysctl_data = &seconds;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error != 0 || newp == NULL)
		return error;
	if (seconds < 1 || seconds > ESPSLEEP_MAX_SECONDS)
		return EINVAL;
	if (atomic_swap_uint(&sc->sc_busy, 1) != 0)
		return EBUSY;

	sysctl_unlock();
	/* The display ends its work soon.  An open sound does not. */
	for (u_int tries = 0; tries < 20 && espsleep_dma_active(); tries++)
		(void)kpause("espsleep", false, mstohz(50), NULL);
	if (espsleep_dma_active()) {
		error = EBUSY;
		goto out;
	}
	espsleep_chips(false);
	espsleep_interfaces(false, &indexes);
	for (u_int tries = 0; tries < 20; tries++) {
		(void)kpause("espsleep", false, mstohz(50), NULL);
		error = espsleep_sleep(sc, seconds, &missed);
		if (error == 0) {
			nanotime(&now);
			timespecadd(&now, &missed, &now);
			error = settime(curproc, &now);
			break;
		}
	}
	espsleep_interfaces(true, &indexes);
	espsleep_chips(true);
out:
	sysctl_relock();
	atomic_store_release(&sc->sc_busy, 0);

	return error;
}

static void
espsleep_sysctl_init(struct espsleep_softc *sc)
{
	int error;

	error = sysctl_createv(&sc->sc_sysctllog, 0, NULL, NULL,
	    CTLFLAG_READWRITE, CTLTYPE_INT, "sleep",
	    SYSCTL_DESCR("Sleep for this number of seconds, or less"),
	    espsleep_sysctl, 0, (void *)sc, 0, CTL_MACHDEP, CTL_CREATE, CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&sc->sc_sysctllog, 0, NULL, NULL,
		    CTLFLAG_READONLY, CTLTYPE_STRING, "wakeup",
		    SYSCTL_DESCR("The end of the last sleep: timer or pin"),
		    NULL, 0, sc->sc_wakeup, sizeof(sc->sc_wakeup),
		    CTL_MACHDEP, CTL_CREATE, CTL_EOL);
	if (error != 0)
		aprint_error_dev(sc->sc_dev, "sysctl failed: %d\n", error);
}

static void
espsleep_configure(struct espsleep_softc *sc)
{
	syscon_lock(sc->sc_pmu);
	for (size_t i = 0; i < __arraycount(espsleep_pmu_regs); i++)
		syscon_write_4(sc->sc_pmu, espsleep_pmu_regs[i].reg,
		    espsleep_pmu_regs[i].value);
	syscon_unlock(sc->sc_pmu);
	/* The unit must not use the crystal, which stops. */
	delay(100);
	bus_space_write_4(sc->sc_bst, sc->sc_clock, LPCLK_ROOT,
	    bus_space_read_4(sc->sc_bst, sc->sc_clock, LPCLK_ROOT) &
	    ~LPCLK_ROOT_FAST_SEL);
	delay(100);
}

static void
espsleep_get_pins(struct espsleep_softc *sc, int phandle)
{
	const uint32_t *cells;
	int bytes;

	/* A controller, a pin and flags.  Each pin has another owner. */
	cells = fdtbus_get_prop(phandle, "wakeup-gpios", &bytes);
	if (cells == NULL)
		return;
	sc->sc_npins = MIN(bytes / 12, ESPSLEEP_NPINS);
	for (u_int i = 0; i < sc->sc_npins; i++)
		sc->sc_pins[i] = be32toh(cells[3 * i + 1]);
}

static int
espsleep_match(device_t parent, cfdata_t cf, void *aux)
{
	const struct fdt_attach_args * const faa = aux;

	return of_compatible_match(faa->faa_phandle, compat_data);
}

static void
espsleep_attach(device_t parent, device_t self, void *aux)
{
	struct espsleep_softc * const sc = device_private(self);
	const struct fdt_attach_args * const faa = aux;
	bus_space_handle_t * const handles[] = {
		&sc->sc_timer, &sc->sc_wdt, &sc->sc_clock, &sc->sc_anabus
	};

	sc->sc_dev = self;
	sc->sc_bst = faa->faa_bst;
	for (u_int i = 0; i < __arraycount(handles); i++) {
		bus_addr_t addr;
		bus_size_t size;

		if (fdtbus_get_reg(faa->faa_phandle, i, &addr, &size) != 0 ||
		    bus_space_map(sc->sc_bst, addr, size, 0, handles[i]) != 0) {
			aprint_error(": couldn't map registers\n");
			return;
		}
	}
	sc->sc_pmu = fdtbus_syscon_acquire(faa->faa_phandle, "espressif,pmu");
	if (sc->sc_pmu == NULL) {
		aprint_error(": couldn't get the power management unit\n");
		return;
	}
	espsleep_get_pins(sc, faa->faa_phandle);
	espsleep_configure(sc);

	sc->sc_slow_hz = ESPSLEEP_SLOW_HZ;
	binuptime(&sc->sc_up0);
	sc->sc_slow0 = espsleep_slow_count(sc);

	aprint_naive("\n");
	aprint_normal(": light sleep, %u wakeup pins\n", sc->sc_npins);

	espsleep_sysctl_init(sc);
}

CFATTACH_DECL_NEW(espsleep, sizeof(struct espsleep_softc),
    espsleep_match, espsleep_attach, NULL, NULL);
