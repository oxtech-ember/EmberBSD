/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * Hardware adapter of the Intel NPU 3720: power, reset, firmware start,
 * interrupt causes and doorbells.  Only this file and ivpu_mmu.c access
 * registers.  The sequences follow the public description in the Linux ivpu
 * driver.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/kernel.h>
#include <sys/proc.h>
#include <sys/systm.h>

#include "ivpuvar.h"
#include "ivpureg.h"

/* Timeouts, microseconds. */
#define IVPU_US_WP		(1500 * 1000)
#define IVPU_US_RESET		(150 * 1000)
#define IVPU_US_D0I3		(150 * 1000)
#define IVPU_US_ISLAND		(5 * 1000)
#define IVPU_US_NOC		100
#define IVPU_US_BAR		100

void
ivpu_wrv8(struct ivpu_softc *sc, bus_size_t reg, uint64_t val)
{

	bus_space_write_8(sc->sc_vt, sc->sc_vh, reg, val);
}

/*
 * Poll a register until (value & mask) == want.  The caller can sleep: spin
 * for the first millisecond, then yield the processor.
 */
int
ivpu_hw_wait(struct ivpu_softc *sc, bool buttress, bus_size_t reg,
    uint32_t mask, uint32_t want, unsigned timeout_us)
{
	bus_space_tag_t t = buttress ? sc->sc_bt : sc->sc_vt;
	bus_space_handle_t h = buttress ? sc->sc_bh : sc->sc_vh;
	unsigned us;

	for (us = 0; us < MIN(timeout_us, 1000); us++) {
		if ((bus_space_read_4(t, h, reg) & mask) == want)
			return 0;
		delay(1);
	}
	for (; us < timeout_us; us += 1000000 / hz) {
		kpause("ivpureg", false, 1, NULL);
		if ((bus_space_read_4(t, h, reg) & mask) == want)
			return 0;
	}
	return (bus_space_read_4(t, h, reg) & mask) == want ? 0 : ETIMEDOUT;
}

static void
ivpu_v_set(struct ivpu_softc *sc, bus_size_t reg, uint32_t bits)
{

	IVPU_WRV(sc, reg, IVPU_RDV(sc, reg) | bits);
}

static void
ivpu_v_clr(struct ivpu_softc *sc, bus_size_t reg, uint32_t bits)
{

	IVPU_WRV(sc, reg, IVPU_RDV(sc, reg) & ~bits);
}

uint64_t
ivpu_hw_clock_hz(struct ivpu_softc *sc)
{

	/* The DPU clock is two thirds of the PLL clock. */
	return sc->sc_max_ratio * IVPU_PLL_REF_HZ * 2 / 3;
}

/* Read the clock limits.  This only reads buttress registers. */
int
ivpu_hw_probe(struct ivpu_softc *sc)
{
	uint32_t fmin, fmax;

	fmin = IVPU_RDB(sc, BTRS_FMIN_FUSE);
	fmax = IVPU_RDB(sc, BTRS_FMAX_FUSE);
	if (fmin == 0xffffffff || fmax == 0xffffffff) {
		IVPU_ERR(sc, "buttress does not answer");
		return EIO;
	}

	sc->sc_min_ratio = __SHIFTOUT(fmin, BTRS_FMIN_MIN);
	sc->sc_pn_ratio = __SHIFTOUT(fmin, BTRS_FMIN_PN);
	sc->sc_max_ratio = __SHIFTOUT(fmax, BTRS_FMAX_MAX);
	if (sc->sc_max_ratio == 0 || sc->sc_min_ratio > sc->sc_max_ratio) {
		IVPU_ERR(sc, "bad clock fuses %#x %#x", fmin, fmax);
		return EIO;
	}
	sc->sc_pn_ratio = uimin(uimax(sc->sc_pn_ratio, sc->sc_min_ratio),
	    sc->sc_max_ratio);

	aprint_normal_dev(sc->sc_dev,
	    "PLL ratio min %u nominal %u max %u, status %#x d0i3 %#x\n",
	    sc->sc_min_ratio, sc->sc_pn_ratio, sc->sc_max_ratio,
	    IVPU_RDB(sc, BTRS_STATUS), IVPU_RDB(sc, BTRS_D0I3));
	return 0;
}

