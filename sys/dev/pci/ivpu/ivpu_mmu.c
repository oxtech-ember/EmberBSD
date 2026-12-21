/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * The MMU inside the NPU: stream table, context descriptors, four level page
 * tables, command and event queues.  It confines every NPU access to the
 * pages that the driver maps.  The host IOMMU is not necessary for this.
 * All functions run with sc_lock held or before the device is published.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/kmem.h>
#include <sys/systm.h>

#include "ivpuvar.h"
#include "ivpureg.h"

#define MMU_SID_A		0
#define MMU_SID_B		3
#define MMU_STRTAB_LOG2		2	/* four stream entries */
#define MMU_CDTAB_LOG2		8	/* 256 context descriptors */
#define MMU_ENTRY_SIZE		64
#define MMU_SSID_RESERVED	1

#define MMU_Q_LOG2		4
#define MMU_Q_ENTRIES		(1 << MMU_Q_LOG2)
#define MMU_Q_IDX(p)		((p) & (MMU_Q_ENTRIES - 1))
#define MMU_Q_PTR_MASK		((MMU_Q_ENTRIES << 1) - 1)	/* with wrap */
#define MMU_CMD_SIZE		16
#define MMU_EVT_SIZE		32

#define MMU_CMD_CFGI_ALL	0x04
#define MMU_CMD_TLBI_NH_ASID	0x11
#define MMU_CMD_TLBI_NSNH_ALL	0x30
#define MMU_CMD_SYNC		0x46

#define MMU_TIMEOUT_US		(100 * 1000)

#define MMU_PT_LEVELS		4
#define MMU_PT_ENTRIES		512
#define MMU_PT_SHIFT(level)	(39 - 9 * (level))
#define MMU_PT_INDEX(va, level)	(((va) >> MMU_PT_SHIFT(level)) & 511)
#define MMU_PTE_TABLE		0x3ULL
/* Page: valid, page, snooped, unprivileged, accessed, not global. */
#define MMU_PTE_PAGE		0xc47ULL
#define MMU_PTE_ADDR		0x000ffffffffff000ULL

/* Page tables. */

static struct ivpu_pt *
ivpu_pt_alloc(struct ivpu_softc *sc, unsigned level)
{
	struct ivpu_pt *pt;

	pt = kmem_zalloc(sizeof(*pt), KM_SLEEP);
	if (ivpu_dmamem_alloc(sc, PAGE_SIZE, &pt->mem) != 0) {
		kmem_free(pt, sizeof(*pt));
		return NULL;
	}
	pt->ent = pt->mem.kva;
	pt->pa = pt->mem.map->dm_segs[0].ds_addr;
	if (level < MMU_PT_LEVELS - 1) {
		pt->child = kmem_zalloc(MMU_PT_ENTRIES * sizeof(*pt->child),
		    KM_SLEEP);
	}
	return pt;
}

static void
ivpu_pt_free(struct ivpu_softc *sc, struct ivpu_pt *pt)
{
	unsigned i;

	if (pt == NULL)
		return;
	if (pt->child != NULL) {
		/* Depth is limited by MMU_PT_LEVELS. */
		for (i = 0; i < MMU_PT_ENTRIES; i++)
			ivpu_pt_free(sc, pt->child[i]);
		kmem_free(pt->child, MMU_PT_ENTRIES * sizeof(*pt->child));
	}
	ivpu_dmamem_free(sc, &pt->mem);
	kmem_free(pt, sizeof(*pt));
}

/* Find the last level table of "va".  With "create", add missing levels. */
static struct ivpu_pt *
ivpu_pt_walk(struct ivpu_softc *sc, struct ivpu_pt *pt, uint64_t va,
    bool create)
{
	unsigned level;

	for (level = 0; level < MMU_PT_LEVELS - 1; level++) {
		const unsigned i = MMU_PT_INDEX(va, level);

		if (pt->child[i] == NULL) {
			if (!create)
				return NULL;
			pt->child[i] = ivpu_pt_alloc(sc, level + 1);
			if (pt->child[i] == NULL)
				return NULL;
			membar_producer();
			pt->ent[i] = pt->child[i]->pa | MMU_PTE_TABLE;
		}
		pt = pt->child[i];
	}
	return pt;
}

