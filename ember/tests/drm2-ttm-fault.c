/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * A TTM driver of drmkms618 without hardware, to test page faults on a GEM
 * mapping of a TTM object (ttm_bo_vm_bsd.c and drm618_vma.c).  A buffer is in
 * system memory.  Its fault handler is the one of a real driver: reserve, then
 * ttm_bo_vm_fault_reserved.  The ioctls make the next fault wait: for a fence
 * or for the reservation.  Module ttmfault618, loaded by hand; it cannot be
 * unloaded.  The client is drm2-ttm-fault-client.c.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/device.h>
#include <sys/kernel.h>
#include <sys/module.h>
#include <sys/systm.h>

#include <linux/dma-fence.h>
#include <linux/dma-resv.h>
#include <linux/err.h>
#include <linux/mm.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/timer.h>

#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_gem.h>
#include <drm/drm_gem_ttm_helper.h>
#include <drm/drm_ioctl.h>
#include <drm/ttm/ttm_bo.h>
#include <drm/ttm/ttm_device.h>
#include <drm/ttm/ttm_placement.h>
#include <drm/ttm/ttm_tt.h>

#include "drm2-ttm-fault.h"

#define	TF_MAX_SIZE	(16u * 1024 * 1024)
#define	TF_MAX_MS	60000

struct tf_fence {
	struct dma_fence	base;
	spinlock_t		lock;
	struct timer_list	timer;
};

struct tf_softc {
	device_t		sc_dev;
	struct drm_device	*sc_drm;
	struct ttm_device	sc_bdev;
};

static struct tf_softc *tf_sc;
static int tf_attach_status;

/* ---- the fence ----------------------------------------------------------- */

static const char *
tf_fence_name(struct dma_fence *fence)
{

	return TTMFAULT_NAME;
}

static void
tf_fence_release(struct dma_fence *base)
{
	struct tf_fence *f = container_of(base, struct tf_fence, base);

	del_timer_sync(&f->timer);
	spin_lock_destroy(&f->lock);
	dma_fence_free(&f->base);
}

static const struct dma_fence_ops tf_fence_ops = {
	.get_driver_name = tf_fence_name,
	.get_timeline_name = tf_fence_name,
	.release = tf_fence_release,
};

static void
tf_fence_expire(struct timer_list *t)
{
	struct tf_fence *f = from_timer(f, t, timer);

	dma_fence_signal(&f->base);
	dma_fence_put(&f->base);	/* the reference of the timer */
}

/* ---- the TTM driver ------------------------------------------------------ */

static struct ttm_tt *
tf_tt_create(struct ttm_buffer_object *bo, uint32_t page_flags)
{
	struct ttm_tt *tt = kzalloc(sizeof(*tt), GFP_KERNEL);

	if (tt == NULL)
		return NULL;
	if (ttm_tt_init(tt, bo, page_flags, ttm_cached, 0)) {
		kfree(tt);
		return NULL;
	}
	return tt;
}

static void
tf_tt_destroy(struct ttm_device *bdev, struct ttm_tt *tt)
{

	ttm_tt_fini(tt);
	kfree(tt);
}

static const struct ttm_place tf_sys_place = { .mem_type = TTM_PL_SYSTEM };

static void
tf_evict_flags(struct ttm_buffer_object *bo, struct ttm_placement *placement)
{

	placement->num_placement = 1;
	placement->placement = &tf_sys_place;
}

static int
tf_move(struct ttm_buffer_object *bo, bool evict,
    struct ttm_operation_ctx *ctx, struct ttm_resource *new_mem,
    struct ttm_place *hop)
{

	ttm_bo_move_null(bo, new_mem);
	return 0;
}

static const struct ttm_device_funcs tf_bo_funcs = {
	.ttm_tt_create = tf_tt_create,
	.ttm_tt_destroy = tf_tt_destroy,
	.evict_flags = tf_evict_flags,
	.eviction_valuable = ttm_bo_eviction_valuable,
	.move = tf_move,
};

/* ---- the GEM object ------------------------------------------------------ */

