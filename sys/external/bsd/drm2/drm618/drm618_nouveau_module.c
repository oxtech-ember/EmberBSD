/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/device.h>
#include <sys/errno.h>
#include <sys/kthread.h>
#include <sys/module.h>
#include <sys/mutex.h>

#include <dev/pci/pcireg.h>
#include <dev/pci/pcivar.h>
#include <dev/pci/genfb_pcivar.h>

#include <linux/pci.h>

#include <drm618_nouveau_perf.h>
#include <drm618_nouveau_shm.h>
#include <drm618_pci.h>
#include "nouveau_drv.h"
#include "ioconf.c"

MODULE(MODULE_CLASS_DRIVER, nouveau618, "drmkms618,drmkms618_sched,drmkms618_ttm");

struct nouveaukms_softc {
	struct pci_attach_args sc_pa;
	struct pci_dev sc_pdev;
	struct lwp *sc_thread;
	kmutex_t sc_pmf_lock;
	volatile bool sc_pending;
	bool sc_pmf;
	bool sc_attached;
	bool sc_detaching;
	struct drm618_nouveau_perf *sc_perf;
	struct drm618_nouveau_perf_keep sc_perf_keep;
};

static int nouveaukms_match(device_t, cfdata_t, void *);
static void nouveaukms_attach(device_t, device_t, void *);
static int nouveaukms_detach(device_t, int);

CFATTACH_DECL_NEW(nouveaukms_pci, sizeof(struct nouveaukms_softc),
    nouveaukms_match, nouveaukms_attach, nouveaukms_detach, NULL);
CFATTACH_DECL_NEW(nouveaukms_drm, sizeof(struct nouveaukms_softc),
    nouveaukms_match, nouveaukms_attach, nouveaukms_detach, NULL);

static bool
nouveaukms_pci_id(const struct pci_attach_args *pa)
{

	return pa->pa_function == 0 && PCI_CLASS(pa->pa_class) == PCI_CLASS_DISPLAY &&
	    PCI_VENDOR(pa->pa_id) == PCI_VENDOR_NVIDIA && PCI_PRODUCT(pa->pa_id) == 0x2c18;
}

static int
nouveaukms_match(device_t parent, cfdata_t cf __unused, void *aux)
{
	device_t bus = device_parent(parent);

	if (!device_is_a(parent, "pci") &&
	    !(device_is_a(parent, "genfb") && bus != NULL && device_is_a(bus, "pci")))
		return 0;
	/* A PCI display used for the console keeps the genfb attachment. */
	return nouveaukms_pci_id(aux) ? 1 : 0;
}

static bool
nouveaukms_suspend(device_t self, const pmf_qual_t *qual __unused)
{
	struct nouveaukms_softc *sc = device_private(self);
	bool ok;

	mutex_enter(&sc->sc_pmf_lock);
	ok = !sc->sc_detaching && !atomic_load_acquire(&sc->sc_pending);
	if (ok && sc->sc_attached) {
		drm618_nouveau_perf_suspend(sc->sc_perf);
		ok = nouveau_drm_pci_suspend(&sc->sc_pdev) == 0;
		if (!ok)
			drm618_nouveau_perf_resume(sc->sc_perf);
	}
	mutex_exit(&sc->sc_pmf_lock);
	return ok;
}

static bool
nouveaukms_resume(device_t self, const pmf_qual_t *qual __unused)
{
	struct nouveaukms_softc *sc = device_private(self);
	bool ok;

	mutex_enter(&sc->sc_pmf_lock);
	ok = !sc->sc_detaching && !atomic_load_acquire(&sc->sc_pending) &&
	    (!sc->sc_attached || nouveau_drm_pci_resume(&sc->sc_pdev) == 0);
	if (ok)
		drm618_nouveau_perf_resume(sc->sc_perf);
	mutex_exit(&sc->sc_pmf_lock);
	return ok;
}

static void
nouveaukms_probe_thread(void *arg)
{
	device_t self = arg;
	struct nouveaukms_softc *sc = device_private(self);
	const struct pci_attach_args *pa = &sc->sc_pa;
	device_t bus = device_parent(self);
	pcireg_t state;
	int error;

	/* Prove that another device holds the boot framebuffer before sizing BARs. */
	if (!drm618_pci_boot_display_is_other(pa)) {
		aprint_error_dev(self, "could not verify the boot framebuffer on another PCI function\n");
		goto done;
	}
	error = pci_get_powerstate(pa->pa_pc, pa->pa_tag, &state);
	if (error != 0 || state != PCI_PMCSR_STATE_D0) {
		aprint_error_dev(self, "PCI function is not ready in D0\n");
		goto done;
	}
	if (device_is_a(bus, "genfb"))
		bus = device_parent(bus);
	linux_pci_dev_init(&sc->sc_pdev, self, bus, pa, 0);
	error = nouveau_drm_pci_attach(&sc->sc_pdev);
	if (error != 0) {
		linux_pci_dev_destroy(&sc->sc_pdev);
		aprint_error_dev(self, "could not attach the DRM render device: %d\n", -error);
		goto done;
	}
	sc->sc_attached = true;
	sc->sc_perf = drm618_nouveau_perf_attach(
	    pci_get_drvdata(&sc->sc_pdev), self, &sc->sc_perf_keep);
done:
	atomic_store_release(&sc->sc_pending, false);
	kthread_exit(0);
}

