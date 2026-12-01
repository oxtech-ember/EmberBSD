/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: i915drm/i915_pci_autoconf.c of the 5.6 port (BSD) for the form of the
 * autoconfiguration glue, drm618_virtio.c of this tree, dist618/drm/i915 (i915_pci.c, i915_params.[ch],
 * i915_utils.[ch]) for what the driver reads; the GPL original was not read.
 *
 * The glue of the i915 driver of Linux 6.18 to the autoconfiguration, apart from the module and the
 * autoconf functions themselves (drm618_i915_module.c): the module parameters, the match with a device,
 * the attach and detach of a device in the order that the layer needs, the power handler, the diagnostics.
 * Compiled into the module i915drm618 and into the test module (separate runs: both define it).
 */
#ifndef _DRM618_I915_GLUE_H_
#define _DRM618_I915_GLUE_H_

#include <sys/types.h>
#include <sys/device.h>
#include <prop/proplib.h>

#include <dev/pci/pcivar.h>

struct pci_dev;
struct pci_driver;
struct pci_device_id;
struct linux_module_param_info;
struct drm618_i915;

/* the table of the parameters of the driver: the link set that the files of the driver fill (module_param_named) */
typedef struct linux_module_param_info *const	drm618_i915_param_t;

/*
 * Set the parameter named name of the table [start, end) from a property: a number for the integer types, a bool
 * or the numbers 0 and 1 for a bool, a string for a char *.  0, or an errno: ENOENT for a name that is not in the
 * table, EINVAL for a value of another kind or out of range; both say so on the console.
 */
int	drm618_i915_param_set(drm618_i915_param_t *start, drm618_i915_param_t *end, const char *name,
	    prop_object_t value);

/*
 * The defaults of this system, where they are not those of Linux (enable_guc 0: no GuC), then every property of
 * the dictionary except those named in own (the module's own properties): each is a parameter or an error.  The
 * first error is the result; every bad property is said.
 */
int	drm618_i915_params_apply(prop_dictionary_t dict, drm618_i915_param_t *start, drm618_i915_param_t *end,
	    const char *const *own, unsigned nown);

/*
 * A property of the module itself: a bool, or the numbers 0 and 1.  Not there: 0 and the value as it was; of another kind:
 * EINVAL, said (a check_only that is not understood must not become a probe).
 */
int	drm618_i915_own_bool(prop_dictionary_t dict, const char *name, bool *);

/* give back the strings that char * parameters were given */
void	drm618_i915_params_release(void);

/*
 * Does the driver take this device: an Intel display function 0 whose id is in the table of a registered pci_driver
 * (the 6.18 id table, which only has Intel entries).
 */
bool	drm618_i915_match(const struct pci_attach_args *);

/* the stages of the attach, for the report of a failure */
enum drm618_i915_stage {
	G_NONE = 0,
	G_FIND,		/* no registered driver has the device */
	G_CHECK,	/* what is looked at before the probe */
	G_PROBE,	/* the probe of the driver */
	G_PMF,		/* the power handler */
	G_UP,		/* attached */
};

/* What the glue calls outside itself, so that a check can see the order and put another thing in its place. */
struct drm618_i915_ops {
	void	(*pdev_init)(struct pci_dev *, device_t, device_t, const struct pci_attach_args *);
	void	(*pdev_destroy)(struct pci_dev *);
	void	(*dma_set_tags)(device_t, bus_dma_tag_t, bus_dma_tag_t);
	void	(*dma_release)(device_t);
	int	(*check)(struct drm618_i915 *);	/* before the probe: 0, or a negative errno and the device is not probed; NULL: none */
	void	(*irq_release)(struct pci_dev *);
	void	(*devres_release)(device_t);	/* after the remove of the driver or a failed probe, before the rest goes back */
	void	(*regions_release)(device_t);
	bool	(*pmf_register)(device_t, bool (*)(device_t, const pmf_qual_t *), bool (*)(device_t, const pmf_qual_t *),
		    bool (*)(device_t, int));
	void	(*pmf_deregister)(device_t);
	/* the console of this display draws no more: the argument is the console driver of the function; 0 or an errno */
	int	(*screen_take)(device_t);
	int	(*screen_return)(device_t);	/* the console draws again (after a detach that follows a take); 0 or an errno */
	/*
	 * The console is handed over when the first client opens the primary node of the display: the layer tells
	 * the glue after each open of a DRM device node (watch_add), the glue looks at the minor.  primary_minor is
	 * the minor of the primary node of the device that came up.
	 */
	int	(*watch_add)(void (*)(void *, dev_t), void *);
	void	(*watch_remove)(void *);
	int	(*primary_minor)(struct drm618_i915 *);
	void	(*say)(const char *, ...) __printflike(1, 2);
	/* the line that tells what came up (display version, outputs, mode); empty: nothing to say */
	void	(*describe)(struct drm618_i915 *, char *, size_t);
};
extern const struct drm618_i915_ops drm618_i915_default_ops;

struct drm618_i915 {
	const struct drm618_i915_ops	*g_ops;
	device_t			g_dev, g_parent;
	struct pci_attach_args		g_pa;
	struct pci_dev			*g_pdev;
	struct pci_driver		*g_drv;
	const struct pci_device_id	*g_ent;
	enum drm618_i915_stage		g_stage;	/* the last stage that was done */
	bool				g_pdev_up, g_probed, g_pmf, g_keep_console, g_screen_taken, g_watching;
	bool				g_check_only;	/* stop before the probe */
	int				g_minor;	/* the primary minor of the display, once it is up */
	unsigned			g_misses0, g_refusals0;
	unsigned			g_inject;	/* inject_probe_failure, for the report; 0: none */
	bool				(*g_shutdown)(device_t, int);	/* the power handler's shutdown (the module's: it knows the softc) */
};

/*
 * The order of the work, with no register of the device touched before the probe (linux_pci_dev_init measures the BARs): the layer's pci_dev, the DMA tags, then
 * the checks (g_ops->check), then the probe of the registered driver, then the power handler, then the console is handed over.  A failure
 * undoes what was done, writes the block of diagnostics (stage, error, refusals, firmware misses) and returns the error
 * (a Linux errno, negative); success writes one line.
 */
int	drm618_i915_attach(struct drm618_i915 *);

/* The full remove path, in the reverse order; the glue is as it was before the attach. */
void	drm618_i915_detach(struct drm618_i915 *);

/* the normal shutdown of the driver (not a sleep) */
void	drm618_i915_shutdown(struct drm618_i915 *);

/* The power handler: sleep is not implemented, the answer is a refusal with one record. */
bool	drm618_i915_suspend(device_t, const pmf_qual_t *);

/* the one line of a successful attach, from what the caller found out */
void	drm618_i915_format_summary(char *, size_t, unsigned ver_x100, unsigned noutputs, const char *outputs,
	    unsigned hdisplay, unsigned vdisplay, unsigned vrefresh);

#endif	/* _DRM618_I915_GLUE_H_ */