static void
tf_bo_destroy(struct ttm_buffer_object *bo)
{

	drm_gem_object_release(&bo->base);
	kfree(bo);
}

static void
tf_gem_free(struct drm_gem_object *gem)
{

	ttm_bo_put(container_of(gem, struct ttm_buffer_object, base));
}

static vm_fault_t
tf_fault(struct vm_fault *vmf)
{
	struct ttm_buffer_object *bo = vmf->vma->vm_private_data;
	vm_fault_t ret;

	ret = ttm_bo_vm_reserve(bo, vmf);
	if (ret)
		return ret;
	ret = ttm_bo_vm_fault_reserved(vmf,
	    vm_get_page_prot(vmf->vma->vm_flags), TTM_BO_VM_NUM_PREFAULT);
	dma_resv_unlock(bo->base.resv);
	return ret;
}

static const struct vm_operations_struct tf_vm_ops = {
	.fault = tf_fault,
	.open = ttm_bo_vm_open,
	.close = ttm_bo_vm_close,
};

static const struct drm_gem_object_funcs tf_gem_funcs = {
	.free = tf_gem_free,
	.mmap = drm_gem_ttm_mmap,
	.vm_ops = &tf_vm_ops,
};

/* ---- the ioctls ---------------------------------------------------------- */

static int
tf_create_ioctl(struct drm_device *dev, void *data, struct drm_file *file)
{
	struct drm_ttmfault_create *args = data;
	struct ttm_placement placement = {
		.num_placement = 1,
		.placement = &tf_sys_place,
	};
	struct ttm_buffer_object *bo;
	int error;

	if (args->size == 0 || args->size > TF_MAX_SIZE ||
	    (args->size & (PAGE_SIZE - 1)) != 0)
		return -EINVAL;
	bo = kzalloc(sizeof(*bo), GFP_KERNEL);
	if (bo == NULL)
		return -ENOMEM;
	drm_gem_private_object_init(dev, &bo->base, args->size);
	bo->base.funcs = &tf_gem_funcs;
	/* On failure the destroy callback has run. */
	error = ttm_bo_init_validate(&tf_sc->sc_bdev, bo, ttm_bo_type_device,
	    &placement, 0, false, NULL, NULL, tf_bo_destroy);
	if (error)
		return error;
	error = drm_gem_handle_create(file, &bo->base, &args->handle);
	if (error == 0)
		args->offset = drm_vma_node_offset_addr(&bo->base.vma_node);
	drm_gem_object_put(&bo->base);
	return error;
}

static int
tf_fence_ioctl(struct drm_device *dev, void *data, struct drm_file *file)
{
	struct drm_ttmfault_wait *args = data;
	struct drm_gem_object *gem;
	struct tf_fence *f;
	int error;

	if (args->ms > TF_MAX_MS)
		return -EINVAL;
	gem = drm_gem_object_lookup(file, args->handle);
	if (gem == NULL)
		return -ENOENT;
	f = kzalloc(sizeof(*f), GFP_KERNEL);
	if (f == NULL) {
		error = -ENOMEM;
		goto out;
	}
	spin_lock_init(&f->lock);
	dma_fence_init(&f->base, &tf_fence_ops, &f->lock,
	    dma_fence_context_alloc(1), 1);
	timer_setup(&f->timer, tf_fence_expire, 0);

	dma_resv_lock(gem->resv, NULL);
	error = dma_resv_reserve_fences(gem->resv, 1);
	if (error == 0) {
		dma_resv_add_fence(gem->resv, &f->base,
		    DMA_RESV_USAGE_KERNEL);
		ttm_bo_unmap_virtual(container_of(gem,
		    struct ttm_buffer_object, base));
		dma_fence_get(&f->base);
		mod_timer(&f->timer, jiffies + msecs_to_jiffies(args->ms));
	}
	dma_resv_unlock(gem->resv);
	dma_fence_put(&f->base);
out:
	drm_gem_object_put(gem);
	return error;
}

