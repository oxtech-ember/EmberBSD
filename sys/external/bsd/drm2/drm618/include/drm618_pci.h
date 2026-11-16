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

struct device;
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

/* pci_iounmap for a mapping made by pci_iomap_range: the mapping is the layer's ioremap. */
void	drm618_pci_iounmap(struct pci_dev *, void *);

#endif	/* _DRM618_PCI_H_ */
