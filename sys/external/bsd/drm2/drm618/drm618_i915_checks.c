/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation, see drm618_i915_checks.h for the sources that were read; the GPL original was not read.
 *
 * Why before the probe.  The probe of the driver writes to the device from its first steps, and a failure in the middle
 * leaves the display as it is then.  What can be known without a write is asked first, and a device that will not do
 * stays with the console as the firmware left it.
 *
 * The stolen memory.  The firmware takes a piece of memory for the graphics at boot, hides it from the memory map
 * and puts its framebuffer there.  Linux finds the piece in an early quirk and the driver reads
 * intel_graphics_stolen_res.  Without it the driver cannot tell what backs the framebuffer of the firmware, gives up on
 * it and turns the plane off: the console is gone at the probe (intel_find_initial_plane_obj).  From graphics version 11
 * the registers of the device itself have it: the size in GGC (bits 15:8), the base in BSM (64 bits at 0xc0).
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/device.h>
#include <sys/endian.h>
#include <sys/systm.h>

#include <dev/pci/pcireg.h>
#include <dev/pci/pcivar.h>

#include <linux/err.h>
#include <linux/ioport.h>
#include <linux/pci.h>

#include <drm/intel/i915_drm.h>

#include "i915_drv.h"
#include "intel_pci_config.h"

#include <drm618_i915_checks.h>
#include <drm618_i915_glue.h>
#include <drm618_page.h>

#if defined(__x86_64__)
#include <machine/vmparam.h>
#include <x86/machdep.h>
#include <dev/acpi/acpivar.h>
#endif

#define	MB(n)			((uint64_t)(n) << 20)

/* ---- the judgement: nothing is read here ------------------------------------------------------ */

const char *
drm618_i915_stolen(const struct drm618_i915_facts *f, struct drm618_i915_stolen *s)
{
	unsigned gms = (f->f_ggc >> BDW_GMCH_GMS_SHIFT) & BDW_GMCH_GMS_MASK;
	uint64_t base = f->f_bsm & ~(MB(1) - 1);
	uint64_t size;

	s->s_start = s->s_size = 0;
	if (f->f_dgfx || f->f_ver < 1100 || f->f_ver >= 1270)
		return NULL;
	/* 32 MB steps, from 0xf0 4 MB steps */
	size = gms < 0xf0 ? MB(32) * gms : MB(4) * (gms - 0xf0 + 1);
	if (size == 0)
		return NULL;			/* the firmware kept none */
	if (base == 0)
		return "the stolen memory has a size and no base";
	if (base + size < base || base + size > ((uint64_t)1 << 39))
		return "the stolen memory lies above what the device reaches";
	if (f->f_is_ram(base, base + size))
		return "the stolen memory overlaps memory that the kernel uses";
	s->s_start = base;
	s->s_size = size;
	return NULL;
}

unsigned
drm618_i915_facts_check(const struct drm618_i915_facts *f, void (*say)(const char *, ...) __printflike(1, 2),
    struct drm618_i915_stolen *s)
{
	const char *why;
	unsigned n = 0;

#define	REFUSE(...) do {						\
	say("i915drm618: not probed: " __VA_ARGS__);			\
	n++;								\
} while (0)

	s->s_start = s->s_size = 0;
	if (f->f_dgfx)
		REFUSE("a discrete card: its local memory is not set up here\n");
	else if (f->f_ver < 1100)
		REFUSE("graphics version %u.%02u is not set up here (11 and later are)\n", f->f_ver / 100, f->f_ver % 100);
	if ((f->f_command & PCI_COMMAND_MEM_ENABLE) == 0)
		REFUSE("the memory of the function is not decoded (command %#x)\n", f->f_command & 0xffff);
	if (f->f_dstate > 0)
		REFUSE("the function is in the power state D%d\n", f->f_dstate);
	/* 2 MB or more of registers, the GTT in the upper half: 16 MB on every version that is let through */
	if (f->f_mmio == 0 || f->f_mmio_size < MB(16))
		REFUSE("BAR 0 at %#jx, size %#jx: not the registers and the GTT\n", (uintmax_t)f->f_mmio,
		    (uintmax_t)f->f_mmio_size);
	if (f->f_ver < 1270) {
		if (f->f_aperture == 0 || f->f_aperture_size == 0)
			REFUSE("BAR 2 at %#jx, size %#jx: no aperture\n", (uintmax_t)f->f_aperture,
			    (uintmax_t)f->f_aperture_size);
		if (((f->f_ggc >> BDW_GMCH_GGMS_SHIFT) & BDW_GMCH_GGMS_MASK) == 0)
			REFUSE("the firmware kept no memory for the GTT (GGC 0x%04x)\n", f->f_ggc);
	}
	if (f->f_asls == 0)
		REFUSE("no opregion: the panel and the outputs would be guessed\n");
	else if (!f->f_opregion)
		REFUSE("no opregion signature at %#x\n", f->f_asls);
	if (f->f_iommu > 0)
		REFUSE("the IOMMU translates the DMA of the device or keeps it from memory, and no driver here sets it up\n");
	why = drm618_i915_stolen(f, s);
	if (why != NULL)
		REFUSE("%s (GGC 0x%04x, BSM %#jx)\n", why, f->f_ggc, (uintmax_t)f->f_bsm);