int
ivpu_mmu_map_page(struct ivpu_softc *sc, struct ivpu_pt *pgd, uint64_t va,
    bus_addr_t pa)
{
	struct ivpu_pt *pt;

	KASSERT((va & PAGE_MASK) == 0);
	KASSERT((pa & PAGE_MASK) == 0);

	pt = ivpu_pt_walk(sc, pgd, va, true);
	if (pt == NULL)
		return ENOMEM;
	pt->ent[MMU_PT_INDEX(va, MMU_PT_LEVELS - 1)] =
	    (pa & MMU_PTE_ADDR) | MMU_PTE_PAGE;
	return 0;
}

void
ivpu_mmu_unmap(struct ivpu_softc *sc, struct ivpu_pt *pgd, uint64_t va,
    size_t size)
{
	struct ivpu_pt *pt;
	size_t off;

	for (off = 0; off < size; off += PAGE_SIZE) {
		pt = ivpu_pt_walk(sc, pgd, va + off, false);
		if (pt != NULL)
			pt->ent[MMU_PT_INDEX(va + off, MMU_PT_LEVELS - 1)] = 0;
	}
}

/* Map all pages of a driver buffer. */
int
ivpu_mmu_map_mem(struct ivpu_softc *sc, struct ivpu_pt *pgd, uint64_t va,
    const struct ivpu_dmamem *dm)
{
	size_t done = 0;
	int i, error;

	for (i = 0; i < dm->map->dm_nsegs; i++) {
		const bus_dma_segment_t *seg = &dm->map->dm_segs[i];
		bus_size_t off;

		for (off = 0; off < seg->ds_len; off += PAGE_SIZE) {
			error = ivpu_mmu_map_page(sc, pgd, va + done,
			    seg->ds_addr + off);
			if (error) {
				ivpu_mmu_unmap(sc, pgd, va, done);
				return error;
			}
			done += PAGE_SIZE;
		}
	}
	KASSERT(done == dm->size);
	return 0;
}

/* Command queue. */

static void
ivpu_mmu_cmd(struct ivpu_softc *sc, uint64_t d0, uint64_t d1)
{
	struct ivpu_mmu *mmu = &sc->sc_mmu;
	uint64_t *slot;

	slot = (uint64_t *)mmu->cmdq.kva +
	    MMU_Q_IDX(mmu->cmdq_prod) * (MMU_CMD_SIZE / sizeof(uint64_t));
	slot[0] = d0;
	slot[1] = d1;
	mmu->cmdq_prod = (mmu->cmdq_prod + 1) & MMU_Q_PTR_MASK;
}

/*
 * Publish the queued commands and wait until the MMU consumes them.  The
 * caller queues few commands, thus the queue cannot overflow.
 */
static int
ivpu_mmu_sync(struct ivpu_softc *sc)
{
	struct ivpu_mmu *mmu = &sc->sc_mmu;
	int error;

	ivpu_mmu_cmd(sc, MMU_CMD_SYNC, 0);
	membar_sync();
	IVPU_WRV(sc, V_MMU_CMDQ_PROD, mmu->cmdq_prod);
	error = ivpu_hw_wait(sc, false, V_MMU_CMDQ_CONS, MMU_Q_PTR_MASK,
	    mmu->cmdq_prod, MMU_TIMEOUT_US);
	if (error) {
		IVPU_ERR(sc, "MMU does not consume commands, error %#x",
		    (unsigned)__SHIFTOUT(IVPU_RDV(sc, V_MMU_CMDQ_CONS),
		    V_MMU_CMDQ_CONS_ERR));
	}
	return error;
}

/* A command that the MMU does not confirm makes the device unsafe. */
static int
ivpu_mmu_confirm(struct ivpu_softc *sc)
{
	int error = ivpu_mmu_sync(sc);

	if (error)
		ivpu_mmu_broken(sc);
	return error;
}

/*
 * Invalidate the translations of one context.  No-op while the MMU is off.
 * After an error the device is stopped, or dead if the reset failed too.
 */
int
ivpu_mmu_flush(struct ivpu_softc *sc, uint32_t ssid)
{

	membar_sync();
	if (!sc->sc_mmu.on)
		return 0;
	ivpu_mmu_cmd(sc, MMU_CMD_TLBI_NH_ASID | ((uint64_t)ssid << 48), 0);
	return ivpu_mmu_confirm(sc);
}

