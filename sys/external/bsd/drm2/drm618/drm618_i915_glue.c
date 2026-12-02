/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: i915drm/i915_pci_autoconf.c of the 5.6 port (BSD), drm618_virtio.c and
 * drm618_pci.c of this tree, dist618/drm/i915 (i915_pci.c, i915_params.c, i915_utils.c); the GPL original was
 * not read.
 *
 * The glue of the i915 driver to the autoconfiguration, see drm618_i915_glue.h.  The module and the autoconf
 * functions (match, attach, detach) are drm618_i915_module.c.
 *
 * The parameters.  The driver declares its parameters with module_param_named; the layer collects them in the link
 * set linux_module_param_info (name, pointer, type), the display parameters (enable_dc, enable_psr, enable_fbc,
 * ...) and those of the driver (enable_guc, inject_probe_failure, ...) alike.  A property of modload (-b, -i, -s) is a
 * parameter of that name.  Linux defaults stand, but for enable_guc, which is 0.  A name that is not in the table
 * is an error, said, so that a misspelt parameter cannot go unseen.
 *
 * The console.  The boot framebuffer belongs to genfb and wsdisplay: they draw into the buffer.  The glue does not
 * take the device away from them (genfb_pci has no detach, and a failed probe must leave the console as it is: the
 * device is a child of genfb, see the module).  Until a client uses the display the console works as before: the
 * probe does not change the scan out of the boot buffer (there is no fbdev).  When the first client opens the
 * primary node (the layer calls the glue after every open of a DRM node; no program changes the mode of the display
 * without opening it) the glue switches the first screen of wsdisplay0 to the mode of a program that draws for itself
 * (WSDISPLAYIO_SMODE, WSDISPLAYIO_MODE_DUMBFB, as X does): from then on the console does not draw into the buffer.
 * The detach gives the screen back (WSDISPLAYIO_MODE_EMUL: genfb redraws the console); an error is said.  What is not
 * done: nothing shows a panic on the screen between the switch and the detach, and that the buffer is still the
 * scan out of the console after the client has changed the mode is not known (assumed: the detach resets the display
 * engine's use of it; not tried on a device).  A failure to switch is said and does not undo the attach.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/conf.h>
#include <sys/device.h>
#include <sys/errno.h>
#include <sys/kmem.h>
#include <sys/mutex.h>
#include <sys/systm.h>

#include <dev/wscons/wsconsio.h>

#include <linux/device.h>
#include <linux/err.h>
#include <linux/moduleparam.h>
#include <linux/pci.h>

#include <drm618_dma.h>
#include <drm618_fwpath.h>
#include <drm618_i915_glue.h>
#include <drm618_open_watch.h>
#include <drm618_pci.h>
#include <drm618_refused.h>

/* ---- the parameters -------------------------------------------------------------------- */

struct pstr {
	struct pstr	*next;
	size_t		size;
	char		s[];
};
static struct pstr *pstrs;

static void
param_say(const char *name, const char *what)
{

	printf("i915drm618: parameter %s: %s\n", name, what);
}

int
drm618_i915_param_set(drm618_i915_param_t *start, drm618_i915_param_t *end, const char *name,
    prop_object_t value)
{
	drm618_i915_param_t *pp;
	struct linux_module_param_info *p = NULL;
	int64_t sv = 0;
	uint64_t uv = 0;
	bool neg = false, isnum = false;
	bool bv = false, isbool = false;

	for (pp = start; pp < end; pp++) {
		if ((*pp)->ptr != NULL && strcmp((*pp)->dname, name) == 0) {
			p = *pp;
			break;
		}
	}
	if (p == NULL) {
		param_say(name, "unknown (not a parameter of the driver)");
		return ENOENT;
	}
	if (prop_object_type(value) == PROP_TYPE_NUMBER) {
		isnum = true;
		if (prop_number_unsigned(value))
			uv = prop_number_unsigned_value(value);
		else {
			sv = prop_number_signed_value(value);
			neg = sv < 0;
			uv = (uint64_t)sv;
		}
	} else if (prop_object_type(value) == PROP_TYPE_BOOL) {
		isbool = true;
		bv = prop_bool_true(value);
	}

#define	SETNUM(T, lo, hi) do {							\
	if (!isnum || (neg ? sv < (int64_t)(lo) : (uv > (uint64_t)(hi)))) {	\
		param_say(name, "not a number in range");			\
		return EINVAL;							\
	}									\
	*(T *)p->ptr = (T)(neg ? (T)sv : (T)uv);				\
} while (0)

	switch (p->type) {
	case MTYPE_int:
		SETNUM(int, INT_MIN, INT_MAX);
		break;
	case MTYPE_uint:
		if (isnum && neg) {
			param_say(name, "not a number in range");
			return EINVAL;
		}
		SETNUM(unsigned int, 0, UINT_MAX);
		break;
	case MTYPE_long:
		SETNUM(long, LONG_MIN, LONG_MAX);
		break;
	case MTYPE_ulong:
		if (isnum && neg) {
			param_say(name, "not a number in range");
			return EINVAL;
		}
		SETNUM(unsigned long, 0, ULONG_MAX);
		break;
	case MTYPE_short:
		SETNUM(short, SHRT_MIN, SHRT_MAX);
		break;
	case MTYPE_ushort:
		if (isnum && neg) {
			param_say(name, "not a number in range");
			return EINVAL;
		}
		SETNUM(unsigned short, 0, USHRT_MAX);
		break;
	case MTYPE_bool:
		if (isnum && !neg && uv <= 1) {
			bv = uv != 0;
			isbool = true;
		}
		if (!isbool) {
			param_say(name, "not a boolean (or 0 or 1)");
			return EINVAL;
		}
		*(bool *)p->ptr = bv;
		break;
	case MTYPE_charp: {
		const char *s;
		struct pstr *ps;
		size_t n;

		if (prop_object_type(value) != PROP_TYPE_STRING) {
			param_say(name, "not a string");
			return EINVAL;
		}
		s = prop_string_value(value);
		n = strlen(s) + 1;
		ps = kmem_alloc(sizeof(*ps) + n, KM_SLEEP);
		ps->size = sizeof(*ps) + n;
		memcpy(ps->s, s, n);
		ps->next = pstrs;
		pstrs = ps;
		*(char **)p->ptr = ps->s;
		break;
	}
	default:
		param_say(name, "a type that is not supported");
		return EINVAL;
	}
#undef	SETNUM
	return 0;
}