/* Request a clock work point.  "enable" false requests ratio zero. */
static int
ivpu_hw_workpoint(struct ivpu_softc *sc, bool enable)
{
	uint32_t target = enable ? sc->sc_pn_ratio : 0;
	uint32_t config = enable ? IVPU_WP_CONFIG : 0;
	int error;

	error = ivpu_hw_wait(sc, true, BTRS_WP_CMD, BTRS_WP_CMD_SEND, 0,
	    IVPU_US_WP);
	if (error)
		return error;

	IVPU_WRB(sc, BTRS_WP_PAYLOAD0,
	    sc->sc_min_ratio | (sc->sc_max_ratio << 16));
	IVPU_WRB(sc, BTRS_WP_PAYLOAD1,
	    target | (BTRS_WP_EPP_DEFAULT << 16));
	IVPU_WRB(sc, BTRS_WP_PAYLOAD2,
	    (IVPU_RDB(sc, BTRS_WP_PAYLOAD2) & ~0xffffU) | config);
	IVPU_WRB(sc, BTRS_WP_CMD,
	    IVPU_RDB(sc, BTRS_WP_CMD) | BTRS_WP_CMD_SEND);

	error = ivpu_hw_wait(sc, true, BTRS_WP_CMD, BTRS_WP_CMD_SEND, 0,
	    IVPU_US_WP);
	if (error)
		return error;
	error = ivpu_hw_wait(sc, true, BTRS_PLL_STATUS, BTRS_PLL_LOCK,
	    enable ? BTRS_PLL_LOCK : 0, IVPU_US_WP);
	if (error)
		return error;
	return ivpu_hw_wait(sc, true, BTRS_STATUS, BTRS_STATUS_READY,
	    enable ? BTRS_STATUS_READY : 0, IVPU_US_WP);
}

static int
ivpu_hw_d0i3(struct ivpu_softc *sc, bool enable)
{
	uint32_t val;
	int error;

	error = ivpu_hw_wait(sc, true, BTRS_D0I3, BTRS_D0I3_BUSY, 0,
	    IVPU_US_D0I3);
	if (error)
		return error;
	val = IVPU_RDB(sc, BTRS_D0I3);
	val = enable ? val | BTRS_D0I3_I3 : val & ~BTRS_D0I3_I3;
	IVPU_WRB(sc, BTRS_D0I3, val);
	error = ivpu_hw_wait(sc, true, BTRS_D0I3, BTRS_D0I3_BUSY, 0,
	    IVPU_US_D0I3);
	if (error == 0 && enable)
		delay(5);
	return error;
}

/* The host subsystem: reset release, power island, clock and bus ports. */
static int
ivpu_hw_host_ss(struct ivpu_softc *sc)
{
	const char *step;
	int error;

	step = "IP bar";
	error = ivpu_hw_wait(sc, false, V_HSS_RST_CLR, V_HSS_AON, 0,
	    IVPU_US_BAR);
	if (error)
		goto fail;
	IVPU_WRV(sc, V_HSS_RST_CLR, V_HSS_UNITS);

	step = "NOC idle";
	error = EIO;
	if ((IVPU_RDV(sc, V_HSS_NOC_QREQN) & V_NOC_SOCMMIO) != 0 ||
	    (IVPU_RDV(sc, V_HSS_NOC_QACCEPTN) & V_NOC_SOCMMIO) != 0 ||
	    (IVPU_RDV(sc, V_HSS_NOC_QDENY) & V_NOC_SOCMMIO) != 0)
		goto fail;

	ivpu_v_clr(sc, V_AON_IDLE_GEN, V_AON_IDLE_GEN_EN);

	/* Power the management CPU island. */
	step = "power island";
	ivpu_v_set(sc, V_AON_TRICKLE_EN0, V_AON_MSS_CPU);
	delay(1);
	ivpu_v_set(sc, V_AON_ISLAND_EN0, V_AON_MSS_CPU);
	error = ivpu_hw_wait(sc, false, V_AON_ISLAND_STATUS0, V_AON_MSS_CPU,
	    V_AON_MSS_CPU, IVPU_US_ISLAND);
	if (error)
		goto fail;
	step = "TOP NOC idle";
	error = EIO;
	if ((IVPU_RDV(sc, V_TOP_NOC_QREQN) & V_TOP_NOC_BOTH) != 0)
		goto fail;
	ivpu_v_set(sc, V_HSS_CLK_SET, V_HSS_UNITS);
	ivpu_v_clr(sc, V_AON_ISO_EN0, V_AON_MSS_CPU);
	ivpu_v_set(sc, V_HSS_RST_SET, V_HSS_UNITS);
	ivpu_v_set(sc, V_AON_DPU_ACTIVE, V_AON_DPU_ACTIVE_EN);

	step = "AXI port";
	ivpu_v_set(sc, V_HSS_NOC_QREQN, V_NOC_SOCMMIO);
	error = ivpu_hw_wait(sc, false, V_HSS_NOC_QACCEPTN, V_NOC_SOCMMIO,
	    V_NOC_SOCMMIO, IVPU_US_NOC);
	if (error)
		goto fail;
	error = EIO;
	if ((IVPU_RDV(sc, V_HSS_NOC_QDENY) & V_NOC_SOCMMIO) != 0)
		goto fail;

	step = "TOP NOC port";
	ivpu_v_set(sc, V_TOP_NOC_QREQN, V_TOP_NOC_BOTH);
	error = ivpu_hw_wait(sc, false, V_TOP_NOC_QACCEPTN, V_TOP_NOC_BOTH,
	    V_TOP_NOC_BOTH, IVPU_US_NOC);
	if (error)
		goto fail;
	error = EIO;
	if ((IVPU_RDV(sc, V_TOP_NOC_QDENY) & V_TOP_NOC_BOTH) != 0)
		goto fail;
	return 0;

fail:
	IVPU_ERR(sc, "power up failed at %s: %d", step, error);
	return error;
}

