/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Execute the real console framebuffer owner functions of
 * sys/arch/x86/pci/pci_machdep.c against a model of PCI functions.
 */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t pcireg_t;
typedef uint64_t bus_addr_t;
typedef uint64_t bus_size_t;
typedef uint32_t pcitag_t;
typedef struct machine *pci_chipset_tag_t;

#define PCI_ID_REG 0x00
#define PCI_COMMAND_STATUS_REG 0x04
#define PCI_COMMAND_MEM_ENABLE 0x2
#define PCI_CLASS_REG 0x08
#define PCI_BHLC_REG 0x0c
#define PCI_MAPREG_START 0x10
#define PCI_MAPREG_END 0x28
#define PCI_MAPREG_TYPE(t) ((t) & 1)
#define PCI_MAPREG_TYPE_MEM 0
#define PCI_MAPREG_TYPE_IO 1
#define PCI_MAPREG_MEM_TYPE(t) ((t) & 6)
#define PCI_MAPREG_MEM_TYPE_32BIT 0
#define PCI_MAPREG_MEM_TYPE_64BIT 4
#define PCI_CLASS(c) (((c) >> 24) & 0xff)
#define PCI_CLASS_DISPLAY 3
#define PCI_HDRTYPE_TYPE(r) (((r) >> 16) & 0x7f)
#define PCI_HDRTYPE_DEVICE 0

struct bar {
	int reg;
	pcireg_t type;
	uint64_t base, size;
};

struct function {
	int bus, dev, func;
	pcireg_t id, command, class, bhlc;
	struct bar bar[6];
	int probes;		/* BAR writes */
};

struct machine {
	struct function *f;
	int nf;
	int reads;
	int walks;
};

static struct function *
lookup(struct machine *m, pcitag_t tag)
{
	for (int i = 0; i < m->nf; i++) {
		struct function *f = &m->f[i];
		if (tag == (pcitag_t)(f->bus << 16 | f->dev << 11 |
		    f->func << 8))
			return f;
	}
	return NULL;
}

static pcitag_t
pci_make_tag(pci_chipset_tag_t pc, int bus, int dev, int func)
{
	(void)pc;
	return (pcitag_t)(bus << 16 | dev << 11 | func << 8);
}

static pcireg_t
pci_conf_read(pci_chipset_tag_t pc, pcitag_t tag, int reg)
{
	struct function *f = lookup(pc, tag);

	pc->reads++;
	if (f == NULL)
		return 0xffffffff;
	switch (reg) {
	case PCI_ID_REG: return f->id;
	case PCI_COMMAND_STATUS_REG: return f->command;
	case PCI_CLASS_REG: return f->class;
	case PCI_BHLC_REG: return f->bhlc;
	}
	assert(!"unexpected register");
	return 0;
}

static const struct bar *
bar_of(struct function *f, int reg)
{
	for (size_t i = 0; i < 6; i++)
		if (f->bar[i].size != 0 && f->bar[i].reg == reg)
			return &f->bar[i];
	return NULL;
}

static int
pci_mapreg_probe(pci_chipset_tag_t pc, pcitag_t tag, int reg, pcireg_t *typep)
{
	struct function *f = lookup(pc, tag);
	const struct bar *b;

	assert(f != NULL && reg >= PCI_MAPREG_START && reg < PCI_MAPREG_END);
	f->probes++;
	/* The upper half of a 64-bit BAR must not be probed on its own. */
	b = bar_of(f, reg - 4);
	assert(b == NULL || PCI_MAPREG_TYPE(b->type) != PCI_MAPREG_TYPE_MEM ||
	    PCI_MAPREG_MEM_TYPE(b->type) != PCI_MAPREG_MEM_TYPE_64BIT);
	if ((b = bar_of(f, reg)) == NULL)
		return 0;
	*typep = b->type;
	return 1;
}

static int
pci_mapreg_info(pci_chipset_tag_t pc, pcitag_t tag, int reg, pcireg_t type,
    bus_addr_t *basep, bus_size_t *sizep, int *flagsp)
{
	struct function *f = lookup(pc, tag);
	const struct bar *b = bar_of(f, reg);

	/* The real function panics for these requests. */
	assert(PCI_MAPREG_TYPE(type) == PCI_MAPREG_TYPE_MEM);
	assert(PCI_MAPREG_MEM_TYPE(type) != PCI_MAPREG_MEM_TYPE_64BIT ||
	    reg + 4 < PCI_MAPREG_END);
	f->probes++;
	if (b == NULL)
		return 1;
	*basep = b->base;
	*sizep = b->size;
	*flagsp = 0;
	return 0;
}