int
drm618_i915_own_bool(prop_dictionary_t dict, const char *name, bool *v)
{
	prop_object_t o;

	if (dict == NULL || (o = prop_dictionary_get(dict, name)) == NULL)
		return 0;
	if (prop_object_type(o) == PROP_TYPE_BOOL) {
		*v = prop_bool_true(o);
		return 0;
	}
	if (prop_object_type(o) == PROP_TYPE_NUMBER && (prop_number_equals_unsigned(o, 0) ||
	    prop_number_equals_unsigned(o, 1))) {
		*v = prop_number_equals_unsigned(o, 1);
		return 0;
	}
	param_say(name, "not a boolean (or 0 or 1)");
	return EINVAL;
}

void
drm618_i915_params_release(void)
{
	struct pstr *ps;

	while ((ps = pstrs) != NULL) {
		pstrs = ps->next;
		kmem_free(ps, ps->size);
	}
}

int
drm618_i915_params_apply(prop_dictionary_t dict, drm618_i915_param_t *start, drm618_i915_param_t *end,
    const char *const *own, unsigned nown)
{
	prop_object_iterator_t it;
	prop_dictionary_keysym_t key;
	int error = 0, e;
	unsigned i;

	/* Linux defaults, but for enable_guc: the first probe asks for no GuC (the plan: execlists, no firmware) */
	{
		prop_number_t zero = prop_number_create_signed(0);

		if (zero == NULL)
			return ENOMEM;
		e = drm618_i915_param_set(start, end, "enable_guc", zero);
		prop_object_release(zero);
		if (e != 0)
			error = e;
	}
	if (dict == NULL)
		return error;
	it = prop_dictionary_iterator(dict);
	if (it == NULL)
		return error != 0 ? error : ENOMEM;
	while ((key = prop_object_iterator_next(it)) != NULL) {
		const char *name = prop_dictionary_keysym_value(key);
		bool mine = false;

		for (i = 0; i < nown; i++)
			if (strcmp(own[i], name) == 0)
				mine = true;
		if (mine)
			continue;
		e = drm618_i915_param_set(start, end, name, prop_dictionary_get_keysym(dict, key));
		if (e != 0 && error == 0)
			error = e;
	}
	prop_object_iterator_release(it);
	return error;
}

