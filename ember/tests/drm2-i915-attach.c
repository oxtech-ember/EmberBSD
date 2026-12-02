/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Kernel-side checks of the glue of the i915 driver (drm618/drm618_i915_glue.c): the parameters that modload
 * gives (a table of the kinds of the driver's own, since the driver is not compiled into this module),
 * the match, the order of the attach and of the detach on a device that is only a record (nothing of a device is
 * read: the operations that touch one are replaced by recorders), the block of diagnostics of a failure that
 * is injected, the power handler, the line of a success.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/systm.h>

#include <dev/pci/pcireg.h>
#include <dev/pci/pcivar.h>

#include <linux/dma-mapping.h>
#include <linux/err.h>
#include <linux/moduleparam.h>
#include <linux/pci.h>

#include "i915_scatterlist.h"

#include <drm618_i915_glue.h>
#include <drm618_refused.h>

static int t_run, t_fail;

#define	CHECK(cond)	do {						\
	t_run++;							\
	if (!(cond)) {							\
		t_fail++;						\
		printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);	\
	}								\
} while (0)

/* ---- parameters: a table with the kinds that the driver's tables have ---- */

static int	p_enable_guc = -1, p_enable_dc = -1, p_enable_psr = -1, p_enable_fbc = -1;
static unsigned	p_inject = 0;
static bool	p_dpt = true, p_hangcheck = true;
static char	*p_dmcpath = NULL;
static short	p_short = 5;
static unsigned long p_ulong = 7;