static int
ivpu_mmu_config_flush(struct ivpu_softc *sc)
{

	membar_sync();
	if (!sc->sc_mmu.on)
		return 0;
	ivpu_mmu_cmd(sc, MMU_CMD_CFGI_ALL, 0x1f);
	return ivpu_mmu_confirm(sc);
}

/* Context descriptors. */

static void
ivpu_mmu_cd_write(struct ivpu_softc *sc, uint32_t ssid,
    const struct ivpu_pt *pgd)
{
	uint64_t *cd = (uint64_t *)sc->sc_mmu.cdtab.kva +
	    ssid * (MMU_ENTRY_SIZE / sizeof(uint64_t));
	uint64_t cd0;

	KASSERT(ssid < (1 << MMU_CDTAB_LOG2));

	if (pgd == NULL) {
		cd[0] = 0;
		return;
	}
	cd0 = 16ULL				/* T0SZ: 48-bit input */
	    | __BIT(30)				/* EPD1 */
	    | __BIT(31)				/* V */
	    | (5ULL << 32)			/* IPS: 48-bit output */
	    | __BIT(41)				/* AA64 */
	    | __BIT(45)				/* R: record faults */
	    | __BIT(47)				/* ASET */
	    | ((uint64_t)ssid << 48);		/* ASID */
	/* A fault in the firmware contexts aborts the transaction. */
	if (ssid == IVPU_SSID_GLOBAL || ssid == MMU_SSID_RESERVED)
		cd0 |= __BIT(46);

	cd[1] = pgd->pa & 0x000ffffffffffff0ULL;
	cd[2] = 0;
	cd[3] = 0x7444;				/* memory attributes */
	membar_producer();
	cd[0] = cd0;
}

int
ivpu_mmu_ctx_alloc(struct ivpu_softc *sc, uint32_t ssid,
    struct ivpu_pt **pgdp)
{
	struct ivpu_pt *pgd;
	int error;

	pgd = ivpu_pt_alloc(sc, 0);
	if (pgd == NULL)
		return ENOMEM;
	ivpu_mmu_cd_write(sc, ssid, pgd);
	error = ivpu_mmu_config_flush(sc);
	if (error) {
		ivpu_mmu_cd_write(sc, ssid, NULL);
		if (!sc->sc_dead)
			ivpu_pt_free(sc, pgd);
		return error;
	}
	*pgdp = pgd;
	return 0;
}

void
ivpu_mmu_ctx_free(struct ivpu_softc *sc, uint32_t ssid, struct ivpu_pt *pgd)
{

	ivpu_mmu_cd_write(sc, ssid, NULL);
	(void)ivpu_mmu_config_flush(sc);
	(void)ivpu_mmu_flush(sc, ssid);
	/* A dead device can still walk the tables: keep them. */
	if (!sc->sc_dead)
		ivpu_pt_free(sc, pgd);
}

/* The stream table entry points both NPU streams to the CD table. */
static void
ivpu_mmu_strtab_write(struct ivpu_softc *sc)
{
	const uint64_t cdtab_pa = sc->sc_mmu.cdtab.map->dm_segs[0].ds_addr;
	static const unsigned sids[] = { MMU_SID_A, MMU_SID_B };
	uint64_t ste0, ste1;
	unsigned i;

	ste0 = 1ULL				/* V */
	    | (5ULL << 1)			/* stage 1 translation */
	    | (cdtab_pa & 0x000fffffffffffc0ULL)
	    | ((uint64_t)MMU_CDTAB_LOG2 << 59);	/* S1CDMax */
	ste1 = (2ULL << 13)			/* CONT */
	    | __BIT(19)				/* MEV */
	    | __BIT(27)				/* S1STALLD */
	    | (2ULL << 48)			/* unprivileged */
	    | (2ULL << 50);			/* data access */

	for (i = 0; i < __arraycount(sids); i++) {
		uint64_t *ste = (uint64_t *)sc->sc_mmu.strtab.kva +
		    sids[i] * (MMU_ENTRY_SIZE / sizeof(uint64_t));

		ste[1] = ste1;
		membar_producer();
		ste[0] = ste0;
	}
}

