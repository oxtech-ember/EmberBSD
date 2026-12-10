/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD contributors (AI-assisted). */

/*
 * AMD Family 17h Model 18h FCH watchdog. The EFI trial loader enables
 * decoding after checking the PCI memory windows. Retain the fixed
 * reservation while firmware decode is open. Use the ACPI MMIO alias
 * for register access.
 */

#include <sys/param.h>
#include <sys/bus.h>
#include <sys/device.h>
#include <sys/mutex.h>
#include <sys/systm.h>
#include <sys/wdog.h>

#include <x86/bootinfo.h>
#include <x86/cpufunc.h>

#include <dev/pci/amdfchwdtreg.h>
#include <dev/pci/amdfchwdtvar.h>
#include <dev/sysmon/sysmonvar.h>

struct amdfchwdt_softc {
	bus_space_tag_t		sc_memt;
	bus_space_handle_t	sc_pm;
	bus_space_handle_t	sc_wdt;
	bus_space_reservation_t	sc_fixed;
	kmutex_t		sc_lock;
	struct sysmon_wdog	sc_smw;
	bool			sc_available;
	bool			sc_active;
	bool			sc_handoff;
};

static int	amdfchwdt_match(device_t, cfdata_t, void *);
static void	amdfchwdt_attach(device_t, device_t, void *);
static bool	amdfchwdt_suspend(device_t, const pmf_qual_t *);
static int	amdfchwdt_setmode(struct sysmon_wdog *);
static int	amdfchwdt_tickle(struct sysmon_wdog *);

CFATTACH_DECL_NEW(amdfchwdt, sizeof(struct amdfchwdt_softc),
    amdfchwdt_match, amdfchwdt_attach, NULL, NULL);

static int
amdfchwdt_match(device_t parent, cfdata_t cf, void *aux)
{
	uint32_t regs[4];

	x86_cpuid(1, regs);
	return regs[0] == AMDFCH_WDT_CPUID;
}

static bool
amdfchwdt_decoded(struct amdfchwdt_softc *sc)
{
	return (bus_space_read_1(sc->sc_memt, sc->sc_pm,
	    AMDFCH_WDT_PM_DECODE) & AMDFCH_WDT_DECODE_ENABLE) != 0 &&
	    (bus_space_read_1(sc->sc_memt, sc->sc_pm,
	    AMDFCH_WDT_PM_ISA) & AMDFCH_WDT_ISA_MMIO) != 0 &&
	    (bus_space_read_1(sc->sc_memt, sc->sc_pm,
	    AMDFCH_WDT_PM_CONFIG) & AMDFCH_WDT_CONFIG_MASK) ==
	    AMDFCH_WDT_CONFIG_1S;
}

static uint32_t
amdfchwdt_control(struct amdfchwdt_softc *sc)
{
	return bus_space_read_4(sc->sc_memt, sc->sc_wdt, AMDFCH_WDT_CONTROL);
}

static void
amdfchwdt_write_control(struct amdfchwdt_softc *sc, uint32_t control)
{
	/* Leave WatchdogFired (write one to clear) intact. */
	bus_space_write_4(sc->sc_memt, sc->sc_wdt, AMDFCH_WDT_CONTROL,
	    control);
	bus_space_barrier(sc->sc_memt, sc->sc_wdt, 0, AMDFCH_WDT_SIZE,
	    BUS_SPACE_BARRIER_READ | BUS_SPACE_BARRIER_WRITE);
}

static bool
amdfchwdt_running(uint32_t control)
{
	const uint32_t mask = AMDFCH_WDT_RUN | AMDFCH_WDT_DISABLED |
	    AMDFCH_WDT_POWEROFF;

	return (control & mask) == AMDFCH_WDT_RUN;
}

