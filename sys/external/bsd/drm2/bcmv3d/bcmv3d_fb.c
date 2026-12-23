/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* AI-assisted text console on the native BCM2712 display. */
#include "opt_wsdisplay_bootfb.h"
#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/device.h>
#include <sys/errno.h>
#include <sys/systm.h>
#include <linux/mutex.h>
#include <drm/drm_client.h>
#include <linux/slab.h>
#include <linux/workqueue.h>
#include <dev/wscons/wsconsio.h>
#include <dev/wscons/wsdisplayvar.h>
#include <dev/rasops/rasops.h>
#include <dev/wscons/wsdisplay_vconsvar.h>
#include <dev/wscons/wsdisplay_bootfbvar.h>
#include <drm/drm_drv.h>
#include <drm/drm_fb_helper.h>
#include <drm/drm_framebuffer.h>
#include <drm/drmfb.h>
#include "bcmv3d_drv.h"
#include "bcmv3d_fb.h"
#include "bcmv3d_kms.h"
#include "bcmv3d_scanout.h"

struct bcmv3d_console {
	struct drm_fb_helper helper;
	struct drm_fb_helper_surface_size sizes;
	struct bcmv3d_device *sc;
	struct bcmv3d_bo *bo;
	struct drmfb_softc *fb;		/* set after the wsdisplay attached */
	struct work_struct restore;
	uint8_t *shown;			/* the frame on the screen at a panic */
	volatile unsigned int text;	/* the next restore draws the text */
};

static struct bcmv3d_console *
console_of(struct drmfb_softc *fb)
{

	return container_of(fb->sc_da.da_fb_helper, struct bcmv3d_console,
	    helper);
}

static int
console_probe(struct drm_fb_helper *helper,
    struct drm_fb_helper_surface_size *sizes)
{
	struct bcmv3d_console *c = container_of(helper, struct bcmv3d_console,
	    helper);
	struct bcmv3d_bo *bo;
	int error;

	if (sizes->surface_width != 1920 || sizes->surface_height != 1080)
		return -EINVAL;
	bo = bcmv3d_bo_alloc(c->sc, 1920 * 1080 * 4);
	if (IS_ERR(bo))
		return PTR_ERR(bo);
	error = bcmv3d_kms_console_fb(c->sc, bo, &helper->fb);
	if (error != 0) {
		drm_gem_object_put_unlocked(&bo->cma.base);
		return -error;
	}
	c->bo = bo;
	c->sizes = *sizes;
	return 0;
}

static const struct drm_fb_helper_funcs console_helper_funcs = {
	.fb_probe = console_probe
};

/* The DRM core refuses this commit while a master owns the display. */
static int
console_commit(struct bcmv3d_console *c)
{
	int ret;

	mutex_lock(&c->helper.lock);
	ret = drm_client_modeset_commit(&c->helper.client);
	mutex_unlock(&c->helper.lock);
	return ret == -EBUSY ? 0 : -ret;
}

static void
console_restore(struct work_struct *work)
{
	struct bcmv3d_console *c = container_of(work, struct bcmv3d_console,
	    restore);
	struct drmfb_softc *fb = atomic_load_acquire(&c->fb);
	int error;

	if (fb != NULL && atomic_swap_uint(&c->text, 0) != 0) {
		/* Replace the boot splash with the text of this session. */
		KERNEL_LOCK(1, NULL);
		genfb_restore_console(&fb->sc_genfb);
		KERNEL_UNLOCK_ONE(NULL);
	}
	error = console_commit(c);
	if (error != 0)
		aprint_error_dev(c->sc->dev, "console restore failed: %d\n",
		    error);
}

int
bcmv3d_console_master_set(struct drm_device *dev, struct drm_file *file,
    bool new_master)
{
	struct bcmv3d_device *sc = dev->dev_private;
	struct bcmv3d_console *c = atomic_load_acquire(&sc->console);
	struct drmfb_softc *fb = c == NULL ? NULL : atomic_load_acquire(&c->fb);

	/* The splash is over: a panic must be able to draw text. */
	if (fb != NULL && fb->sc_genfb.vd.active != NULL)
		SCREEN_ENABLE_DRAWING(fb->sc_genfb.vd.active);
	return 0;
}

void
bcmv3d_console_master_drop(struct drm_device *dev, struct drm_file *file)
{
	struct bcmv3d_device *sc = dev->dev_private;
	struct bcmv3d_console *c = atomic_load_acquire(&sc->console);

	if (c != NULL) {
		atomic_store_release(&c->text, 1);
		schedule_work(&c->restore);
	}
}

static bool
console_setmode(struct drmfb_softc *fb, int mode)
{

	if (mode == WSDISPLAYIO_MODE_EMUL)
		schedule_work(&console_of(fb)->restore);
	return true;
}

/*
 * No modeset is possible after a panic. Draw into the frame on the screen:
 * the shadow framebuffer keeps the text, only its copy target moves. The
 * redraw calls this again and finds the moved target.
 */
