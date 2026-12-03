/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: drm618_virtio.c of this tree (the registry of drivers), the calls in
 * dist618/drm/i915 (i915_pci.c, i915_driver.c, intel_device_info.c, display/intel_display_device.c,
 * gem/i915_gem_stolen.c, gt/intel_ggtt.c, i915_utils.c) and what they do with the results, the shared
 * linux_pci.c and linux_io_mapping.c of NetBSD (BSD); the GPL original was not read.
 *
 * The PCI side of the 6.18 layer:
 *
 *   - the registry of pci_driver: records the driver; the match with a device and the attach are
 *     the autoconfiguration glue's (drm618_pci_find_driver is its lookup).  Linux probes the devices that are
 *     there when a driver registers; here the autoconfiguration does that at attach time;
 *   - pci_enable_device and pci_disable_device: the counted enable of the shared layer (linux_pci_enable_device);
 *   - pci_iomap_range: a mapping of a piece of a memory BAR with the layer's ioremap (uncached), unmapped with
 *     pci_iounmap, which the layer's pci.h turns into drm618_pci_iounmap: the shared pci_iounmap unmaps the
 *     whole BAR it mapped itself;
 *   - io_mapping_init_wc: the shared window record of a physical range (x86 memory space);
 *   - pcie_find_root_port: the topmost bridge above the device, NULL for a device on the root bus (an integrated
 *     device has no root port);
 *   - device_iommu_mapped: false: this kernel has no IOMMU driver (no dmar, no amdvi: nothing in sys/arch/x86 or
 *     sys/dev defines one), the DMA tags of the PCI devices address memory directly;
 *   - devm_request_mem_region: a record of the regions that the devices of the layer claimed, to refuse an
 *     overlap between them.  It does not know the regions of other drivers or of the BARs that NetBSD
 *     placed (there is no resource tree): a conflict with those is not seen.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/bus.h>
#include <sys/device.h>
#include <sys/kmem.h>
#include <sys/mutex.h>
#include <sys/queue.h>
#include <sys/systm.h>

#include <dev/pci/pcireg.h>
#include <dev/pci/pcivar.h>

#include <drm618_page.h>
#include <drm618_pci.h>
#include <drm618_refused.h>
#include <drm618_statics.h>
#include <linux/errno.h>
#include <linux/io-mapping.h>
#include <linux/ioport.h>
#include <linux/mutex.h>
#include <linux/pci.h>
#include <i915drm618_compat.h>
#include <i915drm618_dev.h>

#if defined(__x86_64__) || defined(__i386__)
#include <dev/pci/genfb_pcivar.h>
#include <x86/bootinfo.h>
#include <x86/bus_defs.h>
#endif

DEFINE_MUTEX(drm618_pci_lock);

/* ---- the registry of drivers -------------------------------------------------- */

static struct pci_driver *pci_drivers[4];

int
pci_register_driver(struct pci_driver *drv)
{
	unsigned int i;
	int ret = -ENOSPC;

	mutex_lock(&drm618_pci_lock);
	for (i = 0; i < __arraycount(pci_drivers); i++) {
		if (pci_drivers[i] == drv) {
			ret = -EEXIST;
			break;
		}
		if (pci_drivers[i] == NULL) {
			pci_drivers[i] = drv;
			ret = 0;
			break;
		}
	}
	mutex_unlock(&drm618_pci_lock);
	if (ret != 0)
		printf("drm618: cannot register the PCI driver %s: %d\n", drv->name, ret);
	return ret;
}

void
pci_unregister_driver(struct pci_driver *drv)
{
	unsigned int i;

	mutex_lock(&drm618_pci_lock);
	for (i = 0; i < __arraycount(pci_drivers); i++)
		if (pci_drivers[i] == drv)
			pci_drivers[i] = NULL;
	mutex_unlock(&drm618_pci_lock);
}

struct pci_driver *
drm618_pci_find_driver(struct pci_dev *pdev, const struct pci_device_id **idp)
{
	struct pci_driver *found = NULL;
	const struct pci_device_id *id = NULL;
	unsigned int i;

	mutex_lock(&drm618_pci_lock);
	for (i = 0; i < __arraycount(pci_drivers) && found == NULL; i++) {
		if (pci_drivers[i] == NULL)
			continue;
		id = pci_match_id(pci_drivers[i]->id_table, pdev);
		if (id != NULL)
			found = pci_drivers[i];
	}
	mutex_unlock(&drm618_pci_lock);
	if (idp != NULL)
		*idp = found != NULL ? id : NULL;
	return found;
}

/* ---- enable, BARs, windows ------------------------------------------------------- */

int
pci_enable_device(struct pci_dev *pdev)
{

	return linux_pci_enable_device(pdev);
}

void
pci_disable_device(struct pci_dev *pdev)
{

	linux_pci_disable_device(pdev);
}

