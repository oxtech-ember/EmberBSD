/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the calls in dist618/drm/i915 (i915_pci.c, i915_driver.c,
 * gem/i915_gem_stolen.c, intel_device_info.c); the GPL original was not read.
 *
 * The PCI side of the 6.18 layer that the autoconfiguration glue and the checks use:
 * the registry of pci_driver, the release of the memory regions a device claimed, the
 * unmap of pci_iomap_range.
 */
#ifndef _DRM618_PCI_H_
#define _DRM618_PCI_H_

#include <sys/stdbool.h>

struct device;
struct pci_attach_args;
struct pci_dev;
struct pci_driver;
struct pci_device_id;

/*
 * The registered driver whose table has an entry for the device (pci_match_id), and that
 * entry; NULL when none.  The first registered driver that matches wins.
 */
struct pci_driver *drm618_pci_find_driver(struct pci_dev *, const struct pci_device_id **);

/* Give back the regions that devm_request_mem_region gave the device (at its detach). */
void	drm618_release_mem_regions(struct device *);

/*
 * pci_resource_flags of the 6.18 core: the flags of Linux for the BAR (IORESOURCE_MEM or IORESOURCE_IO, with
 * IORESOURCE_UNSET when it has a size and no address; 0 when there is no BAR, and for the upper word of a 64 bit one).  The shared one answers the
 * bus_space flags of the mapping, which the 5.6 drivers read (amdgpu: BUS_SPACE_MAP_PREFETCHABLE).
 */
int	drm618_pci_resource_flags(struct pci_dev *, unsigned);

/* Does a saved memory BAR contain the x86 boot framebuffer? */
bool	drm618_pci_is_boot_display(struct pci_dev *);

/* Is the x86 boot framebuffer within the saved aperture of another PCI genfb? */
bool	drm618_pci_boot_display_is_other(const struct pci_attach_args *);

/* pci_iounmap for a mapping made by pci_iomap_range: the mapping is the layer's ioremap. */
void	drm618_pci_iounmap(struct pci_dev *, void *);

/*
 * The interrupt of a device: request_irq finds the device by the number that drm618_pci_irq gave it, and
 * the interrupt is established through these operations.  The ones the layer starts with talk to the PCI
 * code of the kernel (MSI of the device if it is enabled, else INTx, at IPL_DRM); the checks put others
 * in their place (drm618_irq_set_ops returns the previous ones, NULL puts the layer's back).
 */
struct drm618_irq_ops {
	int	(*establish)(struct pci_dev *, int (*)(void *), void *, const char *, void **);
	void	(*disestablish)(struct pci_dev *, void *);
};
const struct drm618_irq_ops *drm618_irq_set_ops(const struct drm618_irq_ops *);

int	drm618_pci_irq(struct pci_dev *);

/* Forget the number of a device (at its detach); the interrupts must be freed first. */
void	drm618_pci_irq_release(struct pci_dev *);

#endif	/* _DRM618_PCI_H_ */
