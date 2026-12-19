/*	$NetBSD: tco.c,v 1.10 2023/04/12 06:39:15 riastradh Exp $	*/

/*-
 * Copyright (c) 2015 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Minoura Makoto and Matthew R. Green.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * Intel I/O Controller Hub (ICHn) watchdog timer
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD: tco.c,v 1.10 2023/04/12 06:39:15 riastradh Exp $");

#include <sys/types.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/inttypes.h>
#include <sys/device.h>
#include <sys/timetc.h>
#include <sys/module.h>

#include <dev/pci/pcivar.h>
#include <dev/pci/pcireg.h>
#include <dev/ic/i82801lpcreg.h>

#include <dev/sysmon/sysmonvar.h>

#include <x86/bootinfo.h>

#include <arch/x86/pci/tco.h>

#include "pcibvar.h"

struct tco_softc {
	device_t		sc_dev;
	struct sysmon_wdog	sc_smw;
	bus_space_tag_t		sc_pmt;
	bus_space_handle_t	sc_pmh;
	bus_space_tag_t		sc_rcbat;
	bus_space_handle_t	sc_rcbah;
	struct pcib_softc *	sc_pcib;
	pci_chipset_tag_t	sc_pc;
	bus_space_tag_t		sc_tcot;
	bus_space_handle_t	sc_tcoh;
	int			(*sc_set_noreboot)(device_t, bool);
	int			sc_armed;
	unsigned int		sc_min_t;
	unsigned int		sc_max_t;
	int			sc_version;
	bool			sc_attached;
	bool			sc_handoff;
	bus_space_tag_t		sc_acpit;
	bus_space_handle_t	sc_acpih;
	bool			sc_has_acpi_ctl;
};

static int tco_match(device_t, cfdata_t, void *);
static void tco_attach(device_t, device_t, void *);
static int tco_detach(device_t, int);

static bool tco_suspend(device_t, const pmf_qual_t *);

static int tcotimer_setmode(struct sysmon_wdog *);
static int tcotimer_tickle(struct sysmon_wdog *);
static void tcotimer_stop(struct tco_softc *);
static void tcotimer_start(struct tco_softc *);
static void tcotimer_status_reset(struct tco_softc *);
static int  tcotimer_disable_noreboot(device_t);
static bool tcotimer_running(struct tco_softc *);
static bool tcotimer_counts(struct tco_softc *);
static bool tcotimer_ensure_counts(struct tco_softc *);
static bool tco_boot_trial(void);

CFATTACH_DECL3_NEW(tco, sizeof(struct tco_softc),
    tco_match, tco_attach, tco_detach, NULL, NULL, NULL, 0);

/*
 * Autoconf callbacks.
 */
static int
tco_match(device_t parent, cfdata_t match, void *aux)
{
	struct tco_attach_args *ta = aux;

	switch (ta->ta_version) {
	case TCO_VERSION_SMBUS:
	case TCO_VERSION_CNL:
		break;
	case TCO_VERSION_RCBA:
	case TCO_VERSION_PCIB:
		if (ta->ta_pmt == 0)
			return 0;
		break;
	default:
		return 0;
	}

	return 1;
}

