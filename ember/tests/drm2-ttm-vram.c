/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * A TTM driver of the Linux 6.18 core for tests of GEM mappings of VRAM
 * (drm618/ttm_bo_vm_bsd.c), loaded as the module ttmvram618.  Its VRAM is one
 * MiB of the frame buffer BAR of the QEMU device bochs-display (1234:1111,
 * BAR 0): memory of a PCI device, so the pages are unmanaged as those of a
 * graphics BAR.  The window starts 8 MiB into the BAR, past a frame buffer
 * that the firmware may have set up.  Buffers are dumb buffers; private
 * ioctls read and set the placement of one, and make the driver refuse io
 * reservations (as a driver does that has no room left in its BAR).  The client
 * is drm2-ttm-vram-client.c.
 *
 *	modload drmkms618 drmkms618_ttm, then modload ttmvram618
 *
 * Unload is refused while the device is open.  Unloading the core afterwards
 * takes the pv tracking of the BAR away again.  Not part of the module set.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/bus.h>
#include <sys/device.h>
#include <sys/module.h>
#include <sys/systm.h>

#include <dev/pci/pcireg.h>
#include <dev/pci/pcivar.h>

#include <linux/dma-resv.h>
#include <linux/mm.h>
#include <linux/slab.h>

#include <drm/drm_device.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_gem.h>
#include <drm/drm_gem_ttm_helper.h>
#include <drm/drm_ioctl.h>
#include <drm/drm_vma_manager.h>
#include <drm/ttm/ttm_bo.h>
#include <drm/ttm/ttm_device.h>
#include <drm/ttm/ttm_placement.h>
#include <drm/ttm/ttm_range_manager.h>
#include <drm/ttm/ttm_resource.h>
#include <drm/ttm/ttm_tt.h>

#include <drm618_file.h>

#include "drm2-ttm-vram.h"

/* The window of the BAR that is VRAM: small, so that a few buffers fill it. */
#define	TV_VRAM_OFFSET	((bus_size_t)8 << 20)
#define	TV_VRAM_PAGES	256

struct tv_softc {
	device_t		sc_dev;
	struct drm_device	*sc_drm;
	struct ttm_device	sc_bdev;
	paddr_t			sc_vram;	/* physical address of the window */
	bool			sc_no_io;	/* refuse io reservations */
};

struct tv_bo {
	struct ttm_buffer_object	bo;
};

static struct tv_softc *tv_sc;		/* the one device */
static int tv_attach_status;
static struct pci_attach_args tv_pa;

static const struct ttm_place tv_system_place = { .mem_type = TTM_PL_SYSTEM };
static const struct ttm_place tv_vram_place = { .mem_type = TTM_PL_VRAM };

/* ---- the TTM driver ---------------------------------------------------- */

static struct ttm_tt *
tv_tt_create(struct ttm_buffer_object *bo, uint32_t page_flags)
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
tv_tt_destroy(struct ttm_device *bdev __unused, struct ttm_tt *tt)
{

	ttm_tt_fini(tt);
	kfree(tt);
}

static void
tv_evict_flags(struct ttm_buffer_object *bo __unused,
    struct ttm_placement *placement)
{

	placement->num_placement = 1;
	placement->placement = &tv_system_place;
}

static int
tv_move(struct ttm_buffer_object *bo, bool evict __unused,
    struct ttm_operation_ctx *ctx, struct ttm_resource *new_mem,
    struct ttm_place *hop __unused)
{
	struct ttm_resource *old = bo->resource;

	if (old == NULL ||
	    (old->mem_type == TTM_PL_SYSTEM && bo->ttm == NULL)) {
		ttm_bo_move_null(bo, new_mem);
		return 0;
	}
	return ttm_bo_move_memcpy(bo, ctx, new_mem);
}

static int
tv_io_mem_reserve(struct ttm_device *bdev, struct ttm_resource *mem)
{
	struct tv_softc *sc = container_of(bdev, struct tv_softc, sc_bdev);

	if (mem->mem_type == TTM_PL_VRAM) {
		if (sc->sc_no_io)
			return -ENOSPC;
		mem->bus.offset = sc->sc_vram +
		    ((paddr_t)mem->start << PAGE_SHIFT);
		mem->bus.is_iomem = true;
		mem->bus.caching = ttm_write_combined;
	}
	return 0;
}