/* ---- the match -------------------------------------------------------------------------- */

bool
drm618_i915_match(const struct pci_attach_args *pa)
{
	struct pci_dev *pdev;
	const struct pci_device_id *ent;
	struct pci_driver *drv;

	/* only the function 0, a display controller (the others of a multi function device are not ours); the vendor and
	 * the device are the table of the registered driver: the 6.18 table has Intel entries only */
	if (pa->pa_function != 0)
		return false;
	if (PCI_CLASS(pa->pa_class) != PCI_CLASS_DISPLAY)
		return false;
	pdev = kmem_zalloc(sizeof(*pdev), KM_SLEEP);
	pdev->vendor = PCI_VENDOR(pa->pa_id);
	pdev->device = PCI_PRODUCT(pa->pa_id);
	/*
	 * The subsystem is not read here: the entries of the table take any (PCI_DEVICE), but for one of a single board
	 * (Ivy Bridge 0x016a, whose device is also in an entry for any).  The attach matches the device again with its subsystem.
	 */
	pdev->subsystem_vendor = 0;
	pdev->subsystem_device = 0;
	pdev->class = __SHIFTOUT(pa->pa_class, 0xffffff00UL);
	drv = drm618_pci_find_driver(pdev, &ent);
	kmem_free(pdev, sizeof(*pdev));
	return drv != NULL;
}

/* ---- the default operations -------------------------------------------------------------- */

static bool
ops_pmf_register(device_t self, bool (*suspend)(device_t, const pmf_qual_t *),
    bool (*resume)(device_t, const pmf_qual_t *), bool (*shutdown)(device_t, int))
{

	return pmf_device_register1(self, suspend, resume, shutdown);
}

/*
 * The mode of the first screen of wsdisplay0: 0 or an errno.  The screen must be the one of the console driver of this
 * display (console): on a machine with two graphics cards wsdisplay0 may sit at the other one, whose console is none
 * of our business (ENODEV).
 */
static int
screen_mode(device_t console, int mode)
{
	const struct cdevsw *cdev;
	device_t ws;
	devmajor_t maj;
	dev_t dev;

	ws = device_find_by_driver_unit("wsdisplay", 0);
	if (ws == NULL)
		return ENXIO;
	if (console == NULL || device_parent(ws) != console)
		return ENODEV;
	maj = devsw_name2chr("wsdisplay", NULL, 0);
	if (maj == NODEVMAJOR)
		return ENXIO;
	dev = makedev(maj, 0);			/* unit 0, screen 0 */
	cdev = cdevsw_lookup(dev);
	if (cdev == NULL || cdev->d_ioctl == NULL)
		return ENXIO;
	return (*cdev->d_ioctl)(dev, WSDISPLAYIO_SMODE, &mode, FWRITE, curlwp);
}

/* the first screen draws for itself: the console writes no more into the buffer */
static int
ops_screen_take(device_t console)
{

	return screen_mode(console, WSDISPLAYIO_MODE_DUMBFB);
}

static void
ops_pdev_init(struct pci_dev *pdev, device_t self, device_t parent, const struct pci_attach_args *pa)
{

	linux_pci_dev_init(pdev, self, parent, pa, 0);
}

static void
ops_irq_release(struct pci_dev *pdev)
{

	drm618_pci_irq_release(pdev);
}

static void
ops_dma_set_tags(device_t self, bus_dma_tag_t t64, bus_dma_tag_t t32)
{

	drm618_dma_set_tags((struct device *)self, t64, t32);
}

static void
ops_dma_release(device_t self)
{

	drm618_dma_release((struct device *)self);
}

/* the resources that the driver tied to the device (devm_*), the DRM device among them */
static void
ops_devres_release(device_t self)
{

	devres_release_all((struct device *)self);
}

static void
ops_regions_release(device_t self)
{

	drm618_release_mem_regions((struct device *)self);
}

static void
ops_pmf_deregister(device_t self)
{

	pmf_device_deregister(self);
}

/* the first screen draws the console again: genfb redraws it (the mode of an emulating console) */
static int
ops_screen_return(device_t console)
{

	return screen_mode(console, WSDISPLAYIO_MODE_EMUL);
}

static int
ops_watch_add(void (*fn)(void *, dev_t), void *cookie)
{

	return drm618_open_watch_add(fn, cookie);
}