static void
tco_attach(device_t parent, device_t self, void *aux)
{
	struct tco_softc *sc = device_private(self);
	struct tco_attach_args *ta = aux;
	uint32_t ioreg;
	unsigned int count, ticks;
	bool trial;
	int error;

	sc->sc_dev = self;

	/* Retrieve bus info shared with parent/siblings */
	sc->sc_version = ta->ta_version;
	sc->sc_pmt = ta->ta_pmt;
	sc->sc_pmh = ta->ta_pmh;
	sc->sc_rcbat = ta->ta_rcbat;
	sc->sc_rcbah = ta->ta_rcbah;
	sc->sc_pcib = ta->ta_pcib;
	sc->sc_acpit = ta->ta_acpit;
	sc->sc_acpih = ta->ta_acpih;
	sc->sc_has_acpi_ctl = ta->ta_has_acpi_ctl;

	aprint_normal(": TCO (watchdog) timer configured.\n");
	aprint_naive("\n");

	switch (sc->sc_version) {
	case TCO_VERSION_SMBUS:
	case TCO_VERSION_CNL:
		sc->sc_tcot = ta->ta_tcot;
		sc->sc_tcoh = ta->ta_tcoh;
		sc->sc_set_noreboot = ta->ta_set_noreboot;
		break;
	case TCO_VERSION_RCBA:
	case TCO_VERSION_PCIB:
		sc->sc_tcot = sc->sc_pmt;
		if (bus_space_subregion(sc->sc_pmt, sc->sc_pmh, PMC_TCO_BASE,
			TCO_REGSIZE, &sc->sc_tcoh)) {
			aprint_error_dev(self, "failed to map TCO\n");
			return;
		}
		break;
	}

	/*
	 * The EFI loader arms the timer for a trial boot.  Leave it to run:
	 * it restarts the machine if this system is not confirmed.
	 */
	trial = tco_boot_trial();

	/* Explicitly stop the TCO timer. */
	if (!trial)
		tcotimer_stop(sc);

	if (sc->sc_version == TCO_VERSION_CNL) {
		/* This version has no handle on the PMC and its SMI_EN. */
		(void)tcotimer_disable_noreboot(self);
	} else {
		/*
		 * Enable TCO timeout SMI only if the hardware reset does not
		 * work. We don't know what the SMBIOS does.
		 */
		ioreg = bus_space_read_4(sc->sc_pmt, sc->sc_pmh, PMC_SMI_EN);
		aprint_debug_dev(self, "SMI_EN=0x%08x\n", ioreg);
		ioreg &= ~PMC_SMI_EN_TCO_EN;

		/*
		 * Clear the No Reboot (NR) bit. If this fails, enabling the
		 * TCO_EN bit in the SMI_EN register is the last chance.
		 */
		if (tcotimer_disable_noreboot(self)) {
			ioreg |= PMC_SMI_EN_TCO_EN;
		}
		if ((ioreg & PMC_SMI_EN_GBL_SMI_EN) != 0) {
			aprint_debug_dev(self, "SMI_EN:=0x%08x\n", ioreg);
			bus_space_write_4(sc->sc_pmt, sc->sc_pmh, PMC_SMI_EN,
			    ioreg);
			aprint_debug_dev(self, "SMI_EN=0x%08x\n",
			    bus_space_read_4(sc->sc_pmt, sc->sc_pmh,
			    PMC_SMI_EN));
		}
	}

	/* This status stays set over the reset that the timer causes. */
	if (bus_space_read_2(sc->sc_tcot, sc->sc_tcoh, TCO2_STS) &
	    TCO2_STS_SECONDS_TO_STS)
		aprint_normal_dev(self, "this timer caused the last reset\n");

	/* Reset the watchdog status registers. */
	tcotimer_status_reset(sc);

	/*
	 * Register the driver with the sysmon watchdog framework.
	 */
	sc->sc_smw.smw_name = device_xname(self);
	sc->sc_smw.smw_cookie = sc;
	sc->sc_smw.smw_setmode = tcotimer_setmode;
	sc->sc_smw.smw_tickle = tcotimer_tickle;

	/*
	 * ICH6 or newer are limited to 2ticks min and 613ticks max.
	 *                              1sec           367secs
	 *
	 * ICH5 or older are limited to 4ticks min and 39ticks max.
	 *                              2secs          23secs
	 */
	switch (sc->sc_version) {
	case TCO_VERSION_SMBUS:
	case TCO_VERSION_RCBA:
	case TCO_VERSION_CNL:
		sc->sc_max_t = TCOTIMER2_MAX_TICK;
		sc->sc_min_t = TCOTIMER2_MIN_TICK;
		break;
	case TCO_VERSION_PCIB:
		sc->sc_max_t = TCOTIMER_MAX_TICK;
		sc->sc_min_t = TCOTIMER_MIN_TICK;
		break;
	}
	sc->sc_smw.smw_period = tcotimer_tick_to_second(sc->sc_max_t);

	aprint_verbose_dev(self, "Min/Max interval %u/%u seconds\n",
		tcotimer_tick_to_second(sc->sc_min_t),
		tcotimer_tick_to_second(sc->sc_max_t));

	if (trial) {
		ticks = bus_space_read_2(sc->sc_tcot, sc->sc_tcoh, TCO_TMR2) &
		    TCO_TMR2_MASK;
		count = bus_space_read_2(sc->sc_tcot, sc->sc_tcoh, TCO_RLD) &
		    TCO_TMR2_MASK;
		if (!tcotimer_running(sc) || count == 0 || count > ticks) {
			aprint_error_dev(self,
			    "invalid trial watchdog state\n");
			return;
		}
		sc->sc_smw.smw_period = tcotimer_tick_to_second(ticks);
	}

	if (sysmon_wdog_register(&sc->sc_smw))
		aprint_error_dev(self, "unable to register TCO timer"
		       "as a sysmon watchdog device.\n");

	if (!pmf_device_register(self, tco_suspend, NULL))
		aprint_error_dev(self, "unable to register with pmf\n");

	sc->sc_attached = true;

	if (trial) {
		sc->sc_handoff = true;
		error = sysmon_wdog_boot_handoff(&sc->sc_smw);
		sc->sc_handoff = false;
		if (error != 0) {
			/* The timer keeps running and ends this trial. */
			aprint_error_dev(self,
			    "could not adopt trial watchdog: %d\n", error);
		} else {
			aprint_normal_dev(self,
			    "adopted %u-second trial watchdog\n",
			    sc->sc_smw.smw_period);
		}
	}
}