static const struct ttm_device_funcs tv_ttm_funcs = {
	.ttm_tt_create = tv_tt_create,
	.ttm_tt_destroy = tv_tt_destroy,
	.evict_flags = tv_evict_flags,
	.eviction_valuable = ttm_bo_eviction_valuable,
	.move = tv_move,
	.io_mem_reserve = tv_io_mem_reserve,
};

/* ---- the GEM objects --------------------------------------------------- */

static struct ttm_buffer_object *
tv_of_gem(struct drm_gem_object *gem)
{

	return container_of(gem, struct ttm_buffer_object, base);
}

static vm_fault_t
tv_fault(struct vm_fault *vmf)
{
	struct ttm_buffer_object *bo = tv_of_gem(vmf->vma->vm_private_data);
	vm_fault_t ret;

	ret = ttm_bo_vm_reserve(bo, vmf);
	if (ret)
		return ret;
	ret = ttm_bo_vm_fault_reserved(vmf,
	    vm_get_page_prot(vmf->vma->vm_flags), 1);
	dma_resv_unlock(bo->base.resv);
	return ret;
}

static const struct vm_operations_struct tv_vm_ops = {
	.fault = tv_fault,
	.open = ttm_bo_vm_open,
	.close = ttm_bo_vm_close,
};

static void
tv_gem_free(struct drm_gem_object *gem)
{

	ttm_bo_put(tv_of_gem(gem));
}

static const struct drm_gem_object_funcs tv_gem_funcs = {
	.free = tv_gem_free,
	.mmap = drm_gem_ttm_mmap,
	.vm_ops = &tv_vm_ops,
};

static void
tv_bo_destroy(struct ttm_buffer_object *bo)
{
	struct tv_bo *b = container_of(bo, struct tv_bo, bo);

	drm_gem_object_release(&bo->base);
	kfree(b);
}

static int
tv_dumb_create(struct drm_file *file, struct drm_device *dev,
    struct drm_mode_create_dumb *args)
{
	struct ttm_placement pl = {
		.num_placement = 1,
		.placement = &tv_vram_place,
	};
	struct tv_bo *b;
	uint64_t size;
	int ret;

	args->pitch = args->width * DIV_ROUND_UP(args->bpp, 8);
	size = PAGE_ALIGN((uint64_t)args->pitch * args->height);
	if (size == 0 || size > ((uint64_t)TV_VRAM_PAGES << PAGE_SHIFT))
		return -EINVAL;
	b = kzalloc(sizeof(*b), GFP_KERNEL);
	if (b == NULL)
		return -ENOMEM;
	b->bo.base.funcs = &tv_gem_funcs;
	drm_gem_private_object_init(dev, &b->bo.base, size);
	/* a failure has called tv_bo_destroy */
	ret = ttm_bo_init_validate(&tv_sc->sc_bdev, &b->bo,
	    ttm_bo_type_device, &pl, 0, true, NULL, NULL, tv_bo_destroy);
	if (ret)
		return ret;
	ret = drm_gem_handle_create(file, &b->bo.base, &args->handle);
	drm_gem_object_put(&b->bo.base);
	args->size = size;
	return ret;
}

static int
tv_place_ioctl(struct drm_device *dev __unused, void *data,
    struct drm_file *file)
{
	struct drm_ttmvram_place *arg = data;
	struct drm_gem_object *gem = drm_gem_object_lookup(file, arg->handle);
	struct ttm_buffer_object *bo;

	if (gem == NULL)
		return -ENOENT;
	bo = tv_of_gem(gem);
	dma_resv_lock(gem->resv, NULL);
	arg->domain = bo->resource->mem_type;
	dma_resv_unlock(gem->resv);
	drm_gem_object_put(gem);
	return 0;
}