static void
ops_watch_remove(void *cookie)
{

	drm618_open_watch_remove(cookie);
}


const struct drm618_i915_ops drm618_i915_default_ops = {
	.pdev_init = ops_pdev_init,
	.pdev_destroy = linux_pci_dev_destroy,
	.dma_set_tags = ops_dma_set_tags,
	.dma_release = ops_dma_release,
	.irq_release = ops_irq_release,
	.devres_release = ops_devres_release,
	.regions_release = ops_regions_release,
	.pmf_register = ops_pmf_register,
	.pmf_deregister = ops_pmf_deregister,
	.screen_take = ops_screen_take,
	.screen_return = ops_screen_return,
	.watch_add = ops_watch_add,
	.watch_remove = ops_watch_remove,
	.say = printf,
	.describe = NULL,
};

/* ---- the attach and the detach ---------------------------------------------------------------- */

static const char *
stage_name(enum drm618_i915_stage st)
{

	switch (st) {
	case G_FIND:
		return "find the driver of the device";
	case G_CHECK:
		return "checks before the probe";
	case G_PROBE:
		return "probe of the driver";
	case G_PMF:
		return "power handler";
	default:
		return "(none)";
	}
}

/* one block: what failed, how, and what the layer refused and missed in the meantime */
static void
report_failure(struct drm618_i915 *g, enum drm618_i915_stage st, int error)
{
	const struct drm618_i915_ops *ops = g->g_ops;

	ops->say("i915drm618: the attach failed\n");
	ops->say("i915drm618:   stage: %s\n", stage_name(st));
	ops->say("i915drm618:   error: %d (Linux errno)\n", error);
	if (g->g_inject != 0)
		ops->say("i915drm618:   a failure was asked for at checkpoint %u (inject_probe_failure)\n", g->g_inject);
	ops->say("i915drm618:   refused calls since the attach: %u (records of drm618_refused)\n",
	    drm618_refusals() - g->g_refusals0);
	ops->say("i915drm618:   firmware images not found since the attach: %u\n",
	    drm618_firmware_misses() - g->g_misses0);
}

void
drm618_i915_format_summary(char *buf, size_t len, unsigned ver_x100, unsigned noutputs, const char *outputs,
    unsigned hdisplay, unsigned vdisplay, unsigned vrefresh)
{
	char mode[32];

	if (hdisplay != 0)
		snprintf(mode, sizeof(mode), "%ux%u@%u", hdisplay, vdisplay, vrefresh);
	else
		snprintf(mode, sizeof(mode), "none");
	snprintf(buf, len, "i915drm618: display version %u.%02u, %u output%s connected%s%s, mode %s",
	    ver_x100 / 100, ver_x100 % 100, noutputs, noutputs == 1 ? "" : "s",
	    noutputs != 0 ? ": " : "", noutputs != 0 ? outputs : "", mode);
}

bool
drm618_i915_suspend(device_t self, const pmf_qual_t *qual __unused)
{

	DRM618_REFUSE("sleep is not implemented: the device is not suspended");
	return false;
}

/* a client opened a DRM node: the first open of the primary node of this display takes the console */
static void
glue_opened(void *cookie, dev_t dev)
{
	struct drm618_i915 *g = cookie;
	const struct drm618_i915_ops *ops = g->g_ops;
	int error;

	if (g->g_screen_taken || g->g_minor < 0 || minor(dev) != (unsigned)g->g_minor)
		return;
	error = ops->screen_take(g->g_parent);
	if (error != 0) {
		ops->say("i915drm618: the console could not be handed over (error %d): it keeps drawing "
		    "into the buffer of the display\n", error);
		if (error == ENODEV)
			g->g_minor = -1;	/* the console is on another display: not asked again */
		return;
	}
	g->g_screen_taken = true;
	ops->say("i915drm618: the console draws no more into the buffer of the display\n");
}

