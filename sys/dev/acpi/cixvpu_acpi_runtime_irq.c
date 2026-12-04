/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#include <sys/param.h>
#include <sys/bus.h>
#include <sys/cpu.h>
#include <sys/device.h>
#include <sys/errno.h>
#include <sys/kmem.h>
#include <sys/mutex.h>
#include <sys/proc.h>
#include <sys/workqueue.h>
#include <sys/xcall.h>
#include <arm/pic/picvar.h>
#include <dev/acpi/acpivar.h>
#include <dev/acpi/cixvpu_acpi_control.h>
#include <dev/acpi/cixvpu_acpi_runtime_irq.h>
#include <dev/ic/cixvpu_resources.h>

#define CIX_IRQ_SLOTS 4
#define CIX_IRQ_RAW 0x18
#define CIX_LSID_BASE(i) (0x200U + 0x40U * (i))
#define CIX_LSID_ROOT 0x04
#define CIX_LSID_NPROT 0x08
#define CIX_LSID_ALLOC 0x0c
#define CIX_LSID_SCHED 0x14
#define CIX_LSID_TERM 0x18
#define CIX_LSID_IRQVE 0x1c
#define CIX_LSID_IRQHOST 0x20

struct cixvpu_runtime_slot {
	struct work work;
	cixvpu_runtime_wake wake;
	void *cookie;
	uint64_t generation;
	uint32_t root;
	bool queued;
};

struct cixvpu_acpi_runtime_irq {
	const struct cixvpu_acpi_control *control;
	struct workqueue *wq;
	struct lwp *worker;
	kmutex_t lock;
	void *interrupt;
	uint64_t sequence;
	uint32_t active, quiet;
	bool masked, fault;
	struct cixvpu_runtime_slot slots[CIX_IRQ_SLOTS];
};

static uint32_t
irq_read(const struct cixvpu_acpi_runtime_irq *e, bus_size_t offset)
{
	const struct cixvpu_acpi_control *c = e->control;
	return bus_space_read_4(c->bst, c->bsh, offset);
}

static void
irq_write(struct cixvpu_acpi_runtime_irq *e, bus_size_t offset, uint32_t v)
{
	const struct cixvpu_acpi_control *c = e->control;
	bus_space_write_4(c->bst, c->bsh, offset, v);
	bus_space_barrier(c->bst, c->bsh, offset, 4,
	    BUS_SPACE_BARRIER_READ | BUS_SPACE_BARRIER_WRITE);
}

static bool
slot_owned(const struct cixvpu_acpi_runtime_irq *e, unsigned int i,
    uint32_t root)
{
	const bus_size_t base = CIX_LSID_BASE(i);
	return irq_read(e, base + CIX_LSID_ALLOC) == 1 &&
	    irq_read(e, base + CIX_LSID_NPROT) == 1 &&
	    irq_read(e, base + CIX_LSID_ROOT) == root;
}

/* The worker consumes its queued indication before entering the callback;
 * another interrupt during the callback may schedule exactly one more visit. */
static void
irq_work(struct work *w, void *context)
{
	struct cixvpu_acpi_runtime_irq *e = context;
	struct cixvpu_runtime_slot *s = container_of(w, struct cixvpu_runtime_slot, work);
	mutex_enter(&e->lock);
	cixvpu_runtime_wake wake = s->wake;
	void *cookie = s->cookie;
	uint64_t generation = s->generation;
	int error = e->fault ? EIO : 0;
	s->queued = false;
	e->worker = curlwp;
	mutex_exit(&e->lock);
	if (wake != NULL)
		wake(cookie, generation, error);
	mutex_enter(&e->lock);
	e->worker = NULL;
	mutex_exit(&e->lock);
}

static void
schedule_slot(struct cixvpu_acpi_runtime_irq *e, unsigned int i)
{
	struct cixvpu_runtime_slot *s = &e->slots[i];
	if (!s->queued) {
		s->queued = true;
		workqueue_enqueue(e->wq, &s->work, NULL);
	}
}

static void
irq_mask(struct cixvpu_acpi_runtime_irq *e)
{
	if (!e->masked) {
		intr_mask(e->interrupt);
		e->masked = true;
	}
}

static void
irq_fault(struct cixvpu_acpi_runtime_irq *e)
{
	if (e->fault)
		return;
	e->fault = true;
	irq_mask(e);
	for (unsigned int i = 0; i < CIX_IRQ_SLOTS; i++)
		if ((e->active & ~e->quiet) & (1U << i))
			schedule_slot(e, i);
}

