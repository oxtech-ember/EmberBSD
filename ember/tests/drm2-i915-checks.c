/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Kernel-side checks of drm618/drm618_i915_checks.c: the stolen memory of graphics version 11 to 12.10, the reasons that
 * keep a device from the probe, the remapping unit of a DMAR table.  The numbers of the first case are those of a real
 * laptop (Raptor Lake, 8086:a788).
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/endian.h>
#include <sys/systm.h>

#include <dev/pci/pcireg.h>
#include <dev/pci/pcivar.h>

#include <linux/err.h>
#include <linux/ioport.h>
#include <linux/pci.h>

#include <drm/intel/i915_drm.h>

#include <drm618_i915_checks.h>
#include <drm618_i915_glue.h>

static int t_run, t_fail;

#define	CHECK(cond)	do {						\
	t_run++;							\
	if (!(cond)) {							\
		t_fail++;						\
		printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);	\
	}								\
} while (0)

static char t_said[1024];
static unsigned t_lines;

static void	t_say(const char *, ...) __printflike(1, 2);

static void
t_say(const char *fmt, ...)
{
	va_list ap;
	size_t n = strlen(t_said);

	t_lines++;
	va_start(ap, fmt);
	vsnprintf(t_said + n, sizeof(t_said) - n, fmt, ap);
	va_end(ap);
}

/* the memory of the laptop: the kernel's RAM */
static bool
t_is_ram(uint64_t start, uint64_t end)
{
	static const struct { uint64_t s, e; } seg[] = {
		{ 0, 0x9f000 }, { 0x100000, 0x551df000 }, { 0x5caff000, 0x5cb00000 }, { 0x100000000, 0x497c00000 },
	};
	unsigned i;

	for (i = 0; i < __arraycount(seg); i++)
		if (start < seg[i].e && seg[i].s < end)
			return true;
	return false;
}

static const struct drm618_i915_facts t_laptop = {
	.f_ver = 1200, .f_command = 0x00100007, .f_dstate = 0,
	.f_mmio = 0x6202000000, .f_mmio_size = 16 << 20,
	.f_aperture = 0x4000000000, .f_aperture_size = 256 << 20,
	.f_ggc = 0xfec1, .f_bsm = 0x64800001, .f_asls = 0x5c88e018, .f_opregion = true, .f_iommu = 0,
	.f_is_ram = t_is_ram,
};

/* the facts are refused, with exactly one reason, which has the text */
static bool
t_refused(const struct drm618_i915_facts *f, const char *text)
{
	struct drm618_i915_stolen s;

	t_said[0] = '\0';
	t_lines = 0;
	return drm618_i915_facts_check(f, t_say, &s) == 1 && t_lines == 1 && strstr(t_said, text) != NULL &&
	    strstr(t_said, "i915drm618: not probed: ") == t_said;
}

static void
t_stolen(void)
{
	struct drm618_i915_facts f = t_laptop;
	struct drm618_i915_stolen s;

	/* 60 MB at 0x64800000: up to 0x68400000, where the memory below 4 GB ends (TOLUD), as the RMRR of the DMAR has it */
	CHECK(drm618_i915_stolen(&f, &s) == NULL);
	CHECK(s.s_start == 0x64800000 && s.s_size == (uint64_t)60 << 20);
	CHECK(s.s_start + s.s_size == 0x68400000);

	/* the sizes: 32 MB steps, then 4 MB steps from 0xf0 */
	f.f_bsm = 0x70000000;
	f.f_ggc = 0x01c0;
	CHECK(drm618_i915_stolen(&f, &s) == NULL && s.s_size == (uint64_t)32 << 20);
	f.f_ggc = 0x02c0;
	CHECK(drm618_i915_stolen(&f, &s) == NULL && s.s_size == (uint64_t)64 << 20);
	f.f_ggc = 0xf0c0;
	CHECK(drm618_i915_stolen(&f, &s) == NULL && s.s_size == (uint64_t)4 << 20);
	f.f_ggc = 0xf1c0;
	CHECK(drm618_i915_stolen(&f, &s) == NULL && s.s_size == (uint64_t)8 << 20);

	/* none */
	f.f_ggc = 0x00c0;
	CHECK(drm618_i915_stolen(&f, &s) == NULL && s.s_size == 0 && s.s_start == 0);

	/* above 4 GB: both words of the base; the bits below 1 MB are not the base (bit 0 locks) */
	f.f_ggc = 0x01c0;
	f.f_bsm = 0x4a00fffffULL;
	CHECK(drm618_i915_stolen(&f, &s) == NULL && s.s_start == 0x4a0000000ULL);

	/* the versions whose stolen memory this is not */
	f = t_laptop;
	f.f_ver = 1100;
	CHECK(drm618_i915_stolen(&f, &s) == NULL && s.s_size != 0);
	f.f_ver = 1210;
	CHECK(drm618_i915_stolen(&f, &s) == NULL && s.s_size != 0);
	f.f_ver = 1270;
	CHECK(drm618_i915_stolen(&f, &s) == NULL && s.s_size == 0);
	f.f_ver = 900;
	CHECK(drm618_i915_stolen(&f, &s) == NULL && s.s_size == 0);
	f = t_laptop;
	f.f_dgfx = true;
	CHECK(drm618_i915_stolen(&f, &s) == NULL && s.s_size == 0);

	/* what cannot be: no base, out of reach, memory of the kernel below and above, and one byte of it */
	f = t_laptop;
	f.f_bsm = 1;
	CHECK(drm618_i915_stolen(&f, &s) != NULL && s.s_size == 0);
	f.f_bsm = 0x7fff000000ULL;
	CHECK(drm618_i915_stolen(&f, &s) != NULL && s.s_size == 0);
	f.f_bsm = 0xfffffffffff00000ULL;
	CHECK(drm618_i915_stolen(&f, &s) != NULL && s.s_size == 0);
	f.f_bsm = 0x20000000;
	CHECK(drm618_i915_stolen(&f, &s) != NULL && s.s_size == 0);
	f.f_bsm = 0xfc500000;			/* 60 MB: the last one is above 4 GB */
	CHECK(drm618_i915_stolen(&f, &s) != NULL && s.s_size == 0);
	f.f_bsm = 0xfc400000;			/* ends where the RAM above 4 GB begins */
	CHECK(drm618_i915_stolen(&f, &s) == NULL && s.s_size != 0);
	f.f_bsm = 0x497c00000ULL;		/* begins where it ends */
	CHECK(drm618_i915_stolen(&f, &s) == NULL && s.s_size != 0);
	f.f_bsm = 0x497b00000ULL;
	CHECK(drm618_i915_stolen(&f, &s) != NULL && s.s_size == 0);
}