static int
tco_detach(device_t self, int flags)
{
	struct tco_softc *sc = device_private(self);
	int rc;

	if (!sc->sc_attached)
		return 0;

	/* A detach must not stop a timer that protects the system. */
	if ((flags & DETACH_FORCE) == 0 && tcotimer_running(sc))
		return EBUSY;

	if ((rc = sysmon_wdog_unregister(&sc->sc_smw)) != 0) {
		if (rc == ERESTART)
			rc = EINTR;
		return rc;
	}

	/* Explicitly stop the TCO timer. */
	tcotimer_stop(sc);

	/* XXX Set No Reboot? */

	pmf_device_deregister(self);

	return 0;
}

static bool
tco_suspend(device_t self, const pmf_qual_t *quals)
{
	struct tco_softc *sc = device_private(self);

	/* Allow suspend only if watchdog is not armed */

	return ((sc->sc_smw.smw_mode & WDOG_MODE_MASK) == WDOG_MODE_DISARMED);
}

/*
 * Sysmon watchdog callbacks.
 */
static int
tcotimer_setmode(struct sysmon_wdog *smw)
{
	struct tco_softc *sc = smw->smw_cookie;
	unsigned int period;
	uint16_t ich6period = 0;
	uint8_t ich5period = 0;

	/* The boot handoff must not stop the timer that the loader armed. */
	if (sc->sc_handoff)
		return tcotimer_running(sc) && tcotimer_ensure_counts(sc) ?
		    0 : EIO;

	if ((smw->smw_mode & WDOG_MODE_MASK) == WDOG_MODE_DISARMED) {
		/* Stop the TCO timer. */
		tcotimer_stop(sc);
	} else {
		period = tcotimer_second_to_tick(smw->smw_period);
		if (period < sc->sc_min_t || period > sc->sc_max_t)
			return EINVAL;

		/* Stop the TCO timer, */
		tcotimer_stop(sc);

		/* set the timeout, */
		switch (sc->sc_version) {
		case TCO_VERSION_SMBUS:
		case TCO_VERSION_RCBA:
		case TCO_VERSION_CNL:
			/* ICH6 or newer */
			ich6period = bus_space_read_2(sc->sc_tcot, sc->sc_tcoh,
			    TCO_TMR2);
			ich6period &= 0xfc00;
			bus_space_write_2(sc->sc_tcot, sc->sc_tcoh,
			    TCO_TMR2, ich6period | period);
			break;
		case TCO_VERSION_PCIB:
			/* ICH5 or older */
			ich5period = bus_space_read_1(sc->sc_tcot, sc->sc_tcoh,
			    TCO_TMR);
			ich5period &= 0xc0;
			bus_space_write_1(sc->sc_tcot, sc->sc_tcoh,
			    TCO_TMR, ich5period | period);
			break;
		}

		/* and start/reload the timer. */
		tcotimer_start(sc);
		tcotimer_tickle(smw);

		/* Do not report a protection that the hardware lacks. */
		if (!tcotimer_ensure_counts(sc)) {
			tcotimer_stop(sc);
			device_printf(sc->sc_dev, "the counter does not run; "
			    "the timer cannot reset the system\n");
			return EIO;
		}
		tcotimer_tickle(smw);
	}

	return 0;
}

static int
tcotimer_tickle(struct sysmon_wdog *smw)
{
	struct tco_softc *sc = smw->smw_cookie;

	/* any value is allowed */
	switch (sc->sc_version) {
	case TCO_VERSION_SMBUS:
	case TCO_VERSION_RCBA:
	case TCO_VERSION_CNL:
		bus_space_write_2(sc->sc_tcot, sc->sc_tcoh, TCO_RLD, 1);
		break;
	case TCO_VERSION_PCIB:
		bus_space_write_1(sc->sc_tcot, sc->sc_tcoh, TCO_RLD, 1);
		break;
	}

	return 0;
}