int
drm618_i915_attach(struct drm618_i915 *g)
{
	const struct drm618_i915_ops *ops = g->g_ops;
	enum drm618_i915_stage st = G_NONE;
	int error;

	g->g_misses0 = drm618_firmware_misses();
	g->g_refusals0 = drm618_refusals();

	/* the layer's pci_dev and the DMA tags of the device: nothing of the device itself is read after this one call */
	ops->pdev_init(g->g_pdev, g->g_dev, g->g_parent, &g->g_pa);
	g->g_pdev_up = true;
	ops->dma_set_tags(g->g_dev, g->g_pa.pa_dmat64, g->g_pa.pa_dmat);

	st = G_FIND;
	g->g_drv = drm618_pci_find_driver(g->g_pdev, &g->g_ent);
	if (g->g_drv == NULL) {
		error = -ENODEV;
		goto fail;
	}
	st = G_CHECK;
	error = ops->check != NULL ? ops->check(g) : 0;
	if (error != 0)
		goto fail;
	if (g->g_check_only) {
		ops->say("i915drm618: the checks found nothing against the device (check_only: it is not probed)\n");
		error = -ECANCELED;
		goto undo;
	}
	st = G_PROBE;
	error = g->g_drv->probe(g->g_pdev, g->g_ent);
	if (error != 0)
		goto fail;
	g->g_probed = true;

	st = G_PMF;
	if (!ops->pmf_register(g->g_dev, drm618_i915_suspend, NULL, g->g_shutdown)) {
		error = -EIO;
		goto fail_probed;
	}
	g->g_pmf = true;
	g->g_stage = G_UP;

	{
		char line[256];

		line[0] = '\0';
		if (ops->describe != NULL)
			ops->describe(g, line, sizeof(line));
		if (line[0] != '\0')
			ops->say("%s\n", line);
		else
			ops->say("i915drm618: attached\n");
	}
	if (!g->g_keep_console) {
		g->g_minor = ops->primary_minor != NULL ? ops->primary_minor(g) : -1;
		error = ops->watch_add(glue_opened, g);
		if (error != 0)
			ops->say("i915drm618: the console is not handed over (the watch of the opens failed: error %d): "
			    "it keeps drawing into the buffer of the display\n", error);
		else {
			g->g_watching = true;
			ops->say("i915drm618: the console keeps drawing until the first client opens the display\n");
		}
	}
	return 0;

fail_probed:
	if (g->g_drv->remove != NULL)
		g->g_drv->remove(g->g_pdev);
	g->g_probed = false;
fail:
	report_failure(g, st, error);
undo:
	g->g_stage = G_NONE;
	/* what the driver took on the way goes back, as in the detach: the DRM device, the interrupt number, the regions, the DMA state */
	ops->devres_release(g->g_dev);
	ops->irq_release(g->g_pdev);
	ops->regions_release(g->g_dev);
	ops->dma_release(g->g_dev);
	ops->pdev_destroy(g->g_pdev);
	g->g_pdev_up = false;
	g->g_drv = NULL;
	g->g_ent = NULL;
	return error;
}

void
drm618_i915_detach(struct drm618_i915 *g)
{
	const struct drm618_i915_ops *ops = g->g_ops;

	if (g->g_watching) {
		ops->watch_remove(g);		/* waits for a handler that runs */
		g->g_watching = false;
	}

	if (g->g_pmf) {
		ops->pmf_deregister(g->g_dev);
		g->g_pmf = false;
	}
	if (g->g_probed) {
		if (g->g_drv->remove != NULL)
			g->g_drv->remove(g->g_pdev);
		g->g_probed = false;
	}
	if (g->g_pdev_up) {
		/*
		 * What the driver left: the resources tied to the device, first of all the DRM device (its last reference: the
		 * release of the driver runs here and still needs the rest), then its interrupts, its regions, its DMA, then the
		 * layer's pci_dev.
		 */
		ops->devres_release(g->g_dev);
		ops->irq_release(g->g_pdev);
		ops->regions_release(g->g_dev);
		ops->dma_release(g->g_dev);
		ops->pdev_destroy(g->g_pdev);
		g->g_pdev_up = false;
	}
	if (g->g_screen_taken) {
		/* the console that kept the function (genfb) draws again: what it showed is redrawn */
		int error = ops->screen_return(g->g_parent);

		if (error != 0)
			ops->say("i915drm618: the console could not be given back (error %d): the screen stays as the "
			    "client left it\n", error);
		g->g_screen_taken = false;
	}
	g->g_drv = NULL;
	g->g_ent = NULL;
	g->g_stage = G_NONE;
}

void
drm618_i915_shutdown(struct drm618_i915 *g)
{

	if (g->g_probed && g->g_drv != NULL && g->g_drv->shutdown != NULL)
		g->g_drv->shutdown(g->g_pdev);
}