static int
tf_hold_ioctl(struct drm_device *dev, void *data, struct drm_file *file)
{
	struct drm_ttmfault_wait *args = data;
	struct drm_gem_object *gem;

	if (args->ms > TF_MAX_MS)
		return -EINVAL;
	gem = drm_gem_object_lookup(file, args->handle);
	if (gem == NULL)
		return -ENOENT;
	dma_resv_lock(gem->resv, NULL);
	ttm_bo_unmap_virtual(container_of(gem, struct ttm_buffer_object, base));
	kpause("ttmfhold", false, mstohz(args->ms) + 1, NULL);
	dma_resv_unlock(gem->resv);
	drm_gem_object_put(gem);
	return 0;
}

static const struct drm_ioctl_desc tf_ioctls[] = {
	DRM_IOCTL_DEF_DRV(TTMFAULT_CREATE, tf_create_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(TTMFAULT_FENCE, tf_fence_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(TTMFAULT_HOLD, tf_hold_ioctl, DRM_RENDER_ALLOW),
};

DEFINE_DRM_GEM_FOPS(tf_fops);

static const struct drm_driver tf_driver = {
	.driver_features	= DRIVER_GEM | DRIVER_RENDER,
	.ioctls			= tf_ioctls,
	.num_ioctls		= ARRAY_SIZE(tf_ioctls),
	.fops			= &tf_fops,
	.name			= __UNCONST(TTMFAULT_NAME),
	.desc			= __UNCONST("TTM page fault test"),
	.major			= 1,
};

/* ---- autoconf ------------------------------------------------------------ */

static int
tf_match(device_t parent, cfdata_t cf, void *aux)
{

	return 1;
}

static void
tf_attach(device_t parent, device_t self, void *aux)
{
	struct tf_softc *sc = device_private(self);
	struct drm_device *dev;
	int error;

	sc->sc_dev = self;
	aprint_naive("\n");
	aprint_normal(": TTM page fault test\n");
	dev = drm_dev_alloc(&tf_driver, self);
	if (IS_ERR(dev)) {
		error = PTR_ERR(dev);
		goto fail;
	}
	sc->sc_drm = dev;
	error = ttm_device_init(&sc->sc_bdev, &tf_bo_funcs, NULL,
	    dev->anon_inode->i_mapping, dev->vma_offset_manager, false, false);
	if (error)
		goto fail;
	tf_sc = sc;
	error = drm_dev_register(dev, 0);
	if (error)
		goto fail;
	tf_attach_status = 0;
	return;
fail:
	aprint_error_dev(self, "initialization failed: %d\n", error);
	tf_attach_status = -error;
}

CFATTACH_DECL_NEW(ttmfault, sizeof(struct tf_softc), tf_match, tf_attach,
    NULL, NULL);
CFDRIVER_DECL(ttmfault, DV_DULL, NULL);

static struct cfdata tf_cfdata[] = {
	{
		.cf_name = "ttmfault",
		.cf_atname = "ttmfault",
		.cf_unit = 0,
		.cf_fstate = FSTATE_STAR,
	},
	{ NULL, NULL, 0, FSTATE_NOTFOUND, NULL, 0, NULL }
};

/* ---- module -------------------------------------------------------------- */

MODULE(MODULE_CLASS_DRIVER, ttmfault618, "drmkms618,drmkms618_ttm");

static int
ttmfault618_modcmd(modcmd_t cmd, void *arg)
{
	int error;

	switch (cmd) {
	case MODULE_CMD_INIT:
		error = config_cfdriver_attach(&ttmfault_cd);
		if (error)
			return error;
		error = config_cfattach_attach(ttmfault_cd.cd_name,
		    &ttmfault_ca);
		if (error)
			return error;
		error = config_cfdata_attach(tf_cfdata, 1);
		if (error)
			return error;
		tf_attach_status = ENXIO;
		(void)config_attach_pseudo(tf_cfdata);
		return tf_attach_status;
	case MODULE_CMD_FINI:
		return EBUSY;
	default:
		return ENOTTY;
	}
}
