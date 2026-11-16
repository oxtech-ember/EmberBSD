/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the calls in dist618/drm/i915/i915_irq.c and i915_driver.c, the 5.6
 * port's pci/drm_pci.c (drm_pci_request_irq and drm_pci_free_irq: MSI from the handles of the device, else
 * INTx, IPL_DRM; BSD); the GPL original was not read.
 *
 * The interrupt of a PCI device for the 6.18 sources.  The sources ask the device for its interrupt number
 * (drm618_pci_irq(pdev) stands for pdev->irq): here it is a number of the layer, the place of the device in
 * a table of four; request_irq finds the device by it.  A handler of Linux takes the number and its cookie
 * and answers IRQ_NONE or IRQ_HANDLED; the kernel's takes the cookie and answers non-zero when it handled
 * the interrupt: the adapter in between is drm618_irq_trampoline.  The interrupt is established through
 * a table of two operations, so that the checks can put their own in (drm618_pci.h).  The real ones allocate
 * the MSI vector that pci_enable_msi took, or an INTx handle, and establish at IPL_DRM (MPSAFE): they have been
 * written after the 5.6 port and have not run on a device (nor a VM: there is none with this GPU).
 * One handler for each device: a second one on the same line is refused (-EBUSY), Linux's sharing of a
 * line between drivers is not done.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/bus.h>
#include <sys/intr.h>
#include <sys/kmem.h>
#include <sys/mutex.h>
#include <sys/systm.h>

#include <dev/pci/pcireg.h>
#include <dev/pci/pcivar.h>

#include <drm618_pci.h>
#include <drm618_refused.h>
#include <linux/errno.h>
#include <linux/interrupt.h>
#include <linux/mutex.h>
#include <linux/pci.h>
#include <i915drm618_dev.h>

extern struct mutex drm618_pci_lock;

struct drm618_irqaction {
	irq_handler_t		handler;
	unsigned int		irq;
	void			*dev_id;
	const char		*name;
	void			*cookie;
	struct pci_dev		*pdev;
};

#define	NIRQ	4

static struct {
	struct pci_dev		*pdev;
	struct drm618_irqaction	*act;
} irq_slots[NIRQ];

/* ---- the operations: the kernel's ------------------------------------------------ */

struct real_cookie {
	pci_intr_handle_t	*handles;
	void			*ih;
};

static int
real_establish(struct pci_dev *pdev, int (*func)(void *), void *arg, const char *name, void **cookiep)
{
	const struct pci_attach_args *pa = &pdev->pd_pa;
	pci_intr_handle_t *handles = NULL;
	struct real_cookie *c;
	char intrbuf[PCI_INTRSTR_LEN];
	const char *intrstr;

	if (pdev->msi_enabled) {
		if (pdev->pd_intr_handles == NULL) {
			if (pci_msi_alloc_exact(pa, &handles, 1) != 0) {
				printf("drm618: %s: could not allocate an MSI vector\n", name);
				return -ENOENT;
			}
		} else {
			handles = pdev->pd_intr_handles;
			pdev->pd_intr_handles = NULL;
		}
	} else if (pci_intx_alloc(pa, &handles) != 0) {
		printf("drm618: %s: could not allocate an INTx interrupt\n", name);
		return -ENOENT;
	}
	pci_intr_setattr(pa->pa_pc, &handles[0], PCI_INTR_MPSAFE, true);
	intrstr = pci_intr_string(pa->pa_pc, handles[0], intrbuf, sizeof(intrbuf));
	c = kmem_alloc(sizeof(*c), KM_SLEEP);
	c->handles = handles;
	c->ih = pci_intr_establish_xname(pa->pa_pc, handles[0], IPL_DRM, func, arg, name);
	if (c->ih == NULL) {
		printf("drm618: %s: could not establish the interrupt at %s\n", name, intrstr);
		pci_intr_release(pa->pa_pc, handles, 1);
		kmem_free(c, sizeof(*c));
		return -ENODEV;
	}
	printf("drm618: %s: interrupting at %s\n", name, intrstr);
	*cookiep = c;
	return 0;
}

static void
real_disestablish(struct pci_dev *pdev, void *cookie)
{
	const struct pci_attach_args *pa = &pdev->pd_pa;
	struct real_cookie *c = cookie;

	pci_intr_disestablish(pa->pa_pc, c->ih);
	pci_intr_release(pa->pa_pc, c->handles, 1);
	kmem_free(c, sizeof(*c));
}

