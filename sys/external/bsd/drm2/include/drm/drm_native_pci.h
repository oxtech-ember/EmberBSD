/* Origin: EmberBSD; AI-assisted native DRM PCI identity. */
/* SPDX-License-Identifier: BSD-2-Clause */
/*-
 * Copyright (c) 2013 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Taylor R. Campbell.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */
#ifndef _DRM_NATIVE_PCI_H_
#define _DRM_NATIVE_PCI_H_

#include <sys/systm.h>
#include <dev/pci/pcivar.h>
#include <linux/pci.h>
#include <drm/drm_native_identity.h>

/* Copy the PCI attachment identity before DRM publishes the device. */
static inline void
drm_pci_native_identity(struct drm_native_pci_record *r,
    const struct pci_dev *pdev)
{
	const struct pci_attach_args *pa = &pdev->pd_pa;

	memset(r, 0, sizeof(*r));
	r->version = DRM_NATIVE_PCI_VERSION;
	r->length = sizeof(*r);
	r->flags = DRM_NATIVE_REVISION;
	r->bus_type = DRM_NATIVE_BUS_PCI;
	r->domain = pci_get_segment(pa->pa_pc);
	r->bus = pa->pa_bus;
	r->device = pa->pa_device;
	r->function = pa->pa_function;
	r->vendor = pdev->vendor;
	r->product = pdev->device;
	r->subvendor = pdev->subsystem_vendor;
	r->subproduct = pdev->subsystem_device;
	r->revision = pdev->revision;
}

#endif