/* Allocate the tables.  No register access. */
int
ivpu_mmu_init(struct ivpu_softc *sc)
{
	struct ivpu_mmu *mmu = &sc->sc_mmu;
	struct ivpu_pt *reserved;
	int error;

	error = ivpu_dmamem_alloc_contig(sc,
	    MMU_ENTRY_SIZE << MMU_STRTAB_LOG2, &mmu->strtab);
	if (error)
		goto fail;
	error = ivpu_dmamem_alloc_contig(sc,
	    MMU_ENTRY_SIZE << MMU_CDTAB_LOG2, &mmu->cdtab);
	if (error)
		goto fail;
	error = ivpu_dmamem_alloc_contig(sc, MMU_CMD_SIZE * MMU_Q_ENTRIES,
	    &mmu->cmdq);
	if (error)
		goto fail;
	error = ivpu_dmamem_alloc_contig(sc, MMU_EVT_SIZE * MMU_Q_ENTRIES,
	    &mmu->evtq);
	if (error)
		goto fail;

	error = ivpu_mmu_ctx_alloc(sc, IVPU_SSID_GLOBAL, &mmu->global_pgd);
	if (error)
		goto fail;
	error = ivpu_mmu_ctx_alloc(sc, MMU_SSID_RESERVED, &reserved);
	if (error)
		goto fail;
	sc->sc_reserved_pgd = reserved;

	ivpu_mmu_strtab_write(sc);
	return 0;

fail:
	ivpu_mmu_fini(sc);
	return error;
}

void
ivpu_mmu_fini(struct ivpu_softc *sc)
{
	struct ivpu_mmu *mmu = &sc->sc_mmu;

	KASSERT(!mmu->on);

	ivpu_pt_free(sc, sc->sc_reserved_pgd);
	ivpu_pt_free(sc, mmu->global_pgd);
	sc->sc_reserved_pgd = NULL;
	mmu->global_pgd = NULL;
	ivpu_dmamem_free(sc, &mmu->evtq);
	ivpu_dmamem_free(sc, &mmu->cmdq);
	ivpu_dmamem_free(sc, &mmu->cdtab);
	ivpu_dmamem_free(sc, &mmu->strtab);
}

static int
ivpu_mmu_cr0(struct ivpu_softc *sc, uint32_t val)
{

	IVPU_WRV(sc, V_MMU_CR0, val);
	return ivpu_hw_wait(sc, false, V_MMU_CR0ACK, 0xffffffff, val,
	    MMU_TIMEOUT_US);
}