static void
t_refusals(void)
{
	struct drm618_i915_facts f;
	struct drm618_i915_stolen s;

	/* the laptop itself: no reason, nothing said */
	t_said[0] = '\0';
	t_lines = 0;
	f = t_laptop;
	CHECK(drm618_i915_facts_check(&f, t_say, &s) == 0 && t_lines == 0);
	CHECK(s.s_start == 0x64800000 && s.s_size == (uint64_t)60 << 20);

	/* no power capability, no IOMMU known: no reason */
	f.f_dstate = -1;
	f.f_iommu = -1;
	CHECK(drm618_i915_facts_check(&f, t_say, &s) == 0 && t_lines == 0);

	/* the firmware kept no stolen memory: no reason */
	f.f_ggc = 0x00c0;
	CHECK(drm618_i915_facts_check(&f, t_say, &s) == 0 && s.s_size == 0);

	/* Meteor Lake and Arrow Lake: GGC is not in the configuration space, BAR 2 is another memory */
	f = t_laptop;
	f.f_ver = 1274;
	f.f_ggc = 0;
	f.f_bsm = 0;
	CHECK(drm618_i915_facts_check(&f, t_say, &s) == 0 && s.s_size == 0 && t_lines == 0);

	/* each reason alone */
#define	ONE(FIELD, VALUE, TEXT) do {					\
	f = t_laptop;							\
	f.FIELD = (VALUE);						\
	CHECK(t_refused(&f, TEXT));					\
} while (0)
	ONE(f_dgfx, true, "a discrete card");
	ONE(f_ver, 900, "graphics version 9.00 is not set up");
	ONE(f_command, 0x00100005, "is not decoded");
	ONE(f_dstate, 3, "power state D3");
	ONE(f_mmio, 0, "BAR 0");
	ONE(f_mmio_size, 4 << 20, "BAR 0");
	ONE(f_aperture, 0, "BAR 2");
	ONE(f_aperture_size, 0, "BAR 2");
	ONE(f_ggc, 0xfe01, "no memory for the GTT");
	ONE(f_asls, 0, "no opregion:");
	ONE(f_opregion, false, "no opregion signature at 0x5c88e018");
	ONE(f_iommu, 1, "the IOMMU translates");
	/* the stolen memory that cannot be: the reason has the registers, no stolen memory is given */
	f = t_laptop;
	f.f_bsm = 0x20000001;
	CHECK(drm618_i915_facts_check(&f, t_say, &s) == 1 && s.s_size == 0);
	CHECK(t_refused(&f, "overlaps memory that the kernel uses (GGC 0xfec1, BSM 0x20000001)"));

	/* all that is wrong is said, not the first only */
	f = t_laptop;
	f.f_command = 0;
	f.f_asls = 0;
	f.f_iommu = 1;
	t_said[0] = '\0';
	t_lines = 0;
	CHECK(drm618_i915_facts_check(&f, t_say, &s) == 3 && t_lines == 3);
	CHECK(strstr(t_said, "is not decoded") != NULL && strstr(t_said, "no opregion:") != NULL &&
	    strstr(t_said, "the IOMMU translates") != NULL);
}

