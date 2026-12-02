/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: i915drm/i915_pci_autoconf.c and i915drm/i915_module.c of the 5.6 port (BSD),
 * drm618_virtiogpu_module.c and drm618_virtio.c of this tree (the module pattern), dist618/drm/i915 (i915_module.c,
 * i915_pci.c); the GPL original was not read.
 *
 * Module of the i915 driver of Linux 6.18: the module itself, and the autoconfiguration glue of the device (match,
 * attach, detach); the work that is not autoconf is drm618_i915_glue.c.
 *
 * The device is called i915kms: config(1) refuses a name that ends in digits ("i915drm618"), and i915drm is the legacy
 * DRM driver of the tree (conf/files defines its device and its attachment at drm).  The directory of the firmware images
 * below hw.firmware.path is i915kms (the layer names it after the cfdriver).
 *
 *   - match: an Intel display function 0 with an id of the table of the 6.18 driver;
 *   - attach: records the device and defers the rest until the root file system is mounted (firmware images are read
 *     from it), as the 5.6 glue does; then the probe of the driver, through drm618_i915_attach, in a thread of its own
 *     without the kernel lock (see i915drm_attach_thread);
 *   - detach: refuses while a client has the DRM device open (EBUSY) or while the deferred attach has not run;
 *     else the full remove path;
 *   - the module: the parameters from the properties of modload (-b, -i, -s: the names of the parameters of the
 *     driver, enable_guc 0 unless given, keep_console: the console is not handed over,
 *     check_only: the checks of drm618_i915_checks.c run, the device is not probed, and drm_debug: the mask of the
 *     categories of drm_dbg while the module is loaded); an unknown one refuses to load.
 *     The unload follows the detach of the devices and is refused (EBUSY) while one cannot be detached.
 *
 * What holds the console: genfb_pci has the display function of the boot (no detach): see drm618_i915_glue.c.  The
 * device is always a child of that genfb (attribute "drm", the offer that genfb_pci makes of its function), never a
 * driver of the pci function itself: the pci function stays with the console whatever the probe does, so that a
 * failed probe leaves the function and the screen as they were.  A module that is loaded before pci is configured
 * is offered the function by genfb_pci at its attach; a module loaded later makes the same offer itself
 * (i915drm_offer).  A function that vga(4) holds, or that nobody holds, is said and not taken.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/device.h>
#include <sys/kthread.h>
#include <sys/module.h>
#include <sys/systm.h>

#include <dev/pci/pcireg.h>
#include <dev/pci/pcivar.h>
#include <dev/pci/genfb_pcivar.h>

#include <linux/moduleparam.h>
#include <linux/pci.h>

#include <drm/drm_connector.h>
#include <drm/drm_crtc.h>
#include <drm/drm_modes.h>

#include "i915_drv.h"
#include "display/intel_display_core.h"
#include "display/intel_display_device.h"

#include <drm618_i915_checks.h>
#include <drm618_i915_glue.h>

/* the configuration data, generated from the .ioconf of the module */
#include "ioconf.c"

MODULE(MODULE_CLASS_DRIVER, i915drm618, "drmkms618,drmkms618_sched,drmkms618_ttm");

/*
 * The statically defined objects of the files of the driver (DEFINE_SPINLOCK and the others, include/drm618_statics.h): set
 * up when the module is loaded, before the driver runs, and destroyed when it goes, in the reverse order.  Linux has them
 * ready at compile time; here a lock that is not set up is an error (a laptop stopped in i915_sched_node_fini on
 * schedule_lock).  tools/check-statics.sh compares the table with the files of files.i915drm618.
 */
/* drm618-i915-static-objects: begin (the checker reads this block) */
#define	I915_STATIC_OBJECTS(X)						\
	X(schedule_lock)		/* i915_scheduler.c */		\
	X(mchdev_lock)			/* gt/intel_rps.c */