/* The walker is the one of the x86 PCI code: every function that exists. */
static void
pci_device_foreach(pci_chipset_tag_t pc, int maxbus,
    void (*func)(pci_chipset_tag_t, pcitag_t, void *), void *context)
{
	assert(maxbus == 255);
	pc->walks++;
	for (int i = 0; i < pc->nf; i++) {
		struct function *f = &pc->f[i];
		func(pc, (pcitag_t)(f->bus << 16 | f->dev << 11 |
		    f->func << 8), context);
	}
}

#include "x86-fb-owner.h"
#include "gop-pci-owner.h"

#define M64 PCI_MAPREG_MEM_TYPE_64BIT
#define M32 PCI_MAPREG_MEM_TYPE_32BIT
#define IO PCI_MAPREG_TYPE_IO
#define VGA 0x03000000u
#define BRIDGE 0x06040000u
#define MEM_ON 7u

#define TAG(f) pci_make_tag(&m, (f)->bus, (f)->dev, (f)->func)
#define OWNS(f, a) x86_fb_owned_by(&m, TAG(f), (a))
#define CANDIDATE(f, a) candidate(&m, TAG(f), (a))

static bool
candidate(struct machine *m, pcitag_t tag, uint64_t addr)
{
	struct x86_fb_search search = { .addr = addr };

	return x86_fb_console_candidate(m, tag, &search);
}

static void
test_gop_owner(void)
{
	struct btinfo_framebuffer fb = { .physaddr = 0x70800000,
	    .width = 2560, .height = 1600, .stride = 10240 };

	/* The original ABI leaves bytes 40 through 53 reserved. */
	assert(sizeof(fb) == 56);
	assert(offsetof(struct btinfo_framebuffer, pci) == 40);
	assert(btinfo_fb_pci_relation(&fb, 0, 1, 0, 0) == BI_FB_OWNER_NONE);

	fb.pci.segment = 0;
	fb.pci.bus = 0;
	fb.pci.device = 2;
	fb.pci.function = 0;
	fb.flags = BI_FB_PCI_VALID;
	assert(btinfo_fb_pci_relation(&fb, 0, 0, 2, 0) == BI_FB_OWNER_MATCH);
	assert(btinfo_fb_pci_relation(&fb, 0, 1, 0, 0) == BI_FB_OWNER_OTHER);
	assert(btinfo_fb_pci_relation(&fb, 1, 0, 2, 0) == BI_FB_OWNER_OTHER);
	assert(btinfo_fb_pci_relation(&fb, 0, 0, 2, 1) == BI_FB_OWNER_OTHER);

	fb.flags |= BI_FB_PCI_AMBIGUOUS;
	assert(btinfo_fb_pci_relation(&fb, 0, 0, 2, 0) == BI_FB_OWNER_CONFLICT);
	fb.flags = BI_FB_PCI_VALID;
	fb.pci.device = 32;
	assert(btinfo_fb_pci_relation(&fb, 0, 1, 0, 0) == BI_FB_OWNER_CONFLICT);
}