int
drm618_pci_resource_flags(struct pci_dev *pdev, unsigned bar)
{
	int flags;

	if (bar >= PCI_NUM_RESOURCES || pdev->pd_resources[bar].size == 0)
		return 0;
	/* the upper word of a 64 bit BAR: the shared layer reads it as a BAR of its own, Linux has none there */
	if (bar > 0 && PCI_MAPREG_TYPE(pdev->pd_resources[bar - 1].type) == PCI_MAPREG_TYPE_MEM &&
	    PCI_MAPREG_MEM_TYPE(pdev->pd_resources[bar - 1].type) == PCI_MAPREG_MEM_TYPE_64BIT &&
	    pdev->pd_resources[bar - 1].size != 0)
		return 0;
	flags = PCI_MAPREG_TYPE(pdev->pd_resources[bar].type) == PCI_MAPREG_TYPE_IO ? IORESOURCE_IO : IORESOURCE_MEM;
	if (pdev->pd_resources[bar].addr == 0)
		flags |= IORESOURCE_UNSET;
	return flags;
}

bool
drm618_pci_is_boot_display(struct pci_dev *pdev)
{
#if defined(__x86_64__) || defined(__i386__)
	const struct btinfo_framebuffer *fb;
	unsigned bar;

	if (pdev == NULL ||
	    PCI_CLASS(pdev->pd_pa.pa_class) != PCI_CLASS_DISPLAY)
		return false;
	fb = lookup_bootinfo(BTINFO_FRAMEBUFFER);
	if (fb == NULL || fb->physaddr == 0)
		return false;

	/* The PCI attachment has already sized the BARs. Use its snapshot. */
	for (bar = 0; bar < PCI_NUM_RESOURCES; bar++) {
		bus_addr_t base = pdev->pd_resources[bar].addr;
		bus_size_t size = pdev->pd_resources[bar].size;

		if ((drm618_pci_resource_flags(pdev, bar) &
		    (IORESOURCE_MEM | IORESOURCE_UNSET)) != IORESOURCE_MEM)
			continue;
		if (fb->physaddr >= base && fb->physaddr - base < size)
			return true;
	}
#else
	(void)pdev;
#endif
	return false;
}

bool
drm618_pci_boot_display_is_other(const struct pci_attach_args *pa)
{
#if defined(__x86_64__) || defined(__i386__)
	const struct btinfo_framebuffer *fb;
	enum bi_fb_owner owner;
	uint64_t length;
	deviter_t di;
	device_t d;
	bool match = false;

	if (pa == NULL || PCI_CLASS(pa->pa_class) != PCI_CLASS_DISPLAY)
		return false;
	fb = lookup_bootinfo(BTINFO_FRAMEBUFFER);
	if (fb == NULL || fb->physaddr == 0)
		return false;
	length = (uint64_t)fb->height * fb->stride;
	if (length == 0)
		return false;
	owner = btinfo_fb_pci_relation(fb, pci_get_segment(pa->pa_pc),
	    pa->pa_bus, pa->pa_device, pa->pa_function);
	if (owner == BI_FB_OWNER_MATCH || owner == BI_FB_OWNER_CONFLICT)
		return false;

	/* Verify the firmware owner or a different saved BAR aperture. */
	for (d = deviter_first(&di, 0); d != NULL; d = deviter_next(&di)) {
		const struct pci_genfb_softc *sc;
		device_t parent = device_parent(d);
		int bus, slot, function, i;

		if (parent == NULL || !device_is_a(d, "genfb") ||
		    !device_is_a(parent, "pci"))
			continue;
		sc = device_private(d);
		if (sc->sc_gen.sc_fbaddr == NULL ||
		    sc->sc_gen.sc_fboffset != fb->physaddr ||
		    sc->sc_gen.sc_fbsize < length)
			continue;
		pci_decompose_tag(sc->sc_pc, sc->sc_pcitag, &bus, &slot, &function);
		if (owner == BI_FB_OWNER_OTHER) {
			if (btinfo_fb_pci_relation(fb, pci_get_segment(sc->sc_pc),
			    bus, slot, function) != BI_FB_OWNER_MATCH) {
				match = false;
				break;
			}
			match = true;
			continue;
		}
		if (pci_get_segment(sc->sc_pc) == pci_get_segment(pa->pa_pc) &&
		    bus == pa->pa_bus && slot == pa->pa_device &&
		    function == pa->pa_function)
			continue;
		for (i = 0; i < sc->sc_ranges_used; i++) {
			const struct range *r = &sc->sc_ranges[i];

			if (fb->physaddr >= r->offset && length <= r->size &&
			    fb->physaddr - r->offset <= r->size - length) {
				match = true;
				break;
			}
		}
		if (match)
			break;
	}
	deviter_release(&di);
	return match;
#else
	(void)pa;
	return false;
#endif
}