/* defined under an option that is off: listed for the checker, not set up */
#define	I915_STATIC_OBJECTS_OFF(X)					\
	X(i915_sw_fence_lock)		/* i915_sw_fence.c, CONFIG_DRM_I915_SW_FENCE_CHECK_DAG */
/* drm618-i915-static-objects: end */
#ifdef CONFIG_DRM_I915_SW_FENCE_CHECK_DAG
#error "i915_sw_fence_lock is defined with this option: move it to I915_STATIC_OBJECTS"
#endif

#define	DECLARE(NAME)							\
	void drm618_static_init_##NAME(void);				\
	void drm618_static_fini_##NAME(void);
I915_STATIC_OBJECTS(DECLARE)
#undef	DECLARE

static void
i915drm_statics_init(void)
{

#define	INIT(NAME)	drm618_static_init_##NAME();
	I915_STATIC_OBJECTS(INIT)
#undef	INIT
}

static void
i915drm_statics_fini(void)
{
	/* the reverse order: a table of the finalisers, run from the end */
#define	FINI(NAME)	drm618_static_fini_##NAME,
	static void (*const fini[])(void) = { I915_STATIC_OBJECTS(FINI) };
#undef	FINI
	size_t i;

	for (i = __arraycount(fini); i-- > 0;)
		(*fini[i])();
}

int	drm618_modinit_i915_init(void);
void	drm618_modexit_i915_exit(void);

/* the table of the parameters: between the sentinels of drm618_i915_params_head.c and _tail.c */
struct linux_module_param_info *const *drm618_i915_params_head(void);
struct linux_module_param_info *const *drm618_i915_params_tail(void);
#define	PTAB_START	(drm618_i915_params_head() + 1)
#define	PTAB_END	(drm618_i915_params_tail())

/* The table is what it should be: not empty, in order, and it has the parameter that the glue sets by default. */
static bool
i915drm_params_sane(void)
{
	struct linux_module_param_info *const *pp;

	if (drm618_i915_params_head() >= drm618_i915_params_tail())
		return false;
	for (pp = PTAB_START; pp < PTAB_END; pp++)
		if ((*pp)->ptr != NULL && strcmp((*pp)->dname, "enable_guc") == 0)
			return true;
	return false;
}

static const char *const i915drm_own_props[] = { "keep_console", "check_only", "drm_debug" };
static bool i915drm_keep_console, i915drm_check_only;
static unsigned long i915drm_debug_before;	/* __drm_debug as the module found it */
static struct drm618_i915_ops i915drm_ops;

struct i915drm_softc {
	struct drm618_i915	sc_g;
	struct pci_dev		sc_pdev;
	volatile bool		sc_pending;	/* the deferred attach has not run */
	struct lwp		*sc_lwp;	/* the thread of the attach, to join */
};

static int	i915drm_match(device_t, cfdata_t, void *);
static void	i915drm_attach(device_t, device_t, void *);
static void	i915drm_attach_real(device_t);
static int	i915drm_detach(device_t, int);

/* The device is a child of the console driver of the function (attribute "drm"), see above. */
CFATTACH_DECL_NEW(i915kms_drm, sizeof(struct i915drm_softc),
    i915drm_match, i915drm_attach, i915drm_detach, NULL);

static int
i915drm_match(device_t parent, cfdata_t match __unused, void *aux)
{

	/* vga(4) makes the same offer (at its attach, and when the configuration data of this module comes): not taken */
	if (!device_is_a(parent, "genfb"))
		return 0;
	return drm618_i915_match(aux) ? 1 : 0;
}

static unsigned
i915drm_inject_param(void)
{
	struct linux_module_param_info *const *pp;

	for (pp = PTAB_START; pp < PTAB_END; pp++)
		if (strcmp((*pp)->dname, "inject_probe_failure") == 0 && (*pp)->type == MTYPE_uint)
			return *(unsigned *)(*pp)->ptr;
	return 0;
}