static void
nouveaukms_attach_mountroot(device_t self)
{
	struct nouveaukms_softc *sc = device_private(self);
	int error;

	/* Firmware and IRQ waits must run in a thread without the kernel lock. */
	error = kthread_create(PRI_NONE, KTHREAD_MPSAFE | KTHREAD_MUSTJOIN, NULL,
	    nouveaukms_probe_thread, self, &sc->sc_thread, "%s", device_xname(self));
	if (error != 0) {
		aprint_error_dev(self, "could not start the probe thread: %d\n", error);
		atomic_store_release(&sc->sc_pending, false);
	}
}

static void
nouveaukms_attach(device_t parent __unused, device_t self, void *aux)
{
	struct nouveaukms_softc *sc = device_private(self);
	const struct pci_attach_args *pa = aux;

	pci_aprint_devinfo(pa, NULL);
	sc->sc_pa = *pa;
	mutex_init(&sc->sc_pmf_lock, MUTEX_DEFAULT, IPL_NONE);
	atomic_store_relaxed(&sc->sc_pending, true);
	sc->sc_pmf = pmf_device_register(self, nouveaukms_suspend, nouveaukms_resume);
	if (!sc->sc_pmf) {
		aprint_error_dev(self, "could not register power management\n");
		atomic_store_release(&sc->sc_pending, false);
		return;
	}
	config_mountroot(self, nouveaukms_attach_mountroot);
}

static int
nouveaukms_detach(device_t self, int flags __unused)
{
	struct nouveaukms_softc *sc = device_private(self);
	int error;

	if (atomic_load_acquire(&sc->sc_pending))
		return EBUSY;
	if (sc->sc_thread != NULL) {
		(void)kthread_join(sc->sc_thread);
		sc->sc_thread = NULL;
	}
	/* Drain the current PMF operation before preventing new ones. */
	mutex_enter(&sc->sc_pmf_lock);
	sc->sc_detaching = true;
	mutex_exit(&sc->sc_pmf_lock);
	if (sc->sc_attached) {
		/* while the firmware still answers */
		drm618_nouveau_perf_detach(sc->sc_perf, &sc->sc_perf_keep);
		sc->sc_perf = NULL;
		error = nouveau_drm_pci_detach(&sc->sc_pdev);
		if (error != 0) {
			sc->sc_perf = drm618_nouveau_perf_attach(
			    pci_get_drvdata(&sc->sc_pdev), self,
			    &sc->sc_perf_keep);
			mutex_enter(&sc->sc_pmf_lock);
			sc->sc_detaching = false;
			mutex_exit(&sc->sc_pmf_lock);
			return -error;
		}
		linux_pci_dev_destroy(&sc->sc_pdev);
		sc->sc_attached = false;
	}
	if (sc->sc_pmf)
		pmf_device_deregister(self);
	mutex_destroy(&sc->sc_pmf_lock);
	return 0;
}

static int
nouveaukms_find_genfb_pci(void *context, const struct pci_attach_args *pa)
{
	const struct pci_genfb_softc *sc = context;
	int bus, slot, function;

	if (!nouveaukms_pci_id(pa) || sc->sc_pc != pa->pa_pc)
		return 0;
	pci_decompose_tag(sc->sc_pc, sc->sc_pcitag, &bus, &slot, &function);
	return bus == pa->pa_bus && slot == pa->pa_device && function == pa->pa_function;
}

static void
nouveaukms_offer_genfb(void)
{
	deviter_t iter;
	device_t genfb;

	for (genfb = deviter_first(&iter, 0); genfb != NULL; genfb = deviter_next(&iter)) {
		struct pci_attach_args pa;
		deviter_t children;
		device_t child, parent = device_parent(genfb);

		if (parent == NULL || !device_is_a(genfb, "genfb") || !device_is_a(parent, "pci"))
			continue;
		if (pci_find_device1(&pa, nouveaukms_find_genfb_pci, device_private(genfb)) == 0)
			continue;
		for (child = deviter_first(&children, 0); child != NULL; child = deviter_next(&children)) {
			if (device_parent(child) == genfb && device_is_a(child, "nouveaukms"))
				break;
		}
		deviter_release(&children);
		if (child == NULL)
			(void)config_found(genfb, &pa, NULL, CFARGS(.iattr = "drm"));
	}
	deviter_release(&iter);
}

extern int nouveau_modeset;

void	drm618_static_init_nv_devices_mutex(void);
void	drm618_static_fini_nv_devices_mutex(void);

static int
nouveau618_modcmd(modcmd_t command, void *arg)
{
	int error;
	bool kms = false;

	switch (command) {
	case MODULE_CMD_INIT:
		drm618_static_init_nv_devices_mutex();
		drm618_nouveau_shm_init();
		nouveau_drm_pci_module_init();
		/* The default stays headless: compute only, no display. */
		if (arg != NULL &&
		    prop_dictionary_get_bool(arg, "kms", &kms) && kms) {
			nouveau_modeset = 1;
			aprint_normal("nouveau618: KMS requested\n");
		}
		error = config_init_component(cfdriver_ioconf_nouveau618,
		    cfattach_ioconf_nouveau618, cfdata_ioconf_nouveau618);
		if (error != 0) {
			nouveau_drm_pci_module_fini();
			drm618_nouveau_shm_fini();
			drm618_static_fini_nv_devices_mutex();
			return error;
		}
		KERNEL_LOCK(1, NULL);
		nouveaukms_offer_genfb();
		KERNEL_UNLOCK_ONE(NULL);
		return 0;
	case MODULE_CMD_FINI:
		error = config_fini_component(cfdriver_ioconf_nouveau618,
		    cfattach_ioconf_nouveau618, cfdata_ioconf_nouveau618);
		if (error != 0)
			return error;
		nouveau_drm_pci_module_fini();
		drm618_nouveau_shm_fini();
		drm618_static_fini_nv_devices_mutex();
		return 0;
	default:
		return ENOTTY;
	}
}