/* The first device access to host memory happens here. */
int
ivpu_mmu_enable(struct ivpu_softc *sc)
{
	struct ivpu_mmu *mmu = &sc->sc_mmu;
	const char *step;
	uint32_t val;
	int error;

	memset(mmu->cmdq.kva, 0, mmu->cmdq.size);
	memset(mmu->evtq.kva, 0, mmu->evtq.size);
	mmu->cmdq_prod = 0;
	mmu->evtq_cons = 0;
	membar_sync();

	step = "disable";
	error = ivpu_mmu_cr0(sc, 0);
	if (error)
		goto fail;
	IVPU_WRV(sc, V_MMU_CR1, V_MMU_CR1_VALUE);
	ivpu_wrv8(sc, V_MMU_STRTAB_BASE,
	    V_MMU_BASE_RA | mmu->strtab.map->dm_segs[0].ds_addr);
	IVPU_WRV(sc, V_MMU_STRTAB_BASE_CFG, MMU_STRTAB_LOG2);

	ivpu_wrv8(sc, V_MMU_CMDQ_BASE,
	    V_MMU_BASE_RA | mmu->cmdq.map->dm_segs[0].ds_addr | MMU_Q_LOG2);
	IVPU_WRV(sc, V_MMU_CMDQ_PROD, 0);
	IVPU_WRV(sc, V_MMU_CMDQ_CONS, 0);
	step = "command queue";
	val = V_MMU_CR0_CMDQEN;
	error = ivpu_mmu_cr0(sc, val);
	if (error)
		goto fail;
	mmu->on = true;

	step = "invalidate";
	ivpu_mmu_cmd(sc, MMU_CMD_CFGI_ALL, 0x1f);
	ivpu_mmu_cmd(sc, MMU_CMD_TLBI_NSNH_ALL, 0);
	error = ivpu_mmu_sync(sc);
	if (error)
		goto fail;

	ivpu_wrv8(sc, V_MMU_EVTQ_BASE,
	    V_MMU_BASE_RA | mmu->evtq.map->dm_segs[0].ds_addr | MMU_Q_LOG2);
	IVPU_WRV(sc, V_MMU_EVTQ_PROD, 0);
	IVPU_WRV(sc, V_MMU_EVTQ_CONS, 0);
	step = "event queue";
	val |= V_MMU_CR0_EVTQEN;
	error = ivpu_mmu_cr0(sc, val);
	if (error)
		goto fail;
	val |= V_MMU_CR0_ATSCHK;
	error = ivpu_mmu_cr0(sc, val);
	if (error)
		goto fail;

	step = "interrupts";
	IVPU_WRV(sc, V_MMU_IRQ_CTRL, 0);
	error = ivpu_hw_wait(sc, false, V_MMU_IRQ_CTRLACK, 0xffffffff, 0,
	    MMU_TIMEOUT_US);
	if (error)
		goto fail;
	IVPU_WRV(sc, V_MMU_IRQ_CTRL, V_MMU_IRQ_GERROR | V_MMU_IRQ_EVTQ);
	error = ivpu_hw_wait(sc, false, V_MMU_IRQ_CTRLACK, 0xffffffff,
	    V_MMU_IRQ_GERROR | V_MMU_IRQ_EVTQ, MMU_TIMEOUT_US);
	if (error)
		goto fail;
	/* Forget errors of an earlier session. */
	IVPU_WRV(sc, V_MMU_GERRORN, IVPU_RDV(sc, V_MMU_GERROR));

	step = "translation";
	val |= V_MMU_CR0_SMMUEN;
	error = ivpu_mmu_cr0(sc, val);
	if (error)
		goto fail;
	return 0;

fail:
	IVPU_ERR(sc, "MMU enable failed at %s: %d, IDR0 %#x CR0ACK %#x",
	    step, error, IVPU_RDV(sc, V_MMU_IDR0),
	    IVPU_RDV(sc, V_MMU_CR0ACK));
	mmu->on = false;
	return error;
}

/* The device reset has disabled the MMU.  Only forget the state. */
void
ivpu_mmu_disable(struct ivpu_softc *sc)
{

	sc->sc_mmu.on = false;
}

/*
 * Drain the event queue.  Return the number of faults and set *global if one
 * belongs to the firmware.  Mark faulty user contexts.
 */
uint32_t
ivpu_mmu_event(struct ivpu_softc *sc, bool *global)
{
	struct ivpu_mmu *mmu = &sc->sc_mmu;
	struct ivpu_ctx *ctx;
	uint32_t prod, n = 0;

	*global = false;
	if (!mmu->on)
		return 0;

	prod = IVPU_RDV(sc, V_MMU_EVTQ_PROD) & MMU_Q_PTR_MASK;
	while (mmu->evtq_cons != prod && n < MMU_Q_ENTRIES) {
		const uint32_t *evt = (const uint32_t *)mmu->evtq.kva +
		    MMU_Q_IDX(mmu->evtq_cons) *
		    (MMU_EVT_SIZE / sizeof(uint32_t));
		const uint32_t ssid = __SHIFTOUT(evt[0], __BITS(31,12));
		const uint32_t type = __SHIFTOUT(evt[0], __BITS(7,0));
		const uint64_t addr = evt[4] | ((uint64_t)evt[5] << 32);

		aprint_error_dev(sc->sc_dev,
		    "MMU fault %#x, context %u, address %#" PRIx64 "\n",
		    type, ssid, addr);
		if (ssid < IVPU_SSID_FIRST_USER)
			*global = true;
		LIST_FOREACH(ctx, &sc->sc_ctxs, link) {
			if (ctx->ssid == ssid)
				ctx->faulty = true;
		}
		mmu->evtq_cons = (mmu->evtq_cons + 1) & MMU_Q_PTR_MASK;
		n++;
	}
	IVPU_WRV(sc, V_MMU_EVTQ_CONS, mmu->evtq_cons);
	return n;
}