static int
irq_handler(void *context)
{
	struct cixvpu_acpi_runtime_irq *e = context;
	mutex_enter(&e->lock);
	uint32_t pending = e->masked ? 0 : irq_read(e, CIX_IRQ_RAW);
	if (pending != 0) {
		bool valid = (pending & ~(e->active & ~e->quiet)) == 0;
		for (unsigned int i = 0; valid && i < CIX_IRQ_SLOTS; i++)
			if (pending & (1U << i))
				valid = slot_owned(e, i, e->slots[i].root);
		if (!valid) {
			/* An unknown source stays intact for the exclusive owner.
			 * Mask the level line once and fail all current sessions. */
			irq_fault(e);
		} else {
			for (unsigned int i = 0; i < CIX_IRQ_SLOTS; i++) {
				if ((pending & (1U << i)) == 0)
					continue;
				irq_write(e, CIX_LSID_BASE(i) + CIX_LSID_IRQVE, 0);
				schedule_slot(e, i);
			}
		}
	}
	mutex_exit(&e->lock);
	return pending != 0;
}

int
cixvpu_runtime_irq_create(const struct cixvpu_acpi_control *c,
    const struct cixvpu_resources *res, struct cixvpu_acpi_runtime_irq **out)
{
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (c == NULL || c->dev == NULL || out == NULL || res == NULL)
		return EINVAL;
	if (*out != NULL)
		return EBUSY;
	if (cixvpu_resources_validate(res) != CIXVPU_RESOURCE_OK ||
	    !c->started || !c->power_attempted || !c->clock_attempted ||
	    c->reset_safe || c->power_released_fault || !c->mapped ||
	    !c->report.identity_valid || c->report.id != 0x56648002 ||
	    c->report.svn != 0xe0c1afe1 || c->report.nlsid != CIX_IRQ_SLOTS ||
	    c->span < CIX_LSID_BASE(CIX_IRQ_SLOTS - 1) + CIX_LSID_IRQHOST + 4)
		return ENOTSUP;
	struct cixvpu_acpi_runtime_irq *e = kmem_zalloc(sizeof(*e), KM_SLEEP);
	e->control = c;
	e->masked = true;
	mutex_init(&e->lock, MUTEX_DEFAULT, IPL_VM);
	int error = workqueue_create(&e->wq, "cixirq", irq_work, e,
	    PRI_NONE, IPL_VM, WQ_MPSAFE);
	if (error == 0) {
		e->interrupt = intr_establish_xname_masked(res->irq, IPL_VM,
		    IST_LEVEL | IST_MPSAFE, irq_handler, e, device_xname(c->dev));
		if (e->interrupt == NULL) {
			error = EBUSY;
			workqueue_destroy(e->wq);
		}
	}
	if (error != 0) {
		mutex_destroy(&e->lock);
		kmem_free(e, sizeof(*e));
		return error;
	}
	*out = e;
	return 0;
}

int
cixvpu_runtime_irq_bind(struct cixvpu_acpi_runtime_irq *e, unsigned int i,
    uint32_t root, cixvpu_runtime_wake wake, void *cookie, uint64_t *out)
{
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (e == NULL || i >= CIX_IRQ_SLOTS || root == 0 || wake == NULL || out == NULL)
		return EINVAL;
	struct cixvpu_runtime_slot *s = &e->slots[i];
	int error = 0;
	mutex_enter(&e->lock);
	if (e->fault)
		error = EIO;
	else if (e->quiet)
		error = EBUSY;
	else if (e->sequence == UINT64_MAX)
		error = EOVERFLOW;
	else if (s->generation != 0 || !slot_owned(e, i, root) ||
	    irq_read(e, CIX_LSID_BASE(i) + CIX_LSID_TERM) != 0 ||
	    (irq_read(e, CIX_IRQ_RAW) & ~e->active) != 0)
		error = EBUSY;
	else {
		s->root = root;
		s->generation = ++e->sequence;
		s->cookie = cookie;
		s->wake = wake;
		e->active |= 1U << i;
		*out = s->generation;
		if (e->masked) {
			e->masked = false;
			intr_unmask(e->interrupt);
		}
	}
	mutex_exit(&e->lock);
	return error;
}