static void
tcotimer_stop(struct tco_softc *sc)
{
	uint16_t ioreg;

	ioreg = bus_space_read_2(sc->sc_tcot, sc->sc_tcoh, TCO1_CNT);
	ioreg |= TCO1_CNT_TCO_TMR_HLT;
	bus_space_write_2(sc->sc_tcot, sc->sc_tcoh, TCO1_CNT, ioreg);
}

static void
tcotimer_start(struct tco_softc *sc)
{
	uint16_t ioreg;

	ioreg = bus_space_read_2(sc->sc_tcot, sc->sc_tcoh, TCO1_CNT);
	ioreg &= ~TCO1_CNT_TCO_TMR_HLT;
	bus_space_write_2(sc->sc_tcot, sc->sc_tcoh, TCO1_CNT, ioreg);
}

static void
tcotimer_status_reset(struct tco_softc *sc)
{
	bus_space_write_2(sc->sc_tcot, sc->sc_tcoh, TCO1_STS,
	    TCO1_STS_TIMEOUT);
	bus_space_write_2(sc->sc_tcot, sc->sc_tcoh, TCO2_STS,
	    TCO2_STS_BOOT_STS);
	bus_space_write_2(sc->sc_tcot, sc->sc_tcoh, TCO2_STS,
	    TCO2_STS_SECONDS_TO_STS);
}

/*
 * Clear the No Reboot (NR) bit, this enables reboots when the timer
 * reaches the timeout for the second time.
 */
static int
tcotimer_disable_noreboot(device_t self)
{
	struct tco_softc *sc = device_private(self);
	int error = EINVAL;

	switch (sc->sc_version) {
	case TCO_VERSION_SMBUS:
		error = (*sc->sc_set_noreboot)(self, false);
		if (error)
			goto error;
		break;
	case TCO_VERSION_RCBA: {
		uint32_t status;

		status = bus_space_read_4(sc->sc_rcbat, sc->sc_rcbah,
		    LPCIB_GCS_OFFSET);
		status &= ~LPCIB_GCS_NO_REBOOT;
		bus_space_write_4(sc->sc_rcbat, sc->sc_rcbah,
		    LPCIB_GCS_OFFSET, status);
		status = bus_space_read_4(sc->sc_rcbat, sc->sc_rcbah,
		    LPCIB_GCS_OFFSET);
		if (status & LPCIB_GCS_NO_REBOOT)
			goto error;
		break;
	}
	case TCO_VERSION_PCIB: {
		pcireg_t pcireg;

		pcireg = pci_conf_read(sc->sc_pcib->sc_pc, sc->sc_pcib->sc_tag,
		    LPCIB_PCI_GEN_STA);
		if (pcireg & LPCIB_PCI_GEN_STA_NO_REBOOT) {
			/* TCO timeout reset is disabled; try to enable it */
			pcireg &= ~LPCIB_PCI_GEN_STA_NO_REBOOT;
			pci_conf_write(sc->sc_pcib->sc_pc, sc->sc_pcib->sc_tag,
			    LPCIB_PCI_GEN_STA, pcireg);
			if (pcireg & LPCIB_PCI_GEN_STA_NO_REBOOT)
				goto error;
		}
		break;
	}
	case TCO_VERSION_CNL: {
		uint16_t cnt;

		cnt = bus_space_read_2(sc->sc_tcot, sc->sc_tcoh, TCO1_CNT);
		cnt &= ~(TCO1_CNT_NO_REBOOT | TCO1_CNT_NMI_NOW);
		bus_space_write_2(sc->sc_tcot, sc->sc_tcoh, TCO1_CNT, cnt);
		cnt = bus_space_read_2(sc->sc_tcot, sc->sc_tcoh, TCO1_CNT);
		if (cnt & TCO1_CNT_NO_REBOOT)
			goto error;
		break;
	}
	}

	return 0;
error:
	aprint_error_dev(self, "TCO timer reboot disabled by hardware; "
	    "hope SMBIOS properly handles it.\n");
	return error;
}

/* Is the timer counting toward a platform reset? */
static bool
tcotimer_running(struct tco_softc *sc)
{
	uint16_t cnt;

	cnt = bus_space_read_2(sc->sc_tcot, sc->sc_tcoh, TCO1_CNT);
	if (cnt & TCO1_CNT_TCO_TMR_HLT)
		return false;
	switch (sc->sc_version) {
	case TCO_VERSION_RCBA:
		return (bus_space_read_4(sc->sc_rcbat, sc->sc_rcbah,
		    LPCIB_GCS_OFFSET) & LPCIB_GCS_NO_REBOOT) == 0;
	case TCO_VERSION_CNL:
		return (cnt & TCO1_CNT_NO_REBOOT) == 0;
	default:
		/* The EFI loader arms no other version. */
		return false;
	}
}