static int
tv_move_ioctl(struct drm_device *dev __unused, void *data,
    struct drm_file *file)
{
	struct drm_ttmvram_place *arg = data;
	struct ttm_operation_ctx ctx = { true, false };
	struct ttm_placement pl = { .num_placement = 1 };
	struct drm_gem_object *gem;
	struct ttm_buffer_object *bo;
	int ret;

	if (arg->domain == TTMVRAM_SYSTEM)
		pl.placement = &tv_system_place;
	else if (arg->domain == TTMVRAM_VRAM)
		pl.placement = &tv_vram_place;
	else
		return -EINVAL;
	gem = drm_gem_object_lookup(file, arg->handle);
	if (gem == NULL)
		return -ENOENT;
	bo = tv_of_gem(gem);
	ret = ttm_bo_reserve(bo, true, false, NULL);
	if (ret == 0) {
		ret = ttm_bo_validate(bo, &pl, &ctx);
		ttm_bo_unreserve(bo);
	}
	drm_gem_object_put(gem);
	return ret;
}

static int
tv_no_io_ioctl(struct drm_device *dev __unused, void *data,
    struct drm_file *file __unused)
{

	tv_sc->sc_no_io = *(uint32_t *)data != 0;
	return 0;
}

static const struct drm_ioctl_desc tv_ioctls[] = {
	DRM_IOCTL_DEF_DRV(TTMVRAM_PLACE, tv_place_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(TTMVRAM_MOVE, tv_move_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(TTMVRAM_NO_IO, tv_no_io_ioctl, DRM_RENDER_ALLOW),
};

DEFINE_DRM_GEM_FOPS(tv_fops);

static const struct drm_driver tv_driver = {
	.driver_features = DRIVER_GEM,
	.fops = &tv_fops,
	.ioctls = tv_ioctls,
	.num_ioctls = ARRAY_SIZE(tv_ioctls),
	.dumb_create = tv_dumb_create,
	.dumb_map_offset = drm_gem_ttm_dumb_map_offset,
	.name = __UNCONST(TTMVRAM_NAME),
	.desc = __UNCONST("TTM VRAM test"),
	.major = 1,
};

/* ---- autoconfiguration ------------------------------------------------- */

static int
tv_find(const struct pci_attach_args *pa)
{

	/* class "other display": not the VGA of the console */
	return PCI_VENDOR(pa->pa_id) == 0x1234 &&
	    PCI_PRODUCT(pa->pa_id) == 0x1111 &&
	    PCI_CLASS(pa->pa_class) == PCI_CLASS_DISPLAY &&
	    PCI_SUBCLASS(pa->pa_class) == PCI_SUBCLASS_DISPLAY_MISC;
}

static int
tv_setup(struct tv_softc *sc)
{
	pci_chipset_tag_t pc = tv_pa.pa_pc;
	pcireg_t type, csr;
	bus_addr_t base;
	bus_size_t size;
	struct drm_device *dev;
	int reg = PCI_BAR0, ret;

	type = pci_mapreg_type(pc, tv_pa.pa_tag, reg);
	if (pci_mapreg_info(pc, tv_pa.pa_tag, reg, type, &base, &size, NULL) ||
	    base == 0 ||
	    size < TV_VRAM_OFFSET + ((bus_size_t)TV_VRAM_PAGES << PAGE_SHIFT))
		return ENXIO;
	csr = pci_conf_read(pc, tv_pa.pa_tag, PCI_COMMAND_STATUS_REG);
	pci_conf_write(pc, tv_pa.pa_tag, PCI_COMMAND_STATUS_REG,
	    csr | PCI_COMMAND_MEM_ENABLE);
	sc->sc_vram = base + TV_VRAM_OFFSET;

	ret = drm618_aperture_register(base, size);
	if (ret)
		return -ret;
	dev = drm_dev_alloc(&tv_driver, sc->sc_dev);
	if (IS_ERR(dev))
		return -PTR_ERR(dev);
	ret = ttm_device_init(&sc->sc_bdev, &tv_ttm_funcs, NULL,
	    dev->anon_inode->i_mapping, dev->vma_offset_manager, false, false);
	if (ret)
		goto put;
	ret = ttm_range_man_init(&sc->sc_bdev, TTM_PL_VRAM, false,
	    TV_VRAM_PAGES);
	if (ret)
		goto fini;
	sc->sc_drm = dev;
	tv_sc = sc;
	ret = drm_dev_register(dev, 0);
	if (ret == 0)
		return 0;
	tv_sc = NULL;
	ttm_range_man_fini(&sc->sc_bdev, TTM_PL_VRAM);
fini:
	ttm_device_fini(&sc->sc_bdev);
put:
	drm_dev_put(dev);
	return -ret;
}

static int
tv_match(device_t parent, cfdata_t cf, void *aux)
{

	return 1;
}

static void
tv_attach(device_t parent, device_t self, void *aux)
{
	struct tv_softc *sc = device_private(self);

	sc->sc_dev = self;
	aprint_naive("\n");
	aprint_normal(": TTM VRAM test\n");
	if (!pci_find_device(&tv_pa, tv_find))
		tv_attach_status = ENXIO;
	else
		tv_attach_status = tv_setup(sc);
	if (tv_attach_status)
		aprint_error_dev(self, "no device: %d\n", tv_attach_status);
	else
		aprint_normal_dev(self, "VRAM %d pages at %#jx\n",
		    TV_VRAM_PAGES, (uintmax_t)sc->sc_vram);
}

static int
tv_detach(device_t self, int flags __unused)
{
	struct tv_softc *sc = device_private(self);

	if (sc->sc_drm == NULL)
		return 0;
	/* an open file also holds every mapping */
	if (atomic_read(&sc->sc_drm->open_count) != 0)
		return EBUSY;
	drm_dev_unregister(sc->sc_drm);
	ttm_range_man_fini(&sc->sc_bdev, TTM_PL_VRAM);
	ttm_device_fini(&sc->sc_bdev);
	drm_dev_put(sc->sc_drm);
	tv_sc = NULL;
	return 0;
}

CFATTACH_DECL_NEW(ttmvram, sizeof(struct tv_softc), tv_match, tv_attach,
    tv_detach, NULL);
CFDRIVER_DECL(ttmvram, DV_DULL, NULL);

static struct cfdata tv_cfdata[] = {
	{
		.cf_name = "ttmvram",
		.cf_atname = "ttmvram",
		.cf_unit = 0,
		.cf_fstate = FSTATE_STAR,
	},
	{ NULL, NULL, 0, FSTATE_NOTFOUND, NULL, 0, NULL }
};

MODULE(MODULE_CLASS_DRIVER, ttmvram618, "drmkms618,drmkms618_ttm");

static int
ttmvram618_modcmd(modcmd_t cmd, void *arg)
{
	int error;

	switch (cmd) {
	case MODULE_CMD_INIT:
		error = config_cfdriver_attach(&ttmvram_cd);
		if (error)
			return error;
		error = config_cfattach_attach(ttmvram_cd.cd_name, &ttmvram_ca);
		if (error)
			goto fail;
		error = config_cfdata_attach(tv_cfdata, 1);
		if (error) {
			config_cfattach_detach(ttmvram_cd.cd_name, &ttmvram_ca);
			goto fail;
		}
		tv_attach_status = ENXIO;
		(void)config_attach_pseudo(tv_cfdata);
		if (tv_sc != NULL)
			return 0;
		error = tv_attach_status ? tv_attach_status : ENXIO;
		if (config_cfdata_detach(tv_cfdata) == 0) {
			config_cfattach_detach(ttmvram_cd.cd_name, &ttmvram_ca);
			goto fail;
		}
		return error;
	case MODULE_CMD_FINI:
		error = config_cfdata_detach(tv_cfdata);
		if (error)
			return error;
		config_cfattach_detach(ttmvram_cd.cd_name, &ttmvram_ca);
		config_cfdriver_detach(&ttmvram_cd);
		return 0;
	case MODULE_CMD_AUTOUNLOAD:
		return EBUSY;
	default:
		return ENOTTY;
	}
fail:
	config_cfdriver_detach(&ttmvram_cd);
	return error;
}