static bool
i915drm_shutdown(device_t self, int how __unused)
{
	struct i915drm_softc *sc = device_private(self);

	drm618_i915_shutdown(&sc->sc_g);
	return true;
}

static void
i915drm_attach(device_t parent, device_t self, void *aux)
{
	struct i915drm_softc *sc = device_private(self);
	const struct pci_attach_args *pa = aux;

	pci_aprint_devinfo(pa, NULL);
	sc->sc_g.g_ops = &i915drm_ops;
	sc->sc_g.g_dev = self;
	sc->sc_g.g_parent = parent;
	sc->sc_g.g_pa = *pa;
	sc->sc_g.g_pdev = &sc->sc_pdev;
	sc->sc_g.g_keep_console = i915drm_keep_console;
	sc->sc_g.g_check_only = i915drm_check_only;
	sc->sc_g.g_shutdown = i915drm_shutdown;
	sc->sc_g.g_inject = i915drm_inject_param();
	sc->sc_pending = true;
	/* the firmware images are read from the root file system */
	config_mountroot(self, &i915drm_attach_real);
}

/*
 * The probe runs in a thread of its own, without the kernel lock.  The module offers the function with the kernel lock
 * held (config_found wants it), and the root is mounted by then, so config_mountroot runs the attach at once: a probe
 * that waits on the device for a long time would hold the lock, and the interrupts that take it would stop (a laptop
 * panicked with "softints stuck").  In a thread a probe that hangs leaves the system up, and its stack can be read.
 */
static void
i915drm_attach_thread(void *arg)
{
	device_t self = arg;
	struct i915drm_softc *sc = device_private(self);

	(void)drm618_i915_attach(&sc->sc_g);	/* the failure is said by the glue (one block) */
	atomic_store_release(&sc->sc_pending, false);
	kthread_exit(0);
}

static void
i915drm_attach_real(device_t self)
{
	struct i915drm_softc *sc = device_private(self);
	int error;

	/* sc_lwp is set after the thread may have started: only the detach reads it, and not while sc_pending is set */
	error = kthread_create(PRI_NONE, KTHREAD_MPSAFE | KTHREAD_MUSTJOIN, NULL, i915drm_attach_thread, self,
	    &sc->sc_lwp, "%s", device_xname(self));
	if (error != 0) {
		printf("%s: no thread for the attach (error %d): not attached\n", device_xname(self), error);
		sc->sc_lwp = NULL;
		sc->sc_pending = false;
	}
}

static int
i915drm_detach(device_t self, int flags)
{
	struct i915drm_softc *sc = device_private(self);

	if (atomic_load_acquire(&sc->sc_pending)) {
		printf("%s: the attach has not finished, not detaching\n", device_xname(self));
		return EBUSY;
	}
	if (sc->sc_lwp != NULL) {
		(void)kthread_join(sc->sc_lwp);		/* it has done its work and is leaving */
		sc->sc_lwp = NULL;
	}
	if (sc->sc_g.g_probed && (flags & DETACH_FORCE) == 0) {
		struct drm_i915_private *i915 = pci_get_drvdata(&sc->sc_pdev);

		if (i915 != NULL && atomic_read(&i915->drm.open_count) > 0) {
			printf("%s: in use (%d open), not detaching\n", device_xname(self),
			    atomic_read(&i915->drm.open_count));
			return EBUSY;
		}
	}
	drm618_i915_detach(&sc->sc_g);
	return 0;
}

/* the power handler is registered from the thread of the attach: with the kernel lock, as an autoconf attach does */
static bool
i915drm_pmf_register(device_t self, bool (*suspend)(device_t, const pmf_qual_t *),
    bool (*resume)(device_t, const pmf_qual_t *), bool (*shutdown)(device_t, int))
{
	bool ok;

	KERNEL_LOCK(1, NULL);
	ok = drm618_i915_default_ops.pmf_register(self, suspend, resume, shutdown);
	KERNEL_UNLOCK_ONE(NULL);
	return ok;
}