static uint16_t
tcotimer_count(struct tco_softc *sc)
{

	if (sc->sc_version == TCO_VERSION_PCIB)
		return bus_space_read_1(sc->sc_tcot, sc->sc_tcoh, TCO_RLD) &
		    TCO_TMR_MASK;
	return bus_space_read_2(sc->sc_tcot, sc->sc_tcoh, TCO_RLD) &
	    TCO_TMR2_MASK;
}

/*
 * A started timer does not always count.  Some firmware stops its clock,
 * for example when it disables the ACPI PM timer.  Watch the counter for
 * two ticks of 0.6 s.  Accept only a step down by one, because a late
 * reload also changes the value.
 */
static bool
tcotimer_counts(struct tco_softc *sc)
{
	uint16_t count, last = tcotimer_count(sc);
	int i;

	for (i = 0; i < 1300; i++) {
		DELAY(1000);
		count = tcotimer_count(sc);
		if (count + 1 == last)
			return true;
		last = count;
	}
	return false;
}

/*
 * Firmware can disable the ACPI PM timer in the PMC of the chipset, and
 * the TCO counter stops with it.  If the counter stands for that reason,
 * enable the PM timer and watch the counter again.  Restore the setting if
 * that does not start the counter.
 */
static bool
tcotimer_ensure_counts(struct tco_softc *sc)
{
	uint8_t ctl, now;

	if (tcotimer_counts(sc))
		return true;
	if (!sc->sc_has_acpi_ctl) {
		device_printf(sc->sc_dev, "the counter stands and there is "
		    "no access to the PMC ACPI PM timer control\n");
		return false;
	}

	ctl = bus_space_read_1(sc->sc_acpit, sc->sc_acpih, 0);
	if (ctl == 0xff || (ctl & PWRM_ACPI_TIM_DIS) == 0) {
		device_printf(sc->sc_dev, "the counter stands and the PMC "
		    "ACPI PM timer is not disabled, control 0x%02x\n", ctl);
		return false;
	}
	bus_space_write_1(sc->sc_acpit, sc->sc_acpih, 0,
	    ctl & ~PWRM_ACPI_TIM_DIS);
	now = bus_space_read_1(sc->sc_acpit, sc->sc_acpih, 0);
	/* Load the counter again, now that it has a clock. */
	if (sc->sc_version == TCO_VERSION_CNL && !sc->sc_handoff)
		bus_space_write_2(sc->sc_tcot, sc->sc_tcoh, TCO_RLD, 1);
	if (tcotimer_counts(sc)) {
		device_printf(sc->sc_dev, "enabled the PMC ACPI PM timer, "
		    "which the firmware had disabled\n");
		return true;
	}
	device_printf(sc->sc_dev, "the PMC ACPI PM timer does not start "
	    "the counter; control 0x%02x, after the write 0x%02x, "
	    "TCO_RLD 0x%04x, TCO1_CNT 0x%04x; setting restored\n", ctl, now,
	    bus_space_read_2(sc->sc_tcot, sc->sc_tcoh, TCO_RLD),
	    bus_space_read_2(sc->sc_tcot, sc->sc_tcoh, TCO1_CNT));
	bus_space_write_1(sc->sc_acpit, sc->sc_acpih, 0, ctl);
	return false;
}

/* Did the EFI loader arm this timer for a trial boot? */
static bool
tco_boot_trial(void)
{
	const struct btinfo_ember_trial_wdog *bt;

	bt = lookup_bootinfo(BTINFO_EMBER_TRIAL_WDOG);
	return bt != NULL && bt->common.len == sizeof(*bt) &&
	    bt->version == 1 && bt->provider == BTINFO_EMBER_WDOG_TCO;
}

MODULE(MODULE_CLASS_DRIVER, tco, "sysmon_wdog");

#ifdef _MODULE
#include "ioconf.c"
#endif

static int
tco_modcmd(modcmd_t cmd, void *arg)
{
	int ret = 0;

	switch (cmd) {
	case MODULE_CMD_INIT:
#ifdef _MODULE
		ret = config_init_component(cfdriver_ioconf_tco,
		    cfattach_ioconf_tco,
		    cfdata_ioconf_tco);
#endif
		break;
	case MODULE_CMD_FINI:
#ifdef _MODULE
		ret = config_fini_component(cfdriver_ioconf_tco,
		    cfattach_ioconf_tco,
		    cfdata_ioconf_tco);
#endif
		break;
	default:
		ret = ENOTTY;
	}

	return ret;
}