int
cixvpu_runtime_irq_notify(struct cixvpu_acpi_runtime_irq *e, unsigned int i,
    uint64_t generation)
{
	if (e == NULL || i >= CIX_IRQ_SLOTS || generation == 0)
		return EINVAL;
	int error = 0;
	mutex_enter(&e->lock);
	struct cixvpu_runtime_slot *s = &e->slots[i];
	if (s->generation != generation || s->wake == NULL)
		error = ESTALE;
	else if (e->fault || !slot_owned(e, i, s->root)) {
		irq_fault(e);
		error = EIO;
	} else if (irq_read(e, CIX_LSID_BASE(i) + CIX_LSID_TERM) != 0) {
		error = EBUSY;
	} else {
		irq_write(e, CIX_LSID_BASE(i) + CIX_LSID_IRQHOST, 1);
	}
	mutex_exit(&e->lock);
	return error;
}

int
cixvpu_runtime_irq_quiet(struct cixvpu_acpi_runtime_irq *e, unsigned int i,
    uint64_t generation)
{
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (e == NULL || i >= CIX_IRQ_SLOTS || generation == 0)
		return EINVAL;
	struct cixvpu_runtime_slot *s = &e->slots[i];
	mutex_enter(&e->lock);
	int error = 0;
	if (s->generation != generation)
		error = ESTALE;
	else if (e->worker == curlwp)
		error = EDEADLK;
	else if ((e->active & (1U << i)) == 0)
		error = ESTALE;
	if (error != 0) {
		mutex_exit(&e->lock);
		return error;
	}
	/* Suppress future work for this generation before joining callbacks.
	 * A live peer still owns its interrupt source on the same level line. */
	e->quiet |= 1U << i;
	if ((e->active & ~e->quiet) == 0)
		irq_mask(e);
	s->wake = NULL;
	mutex_exit(&e->lock);
	xc_barrier(0);
	workqueue_wait(e->wq, &s->work);
	mutex_enter(&e->lock);
	s->cookie = NULL;
	mutex_exit(&e->lock);
	return 0;
}

int
cixvpu_runtime_irq_status(struct cixvpu_acpi_runtime_irq *e, unsigned int i,
    uint64_t generation)
{
	if (e == NULL || i >= CIX_IRQ_SLOTS || generation == 0)
		return EINVAL;
	int error = 0;
	mutex_enter(&e->lock);
	if (e->slots[i].generation != generation || (e->active & (1U << i)) == 0)
		error = ESTALE;
	else if (e->fault)
		error = EIO;
	mutex_exit(&e->lock);
	return error;
}

int
cixvpu_runtime_irq_unbind(struct cixvpu_acpi_runtime_irq *e, unsigned int i,
    uint64_t generation)
{
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (e == NULL || i >= CIX_IRQ_SLOTS || generation == 0)
		return EINVAL;
	const bus_size_t base = CIX_LSID_BASE(i);
	struct cixvpu_runtime_slot *s = &e->slots[i];
	mutex_enter(&e->lock);
	if (e->worker == curlwp) {
		mutex_exit(&e->lock);
		return EDEADLK;
	}
	if (s->generation != generation) {
		mutex_exit(&e->lock);
		return ESTALE;
	}
	if (irq_read(e, base + CIX_LSID_ALLOC) != 0 ||
	    irq_read(e, base + CIX_LSID_SCHED) != 0 ||
	    irq_read(e, base + CIX_LSID_TERM) != 0 ||
	    (irq_read(e, CIX_IRQ_RAW) & (1U << i)) != 0) {
		mutex_exit(&e->lock);
		return EBUSY;
	}
	s->wake = NULL;
	e->active &= ~(1U << i);
	if ((e->active & ~e->quiet) == 0)
		irq_mask(e);
	mutex_exit(&e->lock);
	workqueue_wait(e->wq, &s->work);
	mutex_enter(&e->lock);
	s->cookie = NULL;
	s->generation = 0;
	s->root = 0;
	e->quiet &= ~(1U << i);
	mutex_exit(&e->lock);
	return 0;
}

int
cixvpu_runtime_irq_destroy(struct cixvpu_acpi_runtime_irq **owned)
{
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (owned == NULL || *owned == NULL)
		return EINVAL;
	struct cixvpu_acpi_runtime_irq *e = *owned;
	mutex_enter(&e->lock);
	if (e->active != 0) {
		mutex_exit(&e->lock);
		return EBUSY;
	}
	irq_mask(e);
	mutex_exit(&e->lock);
	/* The PIC unlinks the handler, then drains all pre-existing dispatches
	 * with xc_barrier before intr_disestablish returns. */
	intr_disestablish(e->interrupt);
	workqueue_destroy(e->wq);
	mutex_destroy(&e->lock);
	kmem_free(e, sizeof(*e));
	*owned = NULL;
	return 0;
}