int
ivpu_hw_power_up(struct ivpu_softc *sc)
{
	int error;

	/* A work point request can fail at power down.  Clear it first. */
	if (ivpu_hw_workpoint(sc, false) != 0)
		aprint_error_dev(sc->sc_dev, "cannot clear work point\n");
	if (ivpu_hw_d0i3(sc, false) != 0)
		aprint_error_dev(sc->sc_dev, "cannot leave D0i3\n");
	error = ivpu_hw_workpoint(sc, true);
	if (error) {
		IVPU_ERR(sc, "work point request failed: %d, status %#x",
		    error, IVPU_RDB(sc, BTRS_STATUS));
		return error;
	}
	return ivpu_hw_host_ss(sc);
}

/*
 * Reset the NPU and remove its clock.  A failure means that the device can
 * still access memory: the caller must keep all buffers.
 */
int
ivpu_hw_power_down(struct ivpu_softc *sc)
{
	int error;

	error = ivpu_hw_wait(sc, true, BTRS_IP_RESET, BTRS_IP_RESET_TRIGGER,
	    0, IVPU_US_RESET);
	if (error == 0) {
		IVPU_WRB(sc, BTRS_IP_RESET,
		    IVPU_RDB(sc, BTRS_IP_RESET) | BTRS_IP_RESET_TRIGGER);
		error = ivpu_hw_wait(sc, true, BTRS_IP_RESET,
		    BTRS_IP_RESET_TRIGGER, 0, IVPU_US_RESET);
	}
	if (error) {
		IVPU_ERR(sc, "device reset failed");
		return error;
	}
	if (ivpu_hw_workpoint(sc, false) != 0)
		aprint_error_dev(sc->sc_dev, "cannot clear work point\n");
	if (ivpu_hw_d0i3(sc, true) != 0)
		aprint_error_dev(sc->sc_dev, "cannot enter D0i3\n");
	return 0;
}

/* Start the firmware processor at the image entry point. */
void
ivpu_hw_boot_fw(struct ivpu_softc *sc, uint64_t entry)
{
	uint32_t val;

	/*
	 * Keep every NPU access coherent: all memory that the driver shares
	 * with the device is ordinary write-back memory.
	 */
	val = IVPU_RDV(sc, V_TCU_PTW_OVERRIDES);
	val |= V_TCU_NOSNOOP_EN;
	val &= ~(V_TCU_AW_NOSNOOP | V_TCU_AR_NOSNOOP);
	IVPU_WRV(sc, V_TCU_PTW_OVERRIDES, val);

	ivpu_v_set(sc, V_TBU_MMUSSIDV, V_TBU_MMUSSIDV_ALL);

	val = IVPU_RDV(sc, V_CPU_LEON_RT_VEC);
	val |= V_CPU_LEON_RSTRUN0;
	val &= ~V_CPU_LEON_RSTVEC;
	IVPU_WRV(sc, V_CPU_LEON_RT_VEC, val);
	IVPU_WRV(sc, V_CPU_LEON_RT_VEC, val | V_CPU_LEON_RESUME0);
	IVPU_WRV(sc, V_CPU_LEON_RT_VEC, val & ~V_CPU_LEON_RESUME0);

	val = entry >> 9;
	IVPU_WRV(sc, V_LOADING_ADDRESS_LO, val);
	IVPU_WRV(sc, V_LOADING_ADDRESS_LO, val | V_LOADING_DONE);
}

void
ivpu_hw_irq_enable(struct ivpu_softc *sc)
{

	IVPU_WRV(sc, V_FW_SOC_IRQ_EN, V_FW_SOC_IRQ_ALL);
	ivpu_wrv8(sc, V_ICB_ENABLE0,
	    ((uint64_t)V_ICB1_MASK << 32) | V_ICB0_MASK);
	IVPU_WRB(sc, BTRS_LOCAL_INT_MASK,
	    (uint32_t)~(BTRS_INT_ATS_ERR | BTRS_INT_UFI_ERR));
	IVPU_WRB(sc, BTRS_GLOBAL_INT_MASK, 0);
}