static const struct drm618_irq_ops real_ops = {
	.establish = real_establish,
	.disestablish = real_disestablish,
};

static const struct drm618_irq_ops *irq_ops = &real_ops;

const struct drm618_irq_ops *
drm618_irq_set_ops(const struct drm618_irq_ops *ops)
{
	const struct drm618_irq_ops *old = irq_ops;

	irq_ops = ops != NULL ? ops : &real_ops;
	return old;
}

/* ---- numbers, request_irq, free_irq ------------------------------------------------ */

int
drm618_pci_irq(struct pci_dev *pdev)
{
	int i, free = -1, ret = -ENOSPC;

	mutex_lock(&drm618_pci_lock);
	for (i = 0; i < NIRQ; i++) {
		if (irq_slots[i].pdev == pdev) {
			ret = i + 1;
			break;
		}
		if (irq_slots[i].pdev == NULL && free < 0)
			free = i;
	}
	if (i == NIRQ && free >= 0) {
		irq_slots[free].pdev = pdev;
		ret = free + 1;
	}
	mutex_unlock(&drm618_pci_lock);
	return ret;
}

void
drm618_pci_irq_release(struct pci_dev *pdev)
{
	int i;

	mutex_lock(&drm618_pci_lock);
	for (i = 0; i < NIRQ; i++) {
		if (irq_slots[i].pdev != pdev)
			continue;
		if (irq_slots[i].act != NULL)
			printf("drm618: the number of an interrupt that is still established is kept\n");
		else
			irq_slots[i].pdev = NULL;
	}
	mutex_unlock(&drm618_pci_lock);
}

/* the interrupt of the kernel: the handler of Linux, its answer as non-zero for "handled" */
static int
drm618_irq_trampoline(void *arg)
{
	struct drm618_irqaction *a = arg;

	return (*a->handler)(a->irq, a->dev_id) != IRQ_NONE ? 1 : 0;
}

int
request_irq(unsigned int irq, irq_handler_t handler, unsigned long flags __unused,
    const char *name, void *dev_id)
{
	struct drm618_irqaction *a;
	struct pci_dev *pdev;
	int error;

	if (handler == NULL || irq == 0 || irq > NIRQ)
		return -EINVAL;
	a = kmem_zalloc(sizeof(*a), KM_SLEEP);
	a->handler = handler;
	a->irq = irq;
	a->dev_id = dev_id;
	a->name = name;
	mutex_lock(&drm618_pci_lock);
	pdev = irq_slots[irq - 1].pdev;
	if (pdev == NULL) {
		mutex_unlock(&drm618_pci_lock);
		kmem_free(a, sizeof(*a));
		return -EINVAL;
	}
	if (irq_slots[irq - 1].act != NULL) {
		mutex_unlock(&drm618_pci_lock);
		kmem_free(a, sizeof(*a));
		DRM618_REFUSE("a second handler on the interrupt of a device");
		return -EBUSY;
	}
	a->pdev = pdev;
	irq_slots[irq - 1].act = a;		/* the place is taken while the interrupt is established */
	mutex_unlock(&drm618_pci_lock);

	error = (*irq_ops->establish)(pdev, drm618_irq_trampoline, a, name != NULL ? name : "drm618", &a->cookie);
	if (error != 0) {
		mutex_lock(&drm618_pci_lock);
		irq_slots[irq - 1].act = NULL;
		mutex_unlock(&drm618_pci_lock);
		kmem_free(a, sizeof(*a));
		return error;
	}
	return 0;
}

const void *
free_irq(unsigned int irq, void *dev_id)
{
	struct drm618_irqaction *a = NULL;
	const char *name;

	mutex_lock(&drm618_pci_lock);
	if (irq >= 1 && irq <= NIRQ && irq_slots[irq - 1].act != NULL &&
	    irq_slots[irq - 1].act->dev_id == dev_id) {
		a = irq_slots[irq - 1].act;
		irq_slots[irq - 1].act = NULL;
	}
	mutex_unlock(&drm618_pci_lock);
	if (a == NULL) {
		DRM618_REFUSE("no handler of this cookie on that interrupt");
		return NULL;
	}
	(*irq_ops->disestablish)(a->pdev, a->cookie);
	name = a->name;
	kmem_free(a, sizeof(*a));
	return name;
}