static void
amdfchwdt_attach(device_t parent, device_t self, void *aux)
{
	const struct amdfchwdt_attach_args *awa = aux;
	const struct btinfo_ember_trial_wdog *bt;
	struct amdfchwdt_softc *sc = device_private(self);
	uint32_t control, remaining;
	bool trial;
	int error;

	aprint_naive("\n");
	aprint_normal(": AMD FCH watchdog\n");
	sc->sc_memt = awa->awa_memt;
	sc->sc_pm = awa->awa_pm;
	mutex_init(&sc->sc_lock, MUTEX_DEFAULT, IPL_HIGH);
	if (!pmf_device_register(self, amdfchwdt_suspend, NULL)) {
		aprint_error_dev(self, "could not register power handler\n");
		return;
	}

	bt = lookup_bootinfo(BTINFO_EMBER_TRIAL_WDOG);
	trial = bt != NULL && bt->common.len == sizeof(*bt) &&
	    bt->version == 1 && bt->provider == BTINFO_EMBER_WDOG_FCH;
	if (!amdfchwdt_decoded(sc)) {
		if (trial)
			aprint_error_dev(self, "trial watchdog is not decoded at 1 Hz\n");
		return;
	}
	error = bus_space_reserve(sc->sc_memt, AMDFCH_WDT_FIXED_BASE,
	    AMDFCH_WDT_FIXED_SIZE, 0, &sc->sc_fixed);
	if (error != 0) {
		aprint_error_dev(self, "could not reserve watchdog decode: %d\n",
		    error);
		return;
	}
	error = bus_space_map(sc->sc_memt, AMDFCH_WDT_ACPI_BASE,
	    AMDFCH_WDT_SIZE, 0, &sc->sc_wdt);
	if (error != 0) {
		aprint_error_dev(self, "could not map watchdog alias: %d\n",
		    error);
		return;
	}

	control = amdfchwdt_control(sc);
	if (trial) {
		remaining = bus_space_read_4(sc->sc_memt, sc->sc_wdt,
		    AMDFCH_WDT_COUNT) & AMDFCH_WDT_COUNT_MASK;
		if (!amdfchwdt_running(control) || remaining == 0 ||
		    remaining > AMDFCH_WDT_PERIOD) {
			aprint_error_dev(self, "invalid trial watchdog state\n");
			goto unmap;
		}
	} else if (control & (AMDFCH_WDT_RUN | AMDFCH_WDT_DISABLED)) {
		aprint_verbose_dev(self, "watchdog unavailable for ordinary use\n");
		goto unmap;
	}

	sc->sc_smw.smw_name = device_xname(self);
	sc->sc_smw.smw_cookie = sc;
	sc->sc_smw.smw_period = AMDFCH_WDT_PERIOD;
	sc->sc_smw.smw_setmode = amdfchwdt_setmode;
	sc->sc_smw.smw_tickle = amdfchwdt_tickle;
	sc->sc_available = true;
	error = sysmon_wdog_register(&sc->sc_smw);
	if (error != 0) {
		aprint_error_dev(self, "could not register watchdog: %d\n", error);
		goto unmap;
	}
	if (trial) {
		mutex_enter(&sc->sc_lock);
		sc->sc_active = sc->sc_handoff = true;
		mutex_exit(&sc->sc_lock);
		error = sysmon_wdog_boot_handoff(&sc->sc_smw);
		mutex_enter(&sc->sc_lock);
		sc->sc_handoff = false;
		if (error != 0)
			sc->sc_available = false;
		mutex_exit(&sc->sc_lock);
		if (error != 0) {
			/* Leave the hardware running to roll back this trial. */
			aprint_error_dev(self, "could not adopt trial watchdog: %d\n",
			    error);
			if (sysmon_wdog_unregister(&sc->sc_smw) != 0)
				return;
			goto unmap;
		}
		aprint_normal_dev(self, "adopted %u-second trial watchdog\n",
		    sc->sc_smw.smw_period);
	}
	return;

unmap:
	sc->sc_available = false;
	sc->sc_active = false;
	bus_space_unmap(sc->sc_memt, sc->sc_wdt, AMDFCH_WDT_SIZE);
}

static bool
amdfchwdt_suspend(device_t self, const pmf_qual_t *qual)
{
	struct amdfchwdt_softc *sc = device_private(self);
	bool active;

	mutex_enter(&sc->sc_lock);
	active = sc->sc_active;
	mutex_exit(&sc->sc_lock);
	return !active;
}

static int
amdfchwdt_setmode(struct sysmon_wdog *smw)
{
	struct amdfchwdt_softc *sc = smw->smw_cookie;
	uint32_t control;
	int error = 0;

	mutex_enter(&sc->sc_lock);
	if (!sc->sc_available || !amdfchwdt_decoded(sc)) {
		error = EIO;
		goto out;
	}
	control = amdfchwdt_control(sc);
	if (control & AMDFCH_WDT_DISABLED) {
		error = EIO;
		goto out;
	}
	if ((smw->smw_mode & WDOG_MODE_MASK) == WDOG_MODE_DISARMED) {
		amdfchwdt_write_control(sc, 0);
		if (amdfchwdt_control(sc) & AMDFCH_WDT_RUN)
			error = EIO;
		else
			sc->sc_active = false;
		goto out;
	}
	if (sc->sc_handoff) {
		/* sysmon already refreshed the loader's count before setmode. */
		if (!amdfchwdt_running(control))
			error = EIO;
		goto out;
	}
	if (control & AMDFCH_WDT_RUN) {
		error = EBUSY;
		goto out;
	}
	if (smw->smw_period == WDOG_PERIOD_DEFAULT)
		smw->smw_period = AMDFCH_WDT_PERIOD;
	if (smw->smw_period == 0 || smw->smw_period > AMDFCH_WDT_COUNT_MASK) {
		error = EINVAL;
		goto out;
	}

	bus_space_write_4(sc->sc_memt, sc->sc_wdt, AMDFCH_WDT_COUNT,
	    smw->smw_period);
	amdfchwdt_write_control(sc, AMDFCH_WDT_RUN);
	if (!amdfchwdt_running(amdfchwdt_control(sc))) {
		error = EIO;
		goto out;
	}
	amdfchwdt_write_control(sc, AMDFCH_WDT_RUN | AMDFCH_WDT_TRIGGER);
	sc->sc_active = true;
out:
	mutex_exit(&sc->sc_lock);
	return error;
}

static int
amdfchwdt_tickle(struct sysmon_wdog *smw)
{
	struct amdfchwdt_softc *sc = smw->smw_cookie;
	int error = EIO;

	mutex_enter(&sc->sc_lock);
	if (sc->sc_available && sc->sc_active && amdfchwdt_decoded(sc) &&
	    amdfchwdt_running(amdfchwdt_control(sc))) {
		amdfchwdt_write_control(sc,
		    AMDFCH_WDT_RUN | AMDFCH_WDT_TRIGGER);
		error = 0;
	}
	mutex_exit(&sc->sc_lock);
	return error;
}