#define	PARAM(NAME, VAR, TYPE)	\
	static struct linux_module_param_info t_info_ ## NAME = \
	    { .dname = #NAME, .name = #VAR, .ptr = &VAR, .type = MTYPE_ ## TYPE, .mode = 0400 }
PARAM(enable_guc, p_enable_guc, int);
PARAM(enable_dc, p_enable_dc, int);
PARAM(enable_psr, p_enable_psr, int);
PARAM(enable_fbc, p_enable_fbc, int);
PARAM(inject_probe_failure, p_inject, uint);
PARAM(enable_dpt, p_dpt, bool);
PARAM(enable_hangcheck, p_hangcheck, bool);
PARAM(dmc_firmware_path, p_dmcpath, charp);
PARAM(t_short, p_short, short);
PARAM(t_ulong, p_ulong, ulong);

static struct linux_module_param_info *const t_table[] = {
	&t_info_enable_guc, &t_info_enable_dc, &t_info_enable_psr, &t_info_enable_fbc,
	&t_info_inject_probe_failure, &t_info_enable_dpt, &t_info_enable_hangcheck,
	&t_info_dmc_firmware_path, &t_info_t_short, &t_info_t_ulong,
};
#define	TS	t_table, t_table + __arraycount(t_table)

static void
t_params(void)
{
	static const char *const own[] = { "keep_console" };
	prop_dictionary_t d;
	unsigned r0;

	/* no properties: the defaults of Linux, but for enable_guc, which is 0 */
	CHECK(drm618_i915_params_apply(NULL, TS, own, 1) == 0);
	CHECK(p_enable_guc == 0);
	CHECK(p_enable_dc == -1 && p_enable_psr == -1 && p_enable_fbc == -1 && p_inject == 0);
	CHECK(p_dpt && p_hangcheck && p_dmcpath == NULL);

	d = prop_dictionary_create();
	CHECK(d != NULL);
	if (d == NULL)
		return;
	prop_dictionary_set_int32(d, "enable_dc", 0);
	prop_dictionary_set_int32(d, "enable_psr", 0);
	prop_dictionary_set_int32(d, "enable_fbc", 1);
	prop_dictionary_set_int32(d, "inject_probe_failure", 3);
	prop_dictionary_set_bool(d, "enable_dpt", false);
	prop_dictionary_set_int32(d, "enable_hangcheck", 1);	/* a bool may be given as 0 or 1 */
	prop_dictionary_set_cstring(d, "dmc_firmware_path", "i915/mtl_dmc.bin");
	prop_dictionary_set_int32(d, "t_short", -3);
	prop_dictionary_set_uint64(d, "t_ulong", 123456789012ULL);
	prop_dictionary_set_bool(d, "keep_console", true);	/* the module's own property: not a parameter */
	CHECK(drm618_i915_params_apply(d, TS, own, 1) == 0);
	CHECK(p_enable_guc == 0 && p_enable_dc == 0 && p_enable_psr == 0 && p_enable_fbc == 1);
	CHECK(p_inject == 3 && !p_dpt && p_hangcheck);
	CHECK(p_dmcpath != NULL && strcmp(p_dmcpath, "i915/mtl_dmc.bin") == 0);
	CHECK(p_short == -3 && p_ulong == 123456789012UL);

	/* enable_guc given by the user wins over the default */
	prop_object_release(d);
	d = prop_dictionary_create();
	prop_dictionary_set_int32(d, "enable_guc", 2);
	CHECK(drm618_i915_params_apply(d, TS, own, 1) == 0 && p_enable_guc == 2);
	prop_object_release(d);

	/* a name that is not a parameter: an error with a record, the other properties are still applied */
	d = prop_dictionary_create();
	prop_dictionary_set_int32(d, "enable_foo", 1);
	prop_dictionary_set_int32(d, "enable_dc", 4);
	r0 = drm618_refusals();
	CHECK(drm618_i915_params_apply(d, TS, own, 1) == ENOENT);
	CHECK(p_enable_dc == 4);
	(void)r0;
	{
		prop_number_t one = prop_number_create_signed(1);

		CHECK(drm618_i915_param_set(TS, "enable_foo", one) == ENOENT);
		prop_object_release(one);
	}
	prop_object_release(d);

	/* the module's own properties: a bool, 0 or 1; another kind is an error, the value stays as it was */
	{
		bool v = false;

		d = prop_dictionary_create();
		CHECK(drm618_i915_own_bool(NULL, "check_only", &v) == 0 && !v);
		CHECK(drm618_i915_own_bool(d, "check_only", &v) == 0 && !v);
		prop_dictionary_set_bool(d, "check_only", true);
		CHECK(drm618_i915_own_bool(d, "check_only", &v) == 0 && v);
		prop_dictionary_set_bool(d, "check_only", false);
		CHECK(drm618_i915_own_bool(d, "check_only", &v) == 0 && !v);
		prop_dictionary_set_int32(d, "check_only", 1);
		CHECK(drm618_i915_own_bool(d, "check_only", &v) == 0 && v);
		prop_dictionary_set_int32(d, "check_only", 0);
		CHECK(drm618_i915_own_bool(d, "check_only", &v) == 0 && !v);
		prop_dictionary_set_int32(d, "check_only", 2);
		CHECK(drm618_i915_own_bool(d, "check_only", &v) == EINVAL && !v);
		prop_dictionary_set_int32(d, "check_only", -1);
		CHECK(drm618_i915_own_bool(d, "check_only", &v) == EINVAL && !v);
		prop_dictionary_set_cstring(d, "check_only", "true");
		CHECK(drm618_i915_own_bool(d, "check_only", &v) == EINVAL && !v);
		prop_object_release(d);
	}

	/* a value of the wrong kind or out of range */
	d = prop_dictionary_create();
	prop_dictionary_set_cstring(d, "enable_psr", "yes");
	CHECK(drm618_i915_params_apply(d, TS, own, 1) == EINVAL);
	CHECK(p_enable_psr == 0);			/* unchanged */
	prop_object_release(d);
	d = prop_dictionary_create();
	prop_dictionary_set_int32(d, "inject_probe_failure", -1);
	CHECK(drm618_i915_params_apply(d, TS, own, 1) == EINVAL && p_inject == 3);
	prop_object_release(d);
	d = prop_dictionary_create();
	prop_dictionary_set_int32(d, "enable_dpt", 2);
	CHECK(drm618_i915_params_apply(d, TS, own, 1) == EINVAL);
	prop_object_release(d);
	d = prop_dictionary_create();
	prop_dictionary_set_int32(d, "dmc_firmware_path", 5);
	CHECK(drm618_i915_params_apply(d, TS, own, 1) == EINVAL);
	prop_object_release(d);
	d = prop_dictionary_create();
	prop_dictionary_set_uint64(d, "enable_dc", 5000000000ULL);	/* does not fit an int */
	CHECK(drm618_i915_params_apply(d, TS, own, 1) == EINVAL);
	prop_object_release(d);

	p_dmcpath = NULL;
	drm618_i915_params_release();
}

/* ---- match, attach, detach ---- */

static char t_order[64];
static char t_said[2048];
static int t_probe_result;
static const char *t_probe_order = "IT";		/* what was done when the probe is called */
static unsigned t_pmf_ok = 1;
static struct drm618_i915 *t_g;

static void
t_mark(char c)
{
	size_t n = strlen(t_order);

	if (n + 1 < sizeof(t_order)) {
		t_order[n] = c;
		t_order[n + 1] = '\0';
	}
}

static void	t_say(const char *, ...) __printflike(1, 2);

static void
t_say(const char *fmt, ...)
{
	va_list ap;
	size_t n = strlen(t_said);

	va_start(ap, fmt);
	vsnprintf(t_said + n, sizeof(t_said) - n, fmt, ap);
	va_end(ap);
}

static void
o_pdev_init(struct pci_dev *p __unused, device_t s __unused, device_t pa __unused, const struct pci_attach_args *a __unused)
{

	t_mark('I');
}

static void
o_pdev_destroy(struct pci_dev *p __unused)
{

	t_mark('X');
}

static void
o_tags(device_t s __unused, bus_dma_tag_t a __unused, bus_dma_tag_t b __unused)
{

	t_mark('T');
}

static void
o_dma_release(device_t s __unused)
{

	t_mark('D');
}

static int t_real;				/* the recorders of the interrupt and of the regions run the layer's functions too */
#define	T_REGION	0x7a000000ULL

static void
o_irq_release(struct pci_dev *p)
{

	if (t_real)
		drm618_pci_irq_release(p);
	t_mark('q');
}

static void
o_devres_release(device_t s __unused)
{

	t_mark('V');
}

static void
o_regions_release(device_t s)
{

	if (t_real)
		drm618_release_mem_regions((struct device *)s);
	t_mark('r');
}

static bool
o_pmf_register(device_t s __unused, bool (*a)(device_t, const pmf_qual_t *) __unused,
    bool (*b)(device_t, const pmf_qual_t *) __unused, bool (*c)(device_t, int) __unused)
{

	t_mark('M');
	return t_pmf_ok != 0;
}

static void
o_pmf_deregister(device_t s __unused)
{

	t_mark('m');
}

static int t_take_err, t_return_err, t_watch_err, t_minor;
static void (*t_watch_fn)(void *, dev_t);
static void *t_watch_cookie;
static device_t t_take_console, t_return_console;

static int
o_screen_take(device_t console)
{

	t_take_console = console;
	t_mark('S');
	return t_take_err;
}

static int
o_screen_return(device_t console)
{

	t_return_console = console;
	t_mark('E');
	return t_return_err;
}

static int
o_watch_add(void (*fn)(void *, dev_t), void *cookie)
{

	t_mark('W');
	if (t_watch_err != 0)
		return t_watch_err;
	t_watch_fn = fn;
	t_watch_cookie = cookie;
	return 0;
}

static void
o_watch_remove(void *cookie __unused)
{

	t_mark('w');
	t_watch_fn = NULL;
	t_watch_cookie = NULL;
}

static int t_check_result;

static int
o_check(struct drm618_i915 *g)
{

	CHECK(g->g_pdev_up && g->g_drv != NULL && g->g_ent != NULL && !g->g_probed);
	t_mark('C');
	return t_check_result;
}

static int
o_primary_minor(struct drm618_i915 *g __unused)
{

	return t_minor;
}

/* a client opens the node of the minor: the glue is told */
static void
t_open(int minor)
{

	if (t_watch_fn != NULL)
		(*t_watch_fn)(t_watch_cookie, makedev(180, minor));
}

static void
o_describe(struct drm618_i915 *g __unused, char *buf, size_t len)
{

	t_mark('d');
	drm618_i915_format_summary(buf, len, 1400, 1, "eDP-1", 2880, 1800, 120);
}

static int
t_probe(struct pci_dev *pdev, const struct pci_device_id *ent __unused)
{

	/* nothing of the device is touched before this call: the layer's record and the tags are all there is */
	CHECK(strcmp(t_order, t_probe_order) == 0);
	CHECK(t_g != NULL && t_g->g_pdev_up);
	t_mark('P');
	if (t_real) {
		/* what the real driver holds when the probe goes on: a region, an interrupt number */
		CHECK(drm618_pci_irq(pdev) > 0);
		if (devm_request_mem_region((struct device *)t_g->g_dev, T_REGION, 0x1000, "t_i915") == NULL)
			return -EBUSY;		/* "region conflicts" of a former attach that was not undone */
	}
	if (t_probe_result != 0)
		DRM618_REFUSE_AS("t_probe", "a refusal of the driver on the way");
	return t_probe_result;
}

static void
t_remove(struct pci_dev *pdev __unused)
{

	t_mark('R');
}

static void
t_shutdown(struct pci_dev *pdev __unused)
{

	t_mark('H');
}

static const struct pci_device_id t_ids[] = {
	/* as the 6.18 table has its entries (INTEL_VGA_DEVICE): PCI_DEVICE and the display class */
	{ PCI_DEVICE(PCI_VENDOR_INTEL, 0x7d67), .class = PCI_CLASS_DISPLAY << 16, .class_mask = 0xff << 16 },
	{ 0 }
};

static struct pci_driver t_drv = {
	.name = "t_i915",
	.id_table = t_ids,
	.probe = t_probe,
	.remove = t_remove,
	.shutdown = t_shutdown,
};

static struct pci_attach_args
t_pa(unsigned vendor, unsigned product, unsigned function, unsigned class)
{
	struct pci_attach_args pa;

	memset(&pa, 0, sizeof(pa));
	pa.pa_id = PCI_ID_CODE(vendor, product);
	pa.pa_function = function;
	pa.pa_class = PCI_CLASS_CODE(class, PCI_SUBCLASS_DISPLAY_VGA, 0);
	return pa;
}

static struct drm618_i915_ops t_ops;

static void
t_attach(void)
{
	struct drm618_i915 g;
	struct pci_dev pdev;
	device_t t_console;
	char *p;
	unsigned r0;

	t_ops = (struct drm618_i915_ops){
		.pdev_init = o_pdev_init, .pdev_destroy = o_pdev_destroy, .dma_set_tags = o_tags,
		.dma_release = o_dma_release, .devres_release = o_devres_release, .irq_release = o_irq_release, .regions_release = o_regions_release,
		.pmf_register = o_pmf_register, .pmf_deregister = o_pmf_deregister, .screen_take = o_screen_take, .screen_return = o_screen_return,
		.watch_add = o_watch_add, .watch_remove = o_watch_remove, .primary_minor = o_primary_minor,
		.say = t_say, .describe = o_describe,
	};
	CHECK(pci_register_driver(&t_drv) == 0);

	/* the segment of a table of the driver: without a limit it is the largest whole number of pages, never 0 (the loop of
	 * shmem_sg_alloc_table steps by it) */
	CHECK(dma_max_mapping_size(NULL) == SIZE_MAX);
	CHECK(i915_sg_segment_size(NULL) == round_down((unsigned int)UINT_MAX, (unsigned int)PAGE_SIZE));
	CHECK(i915_sg_segment_size(NULL) / PAGE_SIZE != 0);

	/* the real operations do not touch the screen of another console: a device that has no wsdisplay below it */
	t_console = device_find_by_driver_unit("mainbus", 0);
	CHECK(t_console != NULL);
	CHECK(drm618_i915_default_ops.screen_take(NULL) != 0);
	CHECK(drm618_i915_default_ops.screen_return(NULL) != 0);
	CHECK(drm618_i915_default_ops.screen_take(t_console) != 0);
	CHECK(drm618_i915_default_ops.screen_return(t_console) != 0);

	/* PCI_DEVICE takes any subsystem, as in Linux */
	{
		static const struct pci_device_id any = { PCI_DEVICE(0x8086, 0xa788) };

		CHECK(any.subvendor == (uint32_t)PCI_ANY_ID && any.subdevice == (uint32_t)PCI_ANY_ID);
	}
	/* an entry for one subsystem takes that one only */
	{
		static const struct pci_device_id one[] = {
			{ .vendor = 0x8086, .device = 0x016a, .subvendor = 0x152d, .subdevice = 0x8990 },
			{ 0 }
		};
		struct pci_dev d;

		memset(&d, 0, sizeof(d));
		d.vendor = 0x8086;
		d.device = 0x016a;
		d.subsystem_vendor = 0x103c;
		d.subsystem_device = 0x8bab;
		CHECK(pci_match_id(one, &d) == NULL);
		d.subsystem_vendor = 0x152d;
		d.subsystem_device = 0x8990;
		CHECK(pci_match_id(one, &d) == &one[0]);
	}

	/* the match: Intel, the display class, function 0, an id of the table */
	{
		struct pci_attach_args pa;

		pa = t_pa(PCI_VENDOR_INTEL, 0x7d67, 0, PCI_CLASS_DISPLAY);
		CHECK(drm618_i915_match(&pa));
		pa = t_pa(PCI_VENDOR_INTEL, 0x7d67, 1, PCI_CLASS_DISPLAY);	/* function 1 of the device */
		CHECK(!drm618_i915_match(&pa));
		pa = t_pa(PCI_VENDOR_ATI, 0x7d67, 0, PCI_CLASS_DISPLAY);	/* not Intel */
		CHECK(!drm618_i915_match(&pa));
		pa = t_pa(PCI_VENDOR_INTEL, 0x1234, 0, PCI_CLASS_DISPLAY);	/* Intel, not in the table */
		CHECK(!drm618_i915_match(&pa));
		pa = t_pa(PCI_VENDOR_INTEL, 0x7d67, 0, PCI_CLASS_NETWORK);	/* not a display */
		CHECK(!drm618_i915_match(&pa));
	}

	/* the attach of a device that is only a record: the order, the pmf and the console after the probe */
	memset(&g, 0, sizeof(g));
	memset(&pdev, 0, sizeof(pdev));
	g.g_ops = &t_ops;
	g.g_pdev = &pdev;
	g.g_pa = t_pa(PCI_VENDOR_INTEL, 0x7d67, 0, PCI_CLASS_DISPLAY);
	t_g = &g;
	t_order[0] = t_said[0] = '\0';
	t_probe_result = 0;
	pdev.vendor = PCI_VENDOR_INTEL;
	pdev.device = 0x7d67;
	pdev.subsystem_vendor = 0x103c;		/* a laptop's subsystem: the attach matches it again, with it */
	pdev.subsystem_device = 0x8bab;
	pdev.class = PCI_CLASS_DISPLAY << 16;
	t_minor = 0;
	g.g_parent = t_console;
	t_take_console = t_return_console = NULL;
	CHECK(drm618_i915_attach(&g) == 0);
	CHECK(strcmp(t_order, "ITPMdW") == 0);		/* the console is not handed over yet */
	CHECK(g.g_probed && g.g_pmf && g.g_pdev_up && g.g_stage == G_UP && !g.g_screen_taken);
	CHECK(strstr(t_said, "display version 14.00, 1 output connected: eDP-1, mode 2880x1800@120") != NULL);
	CHECK(strstr(t_said, "the console keeps drawing until") != NULL);
	t_open(5);					/* another device */
	CHECK(strcmp(t_order, "ITPMdW") == 0 && !g.g_screen_taken);
	t_open(0);					/* the first client of the display */
	CHECK(strcmp(t_order, "ITPMdWS") == 0 && g.g_screen_taken);
	CHECK(t_take_console == t_console);		/* the console driver of this display, no other */
	CHECK(strstr(t_said, "the console draws no more") != NULL);
	t_open(0);					/* the second: nothing more */
	CHECK(strcmp(t_order, "ITPMdWS") == 0);
	drm618_i915_shutdown(&g);
	CHECK(strcmp(t_order, "ITPMdWSH") == 0);

	/* the detach is the whole remove path, in the reverse order, and leaves the glue as it was */
	t_order[0] = '\0';
	drm618_i915_detach(&g);
	CHECK(strcmp(t_order, "wmRVqrDXE") == 0);	/* the watch first, and the console gets its screen back */
	CHECK(t_watch_fn == NULL);
	CHECK(!g.g_probed && !g.g_pmf && !g.g_pdev_up && g.g_stage == G_NONE && g.g_drv == NULL);
	t_order[0] = '\0';
	drm618_i915_detach(&g);			/* twice: nothing more to do */
	CHECK(t_order[0] == '\0');
	t_order[0] = '\0';
	drm618_i915_shutdown(&g);		/* not attached: no call into the driver */
	CHECK(t_order[0] == '\0');

	/* a detach before any client came: the console was not taken, nothing to give back */
	memset(&g, 0, sizeof(g));
	g.g_ops = &t_ops;
	g.g_pdev = &pdev;
	t_order[0] = t_said[0] = '\0';
	CHECK(drm618_i915_attach(&g) == 0);
	t_order[0] = '\0';
	drm618_i915_detach(&g);
	CHECK(strcmp(t_order, "wmRVqrDX") == 0);

	/* the console cannot be taken: said, the attach stays; it cannot be given back: said */
	memset(&g, 0, sizeof(g));
	g.g_ops = &t_ops;
	g.g_pdev = &pdev;
	g.g_parent = t_console;
	t_order[0] = t_said[0] = '\0';
	t_take_err = ENXIO;
	CHECK(drm618_i915_attach(&g) == 0);
	t_open(0);
	CHECK(!g.g_screen_taken && strstr(t_said, "could not be handed over (error 6)") != NULL);
	t_take_err = 0;
	t_open(0);					/* the next client tries again */
	CHECK(g.g_screen_taken);
	t_return_err = EIO;
	t_return_console = NULL;
	t_said[0] = '\0';
	drm618_i915_detach(&g);
	CHECK(strstr(t_said, "could not be given back (error 5)") != NULL);
	CHECK(t_return_console == t_console);
	t_return_err = 0;

	/* the console is on another display: said once, not asked again, nothing to give back */
	memset(&g, 0, sizeof(g));
	g.g_ops = &t_ops;
	g.g_pdev = &pdev;
	t_order[0] = t_said[0] = '\0';
	t_take_err = ENODEV;
	CHECK(drm618_i915_attach(&g) == 0);
	t_order[0] = t_said[0] = '\0';
	t_open(0);
	CHECK(strcmp(t_order, "S") == 0 && strstr(t_said, "(error 19)") != NULL);
	t_open(0);
	CHECK(strcmp(t_order, "S") == 0 && !g.g_screen_taken);
	t_order[0] = '\0';
	drm618_i915_detach(&g);
	CHECK(strchr(t_order, 'E') == NULL);
	t_take_err = 0;

	/* the watch cannot be set: said, the console is not handed over at all */
	memset(&g, 0, sizeof(g));
	g.g_ops = &t_ops;
	g.g_pdev = &pdev;
	t_order[0] = t_said[0] = '\0';
	t_watch_err = ENOMEM;
	CHECK(drm618_i915_attach(&g) == 0 && !g.g_screen_taken);
	CHECK(strstr(t_said, "the console is not handed over") != NULL);
	t_watch_err = 0;
	drm618_i915_detach(&g);

	/* keep_console: the console is not touched */
	memset(&g, 0, sizeof(g));
	g.g_ops = &t_ops;
	g.g_pdev = &pdev;
	g.g_keep_console = true;
	t_order[0] = t_said[0] = '\0';
	CHECK(drm618_i915_attach(&g) == 0);
	CHECK(strcmp(t_order, "ITPMd") == 0);
	t_order[0] = '\0';
	drm618_i915_detach(&g);
	CHECK(strcmp(t_order, "mRVqrDX") == 0);	/* no watch, the console was not taken: nothing to give back */

	/* the checks before the probe: they come before it, a refusal undoes the rest and there is no probe */
	t_ops.check = o_check;
	memset(&g, 0, sizeof(g));
	g.g_ops = &t_ops;
	g.g_pdev = &pdev;
	t_order[0] = t_said[0] = '\0';
	t_check_result = -ENODEV;
	CHECK(drm618_i915_attach(&g) == -ENODEV);
	CHECK(strcmp(t_order, "ITCVqrDX") == 0);
	CHECK(!g.g_probed && !g.g_pdev_up && g.g_stage == G_NONE && g.g_drv == NULL);
	CHECK(strstr(t_said, "stage: checks before the probe") != NULL);
	t_check_result = 0;
	t_probe_order = "ITC";
	t_order[0] = t_said[0] = '\0';
	CHECK(drm618_i915_attach(&g) == 0);
	CHECK(strcmp(t_order, "ITCPMdW") == 0);
	drm618_i915_detach(&g);

	/* check_only: the checks, and no probe although they pass */
	memset(&g, 0, sizeof(g));
	g.g_ops = &t_ops;
	g.g_pdev = &pdev;
	g.g_check_only = true;
	t_order[0] = t_said[0] = '\0';
	CHECK(drm618_i915_attach(&g) == -ECANCELED);
	CHECK(strcmp(t_order, "ITCVqrDX") == 0);
	CHECK(strstr(t_said, "check_only: it is not probed") != NULL && strstr(t_said, "failed") == NULL);
	t_ops.check = NULL;
	t_probe_order = "IT";

	/* a probe that fails (as an injected failure does): the block, the undo, the console left alone, the error returned */
	memset(&g, 0, sizeof(g));
	g.g_ops = &t_ops;
	g.g_pdev = &pdev;
	g.g_inject = 3;
	t_order[0] = t_said[0] = '\0';
	t_probe_result = -ENODEV;
	drm618_refusals_reset();
	r0 = drm618_refusals();
	CHECK(drm618_i915_attach(&g) == -ENODEV);
	CHECK(strcmp(t_order, "ITPVqrDX") == 0);		/* what the driver held goes back too */
	CHECK(!g.g_probed && !g.g_pmf && !g.g_pdev_up && g.g_stage == G_NONE);
	p = t_said;
	CHECK(strstr(p, "the attach failed") != NULL);
	CHECK(strstr(p, "stage: probe of the driver") != NULL);
	CHECK(strstr(p, "error: -19") != NULL);
	CHECK(strstr(p, "checkpoint 3 (inject_probe_failure)") != NULL);
	CHECK(strstr(p, "refused calls since the attach: 1") != NULL);
	CHECK(drm618_refusals() == r0 + 1);
	CHECK(strstr(p, "firmware images not found since the attach: 0") != NULL);
	CHECK(strstr(p, "console") == NULL);
	(void)r0;

	/*
	 * A probe that fails after the driver took a region and an interrupt number (the layer's functions run): they go
	 * back, the next attach does not meet "region conflicts" of the one before, the same for a failure of the power
	 * handler and for a detach after a failure; three times over.
	 */
	{
		int k;

		t_real = 1;
		for (k = 0; k < 3; k++) {
			unsigned irq_before, irq_after;

			memset(&g, 0, sizeof(g));
			g.g_ops = &t_ops;
			g.g_pdev = &pdev;
			g.g_dev = (device_t)(void *)&g;	/* a key for the claims: the layer takes the pointer, nothing more */
			t_order[0] = t_said[0] = '\0';
			t_probe_result = (k == 0) ? -ENOMEM : 0;
			t_pmf_ok = (k == 1) ? 0 : 1;
			CHECK(drm618_i915_attach(&g) != 0 || k == 2);
			if (k == 2) {
				CHECK(g.g_probed);
				drm618_i915_detach(&g);		/* detach of an attach that worked */
			} else
				drm618_i915_detach(&g);		/* detach after the failure: nothing left to undo */
			/* all slots and claims are back: four numbers and the region can be had again */
			{
				struct pci_dev pc[4];
				struct resource *r;
				int j;

				memset(pc, 0, sizeof(pc));
				irq_before = 0;
				for (j = 0; j < 4; j++)
					if (drm618_pci_irq(&pc[j]) > 0)
						irq_before++;
				for (j = 0; j < 4; j++)
					drm618_pci_irq_release(&pc[j]);
				irq_after = irq_before;
				CHECK(irq_after == 4);
				r = devm_request_mem_region((struct device *)(void *)&pdev, T_REGION, 0x1000, "t_chk");
				CHECK(r != NULL);
				drm618_release_mem_regions((struct device *)(void *)&pdev);
			}
			CHECK(strstr(t_said, "conflicts") == NULL);
		}
		t_real = 0;
		t_probe_result = 0;
		t_pmf_ok = 1;
	}

	/* the power handler is registered and refuses to sleep, once said */
	t_probe_result = 0;
	memset(&g, 0, sizeof(g));
	g.g_ops = &t_ops;
	g.g_pdev = &pdev;
	t_pmf_ok = 0;				/* the registration is refused: the probe is undone */
	t_order[0] = t_said[0] = '\0';
	CHECK(drm618_i915_attach(&g) == -EIO);
	CHECK(strcmp(t_order, "ITPMRVqrDX") == 0);
	CHECK(strstr(t_said, "stage: power handler") != NULL);
	t_pmf_ok = 1;
	{
		unsigned r1 = drm618_refusals();

		CHECK(!drm618_i915_suspend(NULL, NULL));
		CHECK(drm618_refusals() == r1 + 1);
		CHECK(!drm618_i915_suspend(NULL, NULL));
		CHECK(drm618_refusals() == r1 + 1);
	}

	/* no registered driver has the device: the stage says so */
	pci_unregister_driver(&t_drv);
	memset(&g, 0, sizeof(g));
	g.g_ops = &t_ops;
	g.g_pdev = &pdev;
	t_order[0] = t_said[0] = '\0';
	CHECK(drm618_i915_attach(&g) == -ENODEV);
	CHECK(strcmp(t_order, "ITVqrDX") == 0);
	CHECK(strstr(t_said, "stage: find the driver of the device") != NULL);
	t_g = NULL;

	/* the line of a summary with no output, and with two */
	{
		char buf[160];

		drm618_i915_format_summary(buf, sizeof(buf), 1401, 0, "", 0, 0, 0);
		CHECK(strcmp(buf, "i915drm618: display version 14.01, 0 outputs connected, mode none") == 0);
		drm618_i915_format_summary(buf, sizeof(buf), 1400, 2, "eDP-1, DP-1", 1920, 1080, 60);
		CHECK(strcmp(buf, "i915drm618: display version 14.00, 2 outputs connected: eDP-1, DP-1, mode 1920x1080@60") == 0);
	}
}

int	drm2_i915_attach_run(void);

int
drm2_i915_attach_run(void)
{

	t_run = t_fail = 0;
	drm618_refusals_reset();
	t_params();
	t_attach();
	if (t_fail != 0)
		printf("drm2-i915-attach: %d of %d checks FAILED\n", t_fail, t_run);
	else
		printf("drm2-i915-attach: %d checks, 0 failed\n", t_run);
	return t_fail;
}