/* the minor of the primary node of the display (the glue hands the console over at the first open of it) */
static int
i915drm_primary_minor(struct drm618_i915 *g)
{
	struct drm_i915_private *i915 = pci_get_drvdata(g->g_pdev);

	if (i915 == NULL || i915->drm.primary == NULL)
		return -1;
	return i915->drm.primary->index;
}

/* the line of a success: the display version, the connected outputs, the mode of the first active CRTC */
static void
i915drm_describe(struct drm618_i915 *g, char *buf, size_t len)
{
	struct drm_i915_private *i915 = pci_get_drvdata(g->g_pdev);
	struct drm_connector_list_iter iter;
	struct drm_connector *connector;
	struct drm_crtc *crtc;
	char outputs[128];
	unsigned n = 0, hd = 0, vd = 0, vr = 0;

	if (i915 == NULL || i915->display == NULL)
		return;
	outputs[0] = '\0';
	drm_connector_list_iter_begin(&i915->drm, &iter);
	drm_for_each_connector_iter(connector, &iter) {
		if (connector->status != connector_status_connected)
			continue;
		if (n++ != 0)
			strlcat(outputs, ", ", sizeof(outputs));
		strlcat(outputs, connector->name, sizeof(outputs));
	}
	drm_connector_list_iter_end(&iter);
	drm_for_each_crtc(crtc, &i915->drm) {
		if (crtc->state != NULL && crtc->state->active) {
			hd = crtc->mode.hdisplay;
			vd = crtc->mode.vdisplay;
			vr = drm_mode_vrefresh(&crtc->mode);
			break;
		}
	}
	drm618_i915_format_summary(buf, len, DISPLAY_VERx100(i915->display), n, outputs, hd, vd, vr);
}

/*
 * The offer.  A function that genfb_pci attached at boot (the console on the UEFI framebuffer) was offered to the
 * drivers of attribute "drm" then, and nobody took it.  After the module is loaded the offer is made again, as genfb_pci made it
 * (config_found with the attribute drm, the pci_attach_args as the argument), to each genfb that sits at a pci
 * function.  genfb stays attached: the console is not taken away, a failed probe leaves it as it was.  What happens is
 * said: a function that no driver of the module has, a function that was offered and not taken.
 */
static int offer_bus, offer_dev, offer_fn;

static int
i915drm_offer_match(const struct pci_attach_args *pa)
{

	return pa->pa_bus == offer_bus && pa->pa_device == offer_dev && pa->pa_function == offer_fn;
}

static int
i915drm_offer_print(void *aux __unused, const char *pnp __unused)
{

	return UNCONF;
}

static void
i915drm_offer(void)
{
	device_t d;
	deviter_t di;
	unsigned offered = 0, taken = 0;

	for (d = deviter_first(&di, 0); d != NULL; d = deviter_next(&di)) {
		struct pci_genfb_softc *gsc;
		struct pci_attach_args pa;
		device_t child;
		bool has_child = false;
		device_t k;
		deviter_t di2;

		if (!device_is_a(d, "genfb") || !device_is_a(device_parent(d), "pci"))
			continue;
		gsc = device_private(d);
		pci_decompose_tag(gsc->sc_pc, gsc->sc_pcitag, &offer_bus, &offer_dev, &offer_fn);
		if (pci_find_device(&pa, i915drm_offer_match) == 0) {
			printf("i915drm618: %s: the pci function of the console was not found again\n", device_xname(d));
			continue;
		}
		if (!drm618_i915_match(&pa)) {
			printf("i915drm618: %s holds the display function %04x:%04x (pci %d:%d:%d), which no registered driver "
			    "has in its table of ids (or it is not function 0 of a display): not offered\n",
			    device_xname(d), PCI_VENDOR(pa.pa_id), PCI_PRODUCT(pa.pa_id),
			    pa.pa_bus, pa.pa_device, pa.pa_function);
			continue;
		}
		for (k = deviter_first(&di2, 0); k != NULL; k = deviter_next(&di2))
			if (device_parent(k) == d && device_is_a(k, "i915kms"))
				has_child = true;
		deviter_release(&di2);
		if (has_child)
			continue;
		offered++;
		child = config_found(d, &pa, i915drm_offer_print, CFARGS(.iattr = "drm"));
		if (child != NULL)
			taken++;
		else
			printf("i915drm618: %s holds the display function %04x:%04x (pci %d:%d:%d): offered, not taken "
			    "(no attach: the match was refused); the console keeps the function\n",
			    device_xname(d), PCI_VENDOR(pa.pa_id), PCI_PRODUCT(pa.pa_id),
			    pa.pa_bus, pa.pa_device, pa.pa_function);
	}
	deviter_release(&di);
	if (offered == 0 && taken == 0)
		printf("i915drm618: no display function that the driver has is held by genfb: nothing is attached\n");
}

