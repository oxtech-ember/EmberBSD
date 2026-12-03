/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _DEV_ACPI_CIXVPU_ACPI_RUNTIME_IRQ_H_
#define _DEV_ACPI_CIXVPU_ACPI_RUNTIME_IRQ_H_

#include <sys/types.h>

struct cixvpu_acpi_control;
struct cixvpu_resources;
struct cixvpu_acpi_runtime_irq;
typedef void (*cixvpu_runtime_wake)(void *, uint64_t, int);

/* The device exclusively owns its powered, mapped MMIO from create to destroy.
 * Its lifecycle lock serializes create, (un)bind, changes to hardware ownership
 * and destroy. Bind after programming the root, before admitting hardware work.
 * The output generation is valid only relative to this engine. A wake runs
 * in process context and may call notify. Do not join a wake from itself.
 * No callback can run after successful unbind. Hardware must already have
 * relinquished that LSID. This join gives no right to reclaim any DMA map. */
int cixvpu_runtime_irq_create(const struct cixvpu_acpi_control *,
    const struct cixvpu_resources *, struct cixvpu_acpi_runtime_irq **);
int cixvpu_runtime_irq_bind(struct cixvpu_acpi_runtime_irq *, unsigned int,
    uint32_t, cixvpu_runtime_wake, void *, uint64_t *);
int cixvpu_runtime_irq_notify(struct cixvpu_acpi_runtime_irq *, unsigned int,
    uint64_t);
/* Exclusive lifecycle stage before ALLOC_FREE. Mask and join hard interrupts
 * and worker callbacks for this generation, preserving the hardware slot and
 * all DMA. Raw pending IRQ and firmware retirement must be checked separately.
 * A successful return permits disposal of the wake cookie even after a fault. */
int cixvpu_runtime_irq_quiet(struct cixvpu_acpi_runtime_irq *, unsigned int,
    uint64_t);
/* A masked or already cleared raw interrupt cannot erase a latched fault.
 * The owning generation remains inspectable after quiet and until unbind. */
int cixvpu_runtime_irq_status(struct cixvpu_acpi_runtime_irq *, unsigned int,
    uint64_t);
int cixvpu_runtime_irq_unbind(struct cixvpu_acpi_runtime_irq *, unsigned int,
    uint64_t);
int cixvpu_runtime_irq_destroy(struct cixvpu_acpi_runtime_irq **);
#endif