#undef	REFUSE
	return n;
}

#define	DMAR_HEADER	48	/* the ACPI header, the address width, the flags, 10 reserved */
#define	DRHD_HEADER	16
#define	DRHD_ALL	0x01	/* flags: the rest of the segment */
#define	SCOPE_ENDPOINT	1

/* does the list of device scopes [p, e) name the endpoint (bus 0, dev, fn) */
static bool
scope_names(const uint8_t *p, const uint8_t *e, unsigned dev, unsigned fn)
{

	while (e - p >= 6) {
		unsigned l = p[1];

		if (l < 6 || l > (size_t)(e - p))
			return false;
		/* type, length, two reserved, the enumeration id, the start bus; then pairs of device and function */
		if (p[0] == SCOPE_ENDPOINT && l == 8 && p[5] == 0 && p[6] == dev && p[7] == fn)
			return true;
		p += l;
	}
	return false;
}

bool
drm618_i915_dmar_unit(const void *table, size_t len, unsigned segment, unsigned dev, unsigned fn, uint64_t *base)
{
	const uint8_t *t = table, *p, *e = t + len;
	bool all = false;

	if (len < DMAR_HEADER || memcmp(t, "DMAR", 4) != 0)
		return false;
	for (p = t + DMAR_HEADER; e - p >= 4;) {
		unsigned type = le16dec(p), l = le16dec(p + 2);

		if (l < 4 || l > (size_t)(e - p))
			return false;
		if (type == 0 && l >= DRHD_HEADER && le16dec(p + 6) == segment) {
			if (scope_names(p + DRHD_HEADER, p + l, dev, fn)) {
				*base = le64dec(p + 8);
				return true;
			}
			if (p[4] & DRHD_ALL) {
				*base = le64dec(p + 8);
				all = true;
			}
		}
		p += l;
	}
	return all;
}

/* ---- the reading ------------------------------------------------------------------------------ */

#if defined(__x86_64__)

static bool
is_ram(uint64_t start, uint64_t end)
{
	int i;

	for (i = 0; i < mem_cluster_cnt; i++)
		if (start < mem_clusters[i].start + mem_clusters[i].size && mem_clusters[i].start < end)
			return true;
	return false;
}

#define	VTD_GSTS	0x1c		/* the global status register */
#define	VTD_GSTS_TES	0x80000000U	/* the translation is enabled */
#define	VTD_PMEN	0x64		/* the protected memory register */
#define	VTD_PMEN_EPM	0x80000000U	/* the protection is asked for */
#define	VTD_PMEN_PRS	0x00000001U	/* the protection is on */

/* does the unit of the function translate its DMA or keep it from memory: 1, 0, or -1 when no unit is known or it does not answer */
static int
iommu_state(const struct pci_attach_args *pa)
{
	ACPI_TABLE_HEADER *h;
	uint64_t base;
	uint32_t gsts, pmen;
	char *va;
	bool found;

	if (acpi_softc == NULL || ACPI_FAILURE(AcpiGetTable(ACPI_SIG_DMAR, 1, &h)))
		return -1;
	/* a display on the root bus: the only place of an integrated one */
	found = pa->pa_bus == 0 && drm618_i915_dmar_unit(h, h->Length, pci_get_segment(pa->pa_pc), pa->pa_device,
	    pa->pa_function, &base) && base != 0;
	AcpiPutTable(h);
	if (!found)
		return -1;
	va = ioremap(base, PAGE_SIZE);
	if (va == NULL)
		return -1;
	gsts = *(volatile uint32_t *)(va + VTD_GSTS);
	pmen = *(volatile uint32_t *)(va + VTD_PMEN);
	iounmap(va);
	if (gsts == 0xffffffffU)
		return -1;
	return (gsts & VTD_GSTS_TES) != 0 || (pmen & (VTD_PMEN_EPM | VTD_PMEN_PRS)) != 0;
}