static void
console_damage(struct drmfb_softc *fb)
{
	struct bcmv3d_console *c = console_of(fb);
	struct vcons_screen *scr = fb->sc_genfb.vd.active;
	struct drm_gem_object *obj;
	uint8_t *own;

	if (__predict_true(panicstr == NULL) || scr == NULL)
		return;
	own = c->bo->cma.vaddr;
	if (c->shown == NULL) {
		obj = bcmv3d_scanout_panic_object(c->sc->scanout);
		if (obj != NULL)
			c->shown = bcmv3d_to_bo(obj)->cma.vaddr;
	}
	if (c->shown == NULL || c->shown == own ||
	    scr->scr_ri.ri_hworigbits != own)
		return;
	scr->scr_ri.ri_hwbits = c->shown + (scr->scr_ri.ri_hwbits - own);
	scr->scr_ri.ri_hworigbits = c->shown;
	vcons_redraw_screen(scr);
}

static paddr_t
console_mmapfb(struct drmfb_softc *fb, off_t offset, int prot)
{
	struct bcmv3d_bo *bo = console_of(fb)->bo;

	return bus_dmamem_mmap(bo->cma.dmat, bo->dmasegs, bo->nsegs, offset,
	    prot, BUS_DMA_PREFETCHABLE);
}

static int
console_ioctl(struct drmfb_softc *fb, unsigned long cmd, void *data, int flag,
    struct lwp *l)
{
	struct vcons_screen *scr = fb->sc_genfb.vd.active;
	struct wsdisplayio_fbinfo *info = data;
	int error;

	switch (cmd) {
	case WSDISPLAYIO_GTYPE:
		*(unsigned int *)data = WSDISPLAY_TYPE_GENFB;
		return 0;
	case WSDISPLAYIO_GET_BUSID:
		((struct wsdisplayio_bus_id *)data)->bus_type =
		    WSDISPLAYIO_BUS_SOC;
		return 0;
	case WSDISPLAYIO_GET_FBINFO:
		if (scr == NULL)
			return ENODEV;
		error = wsdisplayio_get_fbinfo(&scr->scr_ri, info);
		info->fbi_flags |= WSFB_VRAM_IS_RAM;
		return error;
	default:
		return EPASSTHROUGH;
	}
}

static const struct drmfb_params console_params = {
	.dp_damage = console_damage,
	.dp_setmode = console_setmode,
	.dp_mmapfb = console_mmapfb,
	.dp_ioctl = console_ioctl
};

static int
bcmv3dfb_match(device_t parent, cfdata_t cf, void *aux)
{

	return 1;
}

static void
bcmv3dfb_attach(device_t parent, device_t self, void *aux)
{

	aprint_naive("\n");
	aprint_normal(": text console on the native display\n");
	/* bcmv3d_console_attach() finishes, it can report an error. */
}

static bool
bcmv3dfb_shutdown(device_t self, int flags)
{

	return drmfb_shutdown(device_private(self), flags);
}

CFATTACH_DECL_NEW(bcmv3dfb, sizeof(struct drmfb_softc),
    bcmv3dfb_match, bcmv3dfb_attach, NULL, NULL);

int
bcmv3d_console_attach(struct bcmv3d_device *sc,
    struct wsdisplay_bootfb_lease *lease)
{
	struct bcmv3d_console *c;
	struct drmfb_attach_args da;
	device_t child;
	int count, error;

	KASSERT(KERNEL_LOCKED_P());
	if (sc->console != NULL)
		return EBUSY;
	c = kzalloc(sizeof(*c), GFP_KERNEL);
	if (c == NULL)
		return ENOMEM;
	c->sc = sc;
	INIT_WORK(&c->restore, console_restore);

	/* The first commit waits for the display interrupt. */
	KERNEL_UNLOCK_ALL(NULL, &count);
	drm_fb_helper_prepare(sc->drm, &c->helper, &console_helper_funcs);
	error = -drm_fb_helper_init(sc->drm, &c->helper, 1);
	if (error == 0) {
		bcmv3d_kms_console_force(sc, true);
		error = -drm_fb_helper_initial_config(&c->helper, 32);
		bcmv3d_kms_console_force(sc, false);
		if (error == 0 && c->helper.fb == NULL)
			error = ENODEV;
		if (error == 0)
			error = console_commit(c);
		if (error != 0)
			drm_fb_helper_fini(&c->helper);
	}
	KERNEL_LOCK(count, NULL);
	if (error != 0)
		goto fail;
	child = config_found(sc->dev, c, NULL, CFARGS(.iattr = "bcmv3dfbbus"));
	if (child == NULL) {
		drm_fb_helper_fini(&c->helper);
		error = ENXIO;
		goto fail;
	}

	/* From here the console objects stay until reboot. */
	atomic_store_release(&sc->console, c);
	error = wsdisplay_early_reopen(lease);
	if (error != 0)
		return error;
	prop_dictionary_set_bool(device_properties(sc->dev), "is_console", true);
	/* The buffer is not cached: scrolling must not read it. */
	prop_dictionary_set_bool(device_properties(child), "enable_shadowfb",
	    true);
	da = (struct drmfb_attach_args) {
		.da_dev = child,
		.da_fb_helper = &c->helper,
		.da_fb_sizes = &c->sizes,
		.da_fb_vaddr = c->bo->cma.vaddr,
		.da_fb_linebytes = 1920 * 4,
		.da_params = &console_params
	};
	error = drmfb_attach(device_private(child), &da);
	if (error != 0)
		return error;
	c->helper.fbdev = child;
	atomic_store_release(&c->fb, device_private(child));
	pmf_device_register1(child, NULL, NULL, bcmv3dfb_shutdown);
	return 0;
fail:
	if (c->helper.fb != NULL)
		drm_framebuffer_put(c->helper.fb);
	kfree(c);
	return error;
}