static int
i915drm618_modcmd(modcmd_t cmd, void *arg)
{
	uint64_t debug;
	int error;

	switch (cmd) {
	case MODULE_CMD_INIT:
		if (!i915drm_params_sane()) {
			printf("i915drm618: not loaded: the table of the parameters of the driver is not where it should be\n");
			return ENXIO;
		}
		i915drm_keep_console = i915drm_check_only = false;
		/* the categories of drm_dbg (bit n: enum drm_debug_category n), for the probe on a new device; set at the offer */
		debug = __drm_debug;
		if (arg != NULL && prop_dictionary_get(arg, "drm_debug") != NULL &&
		    !prop_dictionary_get_uint64(arg, "drm_debug", &debug)) {
			printf("i915drm618: parameter drm_debug: not a number\n");
			return EINVAL;
		}
		error = drm618_i915_own_bool(arg, "keep_console", &i915drm_keep_console);
		if (error == 0)
			error = drm618_i915_own_bool(arg, "check_only", &i915drm_check_only);
		if (error != 0)
			return error;
		error = drm618_i915_params_apply(arg, PTAB_START, PTAB_END, i915drm_own_props,
		    __arraycount(i915drm_own_props));
		if (error != 0) {
			printf("i915drm618: not loaded: the properties of modload are not all parameters of the driver\n");
			drm618_i915_params_release();
			return error;
		}
		i915drm_ops = drm618_i915_default_ops;
		i915drm_ops.check = drm618_i915_checks;
		i915drm_ops.describe = i915drm_describe;
		i915drm_ops.primary_minor = i915drm_primary_minor;
		i915drm_ops.pmf_register = i915drm_pmf_register;
		i915drm_statics_init();
		error = drm618_modinit_i915_init();
		if (error != 0) {
			printf("i915drm618: the initialisation of the driver failed: %d\n", error);
			i915drm_statics_fini();
			drm618_i915_params_release();
			return -error;
		}
		error = config_init_component(cfdriver_ioconf_i915drm618, cfattach_ioconf_i915drm618,
		    cfdata_ioconf_i915drm618);
		if (error != 0) {
			drm618_modexit_i915_exit();
			i915drm_statics_fini();
			drm618_i915_params_release();
			return error;
		}
		i915drm_debug_before = __drm_debug;
		__drm_debug = debug;
		/* config_found wants the kernel lock; the initialisation of a module does not hold it */
		KERNEL_LOCK(1, NULL);
		i915drm_offer();
		KERNEL_UNLOCK_ONE(NULL);
		return 0;
	case MODULE_CMD_FINI:
		error = config_fini_component(cfdriver_ioconf_i915drm618, cfattach_ioconf_i915drm618,
		    cfdata_ioconf_i915drm618);
		if (error != 0)
			return error;
		drm618_modexit_i915_exit();
		i915drm_statics_fini();
		drm618_i915_params_release();
		__drm_debug = i915drm_debug_before;
		return 0;
	default:
		return ENOTTY;
	}
}