static bool
opregion_there(uint32_t asls)
{
	char sig[16];
	char *va;

	if (asls == 0 || asls == 0xffffffffU)	/* none, or the device does not answer */
		return false;
	va = memremap(asls, sizeof(sig), MEMREMAP_WB);
	if (va == NULL)
		return false;
	memcpy(sig, va, sizeof(sig));
	memunmap(va);
	return memcmp(sig, "IntelGraphicsMem", sizeof(sig)) == 0;
}

bool
drm618_i915_facts_read(struct drm618_i915 *g, struct drm618_i915_facts *f)
{
	const struct intel_device_info *info = (const void *)g->g_ent->driver_data;
	const struct pci_attach_args *pa = &g->g_pa;
	pcireg_t lo, hi, state;

	memset(f, 0, sizeof(*f));
	f->f_ver = 100 * info->__runtime.graphics.ip.ver + info->__runtime.graphics.ip.rel;
	f->f_dgfx = info->is_dgfx;
	f->f_command = pci_conf_read(pa->pa_pc, pa->pa_tag, PCI_COMMAND_STATUS_REG);
	f->f_dstate = -1;
	if (pci_get_powerstate(pa->pa_pc, pa->pa_tag, &state) == 0)
		f->f_dstate = state;
	f->f_mmio = pci_resource_start(g->g_pdev, 0);
	f->f_mmio_size = pci_resource_len(g->g_pdev, 0);
	f->f_aperture = pci_resource_start(g->g_pdev, 2);
	f->f_aperture_size = pci_resource_len(g->g_pdev, 2);
	f->f_ggc = pci_conf_read(pa->pa_pc, pa->pa_tag, SNB_GMCH_CTRL) & 0xffff;
	lo = pci_conf_read(pa->pa_pc, pa->pa_tag, INTEL_GEN11_BSM_DW0);
	hi = pci_conf_read(pa->pa_pc, pa->pa_tag, INTEL_GEN11_BSM_DW1);
	f->f_bsm = (uint64_t)hi << 32 | lo;
	f->f_asls = pci_conf_read(pa->pa_pc, pa->pa_tag, ASLS);
	f->f_opregion = opregion_there(f->f_asls);
	f->f_iommu = iommu_state(pa);
	f->f_is_ram = is_ram;
	return true;
}

#else

bool
drm618_i915_facts_read(struct drm618_i915 *g __unused, struct drm618_i915_facts *f __unused)
{

	return false;
}

#endif

int
drm618_i915_checks(struct drm618_i915 *g)
{
	struct drm618_i915_facts f;
	struct drm618_i915_stolen s;

	intel_graphics_stolen_res = DEFINE_RES_MEM(0, 0);
	if (g->g_ent->driver_data == 0)
		return 0;		/* the probe of the i915 driver refuses it; a stand-in takes it */
	if (!drm618_i915_facts_read(g, &f)) {
		g->g_ops->say("i915drm618: not probed: the checks of the device are not written for this architecture\n");
		return -ENODEV;
	}
	g->g_ops->say("i915drm618: graphics version %u.%02u, GGC 0x%04x, BSM %#jx, opregion %#x, IOMMU %s\n",
	    f.f_ver / 100, f.f_ver % 100, f.f_ggc, (uintmax_t)f.f_bsm, f.f_asls,
	    f.f_iommu < 0 ? "not known" : f.f_iommu != 0 ? "in the way" : "not in the way");
	if (drm618_i915_facts_check(&f, g->g_ops->say, &s) != 0)
		return -ENODEV;
	if (s.s_size == 0 && f.f_ver < 1270)
		g->g_ops->say("i915drm618: no stolen memory: the driver will turn off the screen of the firmware\n");
	if (s.s_size != 0) {
		intel_graphics_stolen_res = DEFINE_RES_MEM(s.s_start, s.s_size);
		g->g_ops->say("i915drm618: stolen memory: %ju MB at %#jx\n", (uintmax_t)(s.s_size >> 20), (uintmax_t)s.s_start);
	}
	return 0;
}