void
ivpu_hw_irq_disable(struct ivpu_softc *sc)
{

	IVPU_WRB(sc, BTRS_GLOBAL_INT_MASK, 1);
	IVPU_WRB(sc, BTRS_LOCAL_INT_MASK, 0xffffffff);
	ivpu_wrv8(sc, V_ICB_ENABLE0, 0);
	IVPU_WRV(sc, V_FW_SOC_IRQ_EN, 0);
}

static void
ivpu_hw_wdt_disable(struct ivpu_softc *sc)
{

	IVPU_WRV(sc, V_CPU_TIM_SAFE, V_CPU_TIM_SAFE_KEY);
	IVPU_WRV(sc, V_CPU_WATCHDOG, 0xffffffff);
	IVPU_WRV(sc, V_CPU_TIM_SAFE, V_CPU_TIM_SAFE_KEY);
	IVPU_WRV(sc, V_CPU_WDOG_EN, 0);
	ivpu_v_clr(sc, V_CPU_TIM_GEN_CONFIG, V_CPU_WDOG_INT_CLR);
}

static uint32_t
ivpu_hw_irq_buttress(struct ivpu_softc *sc)
{
	uint32_t status, events = 0;

	status = IVPU_RDB(sc, BTRS_INT_STAT);
	if (status == 0xffffffff || (status &= BTRS_INT_ALL) == 0)
		return 0;

	if (status & BTRS_INT_ATS_ERR) {
		aprint_error_dev(sc->sc_dev, "ATS error %#x\n",
		    IVPU_RDB(sc, BTRS_ATS_ERR_LOG));
		IVPU_WRB(sc, BTRS_ATS_ERR_CLEAR, 1);
		events |= IVPU_EV_FATAL;
	}
	if (status & BTRS_INT_UFI_ERR) {
		aprint_error_dev(sc->sc_dev, "UFI error %#x\n",
		    IVPU_RDB(sc, BTRS_UFI_ERR_LOG));
		IVPU_WRB(sc, BTRS_UFI_ERR_CLEAR, 1);
		events |= IVPU_EV_FATAL;
	}
	/*
	 * Some steppings clear the status with a write of zero, others with
	 * a write of one to each set bit.
	 */
	IVPU_WRB(sc, BTRS_INT_STAT, status);
	if ((IVPU_RDB(sc, BTRS_INT_STAT) & status) != 0)
		IVPU_WRB(sc, BTRS_INT_STAT, 0);
	return events | IVPU_EV_HANDLED;
}

/*
 * Acknowledge the pending interrupt causes and translate them to events.
 * The IPC FIFO and the MMU event queue stay for their owners to drain.
 */
uint32_t
ivpu_hw_irq(struct ivpu_softc *sc)
{
	uint32_t status, events;

	IVPU_WRB(sc, BTRS_GLOBAL_INT_MASK, 1);

	events = ivpu_hw_irq_buttress(sc);

	status = IVPU_RDV(sc, V_ICB_STATUS0);
	if (status != 0xffffffff)
		status &= V_ICB0_MASK;
	else
		status = 0;
	if (status != 0) {
		IVPU_WRV(sc, V_ICB_CLEAR0, status);
		events |= IVPU_EV_HANDLED;
	}
	if (status & V_ICB_HOST_IPC)
		events |= IVPU_EV_IPC;
	if (status & V_ICB_MMU_EVTQ)
		events |= IVPU_EV_MMU_FAULT;
	if (status & V_ICB_MMU_GERROR)
		events |= IVPU_EV_MMU_ERROR;
	if (status & V_ICB_WDT_MSS) {
		ivpu_hw_wdt_disable(sc);
		events |= IVPU_EV_WATCHDOG;
	}
	if (status & V_ICB_WDT_NCE)
		events |= IVPU_EV_WATCHDOG;
	if (status & V_ICB_NOC_FIREWALL)
		events |= IVPU_EV_FATAL;

	IVPU_WRB(sc, BTRS_GLOBAL_INT_MASK, 0);
	return events;
}

bool
ivpu_hw_ipc_rx_pending(struct ivpu_softc *sc)
{
	uint32_t stat = IVPU_RDV(sc, V_IPC_RX_STAT);

	return stat != 0xffffffff && __SHIFTOUT(stat, V_IPC_RX_FILL) != 0;
}

uint32_t
ivpu_hw_ipc_rx_pop(struct ivpu_softc *sc)
{

	return IVPU_RDV(sc, V_IPC_RX_ADDR);
}

void
ivpu_hw_ipc_tx(struct ivpu_softc *sc, uint32_t vaddr)
{

	membar_sync();
	IVPU_WRV(sc, V_CPU_IPC_TX, vaddr);
}

void
ivpu_hw_doorbell(struct ivpu_softc *sc, unsigned db)
{

	KASSERT(db >= IVPU_DB_MIN && db <= IVPU_DB_MAX);
	membar_sync();
	IVPU_WRV(sc, V_DOORBELL(db), V_DOORBELL_SET);
}