int
main(void)
{
	struct function f[6];
	struct machine m = { f, 0, 0, 0 };
	struct x86_fb_search search;

	test_gop_owner();

	/* Hybrid laptop: the discrete function attaches first. */
	memset(f, 0, sizeof(f));
	f[0] = (struct function){ .bus = 1, .id = 0x28e010de,
	    .command = MEM_ON, .class = VGA, .bar = {
		{ 0x10, M32, 0x85000000, 0x1000000 },
		{ 0x14, M64, 0x6000000000, 0x200000000 },
		{ 0x1c, M64, 0x6200000000, 0x2000000 },
		{ 0x24, IO, 0x4000, 0x80 } } };
	f[1] = (struct function){ .bus = 0, .dev = 2, .id = 0xa7888086,
	    .command = MEM_ON, .class = VGA, .bar = {
		{ 0x10, M64, 0x6202000000, 0x1000000 },
		{ 0x18, M64, 0x4000000000, 0x10000000 },
		{ 0x20, IO, 0x5000, 0x40 } } };
	m.nf = 2;
	assert(!OWNS(&f[0], 0x4000000000) && OWNS(&f[1], 0x4000000000));
	assert(!CANDIDATE(&f[0], 0x4000000000));
	assert(CANDIDATE(&f[1], 0x4000000000));
	assert(CANDIDATE(&f[0], 0x6000000000) &&
	    !CANDIDATE(&f[1], 0x6000000000));
	/* First and last byte, and the bytes next to them. */
	assert(OWNS(&f[1], 0x4000000000 + 0x10000000 - 1));
	assert(!OWNS(&f[1], 0x4000000000 + 0x10000000));
	assert(!OWNS(&f[1], 0x4000000000 - 1));
	/* An address in an I/O BAR is not a framebuffer. */
	assert(!OWNS(&f[1], 0x5000));
	/* The framebuffer of firmware outside of the BARs: the first one. */
	assert(CANDIDATE(&f[0], 0x70800000) && CANDIDATE(&f[1], 0x70800000));
	/* No framebuffer: no BAR is touched. */
	f[0].probes = f[1].probes = 0;
	m.reads = 0;
	assert(CANDIDATE(&f[0], 0) && m.reads == 0 && f[0].probes == 0);

	/* The owner of the address never asks for another function. */
	m.reads = 0;
	assert(CANDIDATE(&f[1], 0x4000000000) && m.reads < 8);

	/* Decoding disabled: not the owner, and the BARs are left alone. */
	f[1].command = 5;
	f[1].probes = 0;
	assert(!OWNS(&f[1], 0x4000000000) && f[1].probes == 0);
	assert(CANDIDATE(&f[0], 0x4000000000));
	f[1].command = MEM_ON;

	/* A bridge is not a display function. */
	f[1].bhlc = 0x00010000;
	assert(CANDIDATE(&f[0], 0x4000000000));
	f[1].bhlc = 0;
	f[1].class = BRIDGE;
	assert(CANDIDATE(&f[0], 0x4000000000));
	f[1].class = VGA;

	/* The owner is a higher function of its device. */
	f[1].func = 3;
	assert(!CANDIDATE(&f[0], 0x4000000000) &&
	    CANDIDATE(&f[1], 0x4000000000));
	f[1].func = 0;

	/* The search runs once: the BARs are not touched again. */
	search = (struct x86_fb_search){ .addr = 0x4000000000 };
	m.walks = 0;
	assert(!x86_fb_console_candidate(&m, TAG(&f[0]), &search));
	assert(m.walks == 1 && search.searched && search.found);
	f[1].probes = 0;
	assert(!x86_fb_console_candidate(&m, TAG(&f[0]), &search));
	assert(m.walks == 1 && f[1].probes == 0);
	search = (struct x86_fb_search){ .addr = 0x70800000 };
	m.walks = 0;
	assert(x86_fb_console_candidate(&m, TAG(&f[0]), &search));
	assert(x86_fb_console_candidate(&m, TAG(&f[1]), &search));
	assert(m.walks == 1 && !search.found);
	/* The search stops to touch functions after it found the owner. */
	f[2] = f[0];
	f[2].bus = 2;
	m.nf = 3;
	f[2].probes = 0;
	assert(!CANDIDATE(&f[0], 0x4000000000) && f[2].probes == 0);
	m.nf = 2;

	/* A 64-bit BAR in the last register is refused, not mapped. */
	f[1].bar[2] = (struct bar){ 0x24, M64, 0x7000000000, 0x1000 };
	assert(!OWNS(&f[1], 0x7000000000));
	/* A function after it is still found on a high bus. */
	f[1].bus = 255;
	f[1].dev = 31;
	assert(!CANDIDATE(&f[0], 0x4000000000));

	/* One display function only. */
	m.nf = 1;
	assert(CANDIDATE(&f[0], 0x6000000000) && CANDIDATE(&f[0], 0x1000));

	assert(!x86_fb_bar_contains(0x1000, 0, 0x1000));
	assert(x86_fb_bar_contains(UINT64_MAX - 0xfff, 0x1000, UINT64_MAX));
	puts("x86-fb-owner: ok");
	return 0;
}