/* the DMAR of the laptop: the unit of the display, the unit of the rest, the reserved memory of the display */
static const uint8_t t_dmar[] = {
	'D', 'M', 'A', 'R', 136, 0, 0, 0, 1, 106, 'H', 'P', 'Q', 'O', 'E', 'M',
	'8', 'B', 'A', 'B', 0, 0, 0, 0, 2, 0, 0, 0, 'H', 'P', 0, 0, 0, 0, 4, 0,
	38, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	/* 48: the unit of 00:02.0 */
	0, 0, 24, 0, 0, 0, 0, 0, 0x00, 0x00, 0xd9, 0xfe, 0, 0, 0, 0,
	1, 8, 0, 0, 0, 0, 2, 0,
	/* 72: the unit of the rest, with an IOAPIC and an HPET */
	0, 0, 32, 0, 1, 0, 0, 0, 0x00, 0x10, 0xd9, 0xfe, 0, 0, 0, 0,
	3, 8, 0, 0, 2, 0, 30, 7,
	4, 8, 0, 0, 0, 0, 30, 6,
	/* 104: the reserved memory of 00:02.0 */
	1, 0, 32, 0, 0, 0, 0, 0, 0x00, 0x00, 0x00, 0x64, 0, 0, 0, 0, 0xff, 0xff, 0x3f, 0x68, 0, 0, 0, 0,
	1, 8, 0, 0, 0, 0, 2, 0,
};

static void
t_unit(void)
{
	uint8_t t[sizeof(t_dmar)];
	uint64_t base;
	size_t n;

	CTASSERT(sizeof(t_dmar) == 136);

	base = 0;
	CHECK(drm618_i915_dmar_unit(t_dmar, sizeof(t_dmar), 0, 2, 0, &base) && base == 0xfed90000);
	base = 0;
	CHECK(drm618_i915_dmar_unit(t_dmar, sizeof(t_dmar), 0, 31, 3, &base) && base == 0xfed91000);	/* the rest */
	CHECK(drm618_i915_dmar_unit(t_dmar, sizeof(t_dmar), 0, 30, 7, &base) && base == 0xfed91000);	/* an IOAPIC is no endpoint */
	CHECK(!drm618_i915_dmar_unit(t_dmar, sizeof(t_dmar), 1, 2, 0, &base));	/* another segment */

	/* the unit of the rest comes first: the one that names the device still wins */
	memcpy(t, t_dmar, sizeof(t));
	memcpy(t + 48, t_dmar + 72, 32);
	memcpy(t + 80, t_dmar + 48, 24);
	CHECK(drm618_i915_dmar_unit(t, sizeof(t), 0, 2, 0, &base) && base == 0xfed90000);

	/* not a DMAR, cut short, a structure of length 0, one that goes over the end */
	memcpy(t, t_dmar, sizeof(t));
	t[0] = 'X';
	CHECK(!drm618_i915_dmar_unit(t, sizeof(t), 0, 2, 0, &base));
	memcpy(t, t_dmar, sizeof(t));
	for (n = 0; n < 72; n++)
		CHECK(!drm618_i915_dmar_unit(t, n, 0, 2, 0, &base));
	t[50] = 0;
	CHECK(!drm618_i915_dmar_unit(t, sizeof(t), 0, 2, 0, &base));
	t[50] = 255;
	CHECK(!drm618_i915_dmar_unit(t, sizeof(t), 0, 2, 0, &base));
	memcpy(t, t_dmar, sizeof(t));
	t[48 + 17] = 0;				/* a scope of length 0 */
	CHECK(drm618_i915_dmar_unit(t, sizeof(t), 0, 2, 0, &base) && base == 0xfed91000);
	memcpy(t, t_dmar, sizeof(t));
	t[48 + 17] = 200;			/* a scope that goes over its structure */
	CHECK(drm618_i915_dmar_unit(t, sizeof(t), 0, 2, 0, &base) && base == 0xfed91000);
	memcpy(t, t_dmar, sizeof(t));
	t[48 + 21] = 1;				/* the endpoint is on another bus */
	CHECK(drm618_i915_dmar_unit(t, sizeof(t), 0, 2, 0, &base) && base == 0xfed91000);
}

/* a device whose driver record has no description is let through, and no stolen memory is left from before */
static void
t_standin(void)
{
	static const struct pci_device_id id = { .vendor = PCI_VENDOR_INTEL, .device = 0x7d67 };
	static struct drm618_i915_ops ops;
	struct drm618_i915 g;

	memset(&g, 0, sizeof(g));
	ops.say = t_say;
	g.g_ops = &ops;
	g.g_ent = &id;
	intel_graphics_stolen_res.start = 0x1000;
	intel_graphics_stolen_res.end = 0x1fff;
	CHECK(drm618_i915_checks(&g) == 0);
	CHECK(resource_size(&intel_graphics_stolen_res) == 0);
}

int	drm2_i915_checks_run(void);

int
drm2_i915_checks_run(void)
{

	t_run = t_fail = 0;
	t_stolen();
	t_refusals();
	t_unit();
	t_standin();
	if (t_fail != 0)
		printf("drm2-i915-checks: %d of %d checks FAILED\n", t_fail, t_run);
	else
		printf("drm2-i915-checks: %d checks, 0 failed\n", t_run);
	return t_fail;
}