void __iomem *
pci_iomap_range(struct pci_dev *pdev, int bar, unsigned long offset, unsigned long maxlen)
{
	bus_size_t size, len;
	void *va;

	if (bar < 0 || bar >= PCI_NUM_RESOURCES) {
		DRM618_REFUSE("no such BAR");
		return NULL;
	}
	if (PCI_MAPREG_TYPE(pdev->pd_resources[bar].type) != PCI_MAPREG_TYPE_MEM) {
		DRM618_REFUSE("an I/O BAR is not mapped as memory");
		return NULL;
	}
	size = pdev->pd_resources[bar].size;
	if (size == 0) {
		DRM618_REFUSE("the BAR has no size");
		return NULL;
	}
	if (offset >= size || (maxlen != 0 && maxlen > size - offset)) {
		DRM618_REFUSE("the range is outside the BAR");
		return NULL;
	}
	len = maxlen != 0 ? maxlen : size - offset;
	va = drm618_ioremap(pdev->pd_resources[bar].addr + offset, len, PMAP_NOCACHE);
	if (va == NULL)
		DRM618_REFUSE("no address space for the mapping");
	return va;
}

void
drm618_pci_iounmap(struct pci_dev *pdev __unused, void *va)
{

	drm618_iounmap(va);
}

struct io_mapping *
io_mapping_init_wc(struct io_mapping *iomap, resource_size_t base, unsigned long size)
{

	if (size == 0 || (size & (PAGE_SIZE - 1)) != 0) {
		DRM618_REFUSE("a window of an io mapping is a whole number of pages");
		return NULL;
	}
#if defined(__x86_64__) || defined(__i386__)
	if (!bus_space_io_mapping_init_wc(x86_bus_space_mem, iomap, base, size)) {
		DRM618_REFUSE("the range cannot be mapped");
		return NULL;
	}
	return iomap;
#else
	DRM618_REFUSE("no memory space tag on this architecture");
	return NULL;
#endif
}

/* ---- the root port, the IOMMU --------------------------------------------------------- */

struct pci_dev *
pcie_find_root_port(struct pci_dev *pdev)
{
	struct pci_dev *top = pdev;

	while (top != NULL && top->bus != NULL && top->bus->self != NULL)
		top = top->bus->self;
	return top == pdev ? NULL : top;
}

bool
device_iommu_mapped(struct device *dev __unused)
{

	return false;
}

/* ---- regions claimed by devices ----------------------------------------------------- */

struct mem_claim {
	LIST_ENTRY(mem_claim)	link;
	struct device		*dev;
	struct resource		res;
};

static LIST_HEAD(, mem_claim) mem_claims = LIST_HEAD_INITIALIZER(mem_claims);

struct resource *
devm_request_mem_region(struct device *dev, resource_size_t start, resource_size_t n, const char *name)
{
	struct mem_claim *c, *o;
	resource_size_t end = start + n - 1;

	if (n == 0 || end < start) {
		DRM618_REFUSE("an empty region, or one that wraps");
		return NULL;
	}
	c = kmem_zalloc(sizeof(*c), KM_SLEEP);
	c->dev = dev;
	c->res.start = start;
	c->res.end = end;
	c->res.name = name;
	c->res.flags = IORESOURCE_MEM;
	mutex_lock(&drm618_pci_lock);
	LIST_FOREACH(o, &mem_claims, link) {
		if (start <= o->res.end && o->res.start <= end) {
			mutex_unlock(&drm618_pci_lock);
			printf("drm618: region %#jx-%#jx (%s) conflicts with %#jx-%#jx (%s)\n",
			    (uintmax_t)start, (uintmax_t)end, name != NULL ? name : "?",
			    (uintmax_t)o->res.start, (uintmax_t)o->res.end,
			    o->res.name != NULL ? o->res.name : "?");
			kmem_free(c, sizeof(*c));
			return NULL;
		}
	}
	LIST_INSERT_HEAD(&mem_claims, c, link);
	mutex_unlock(&drm618_pci_lock);
	return &c->res;
}

void
drm618_release_mem_regions(struct device *dev)
{
	struct mem_claim *c, *next;
	LIST_HEAD(, mem_claim) gone = LIST_HEAD_INITIALIZER(gone);

	mutex_lock(&drm618_pci_lock);
	LIST_FOREACH_SAFE(c, &mem_claims, link, next) {
		if (c->dev == dev) {
			LIST_REMOVE(c, link);
			LIST_INSERT_HEAD(&gone, c, link);
		}
	}
	mutex_unlock(&drm618_pci_lock);
	while ((c = LIST_FIRST(&gone)) != NULL) {
		LIST_REMOVE(c, link);
		kmem_free(c, sizeof(*c));
	}
}
