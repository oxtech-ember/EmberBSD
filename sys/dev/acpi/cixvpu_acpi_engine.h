/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _DEV_ACPI_CIXVPU_ACPI_ENGINE_H_
#define _DEV_ACPI_CIXVPU_ACPI_ENGINE_H_

#include <sys/types.h>
#include <sys/device.h>
#include <dev/acpi/cixvpu_acpi_runtime_irq.h>

#define CIXVPU_ENGINE_FLAGS 19U
#define CIXVPU_ENGINE_SESSIONS 2U

struct acpi_attach_args;
struct cixvpu_queue_event;
struct cixvpu_resources;
struct cixvpu_prepared;
struct cixvpu_engine;
struct cixvpu_lease;

/* Process context. Device attach creates one engine. Its owner serializes
 * begin, event and stop, including across separate open files. A wake queues
 * work and returns without entering a frontend or engine lock. The caller
 * keeps wake's cookie live until successful stop and join. Device reset and power are shared until the last
 * hardware context has stopped and both interrupt callbacks have joined. */
int cixvpu_engine_create(device_t, const struct acpi_attach_args *,
    const struct cixvpu_resources *, struct cixvpu_engine **);
bool cixvpu_engine_available(const struct cixvpu_engine *);
int cixvpu_engine_destroy(struct cixvpu_engine **);

/* prepared has been synchronized by cixvpu_frame_prepare_first. On success
 * the lease owns it and the caller retains the borrowed object for its pump.
 * A failed begin keeps either the input, or a quarantined lease. A non-NULL
 * lease on failure holds the device and may still receive a wake. */
int cixvpu_engine_begin(struct cixvpu_engine *, struct cixvpu_prepared **,
    cixvpu_runtime_wake, void *, struct cixvpu_lease **, uint64_t *);
/* Refresh stream JOB quantum under the hardware lock before pumping. */
int cixvpu_engine_job_limit(struct cixvpu_lease *, bool *);
int cixvpu_engine_notify(void *); /* pump cookie is the active lease */
int cixvpu_engine_event(struct cixvpu_lease *, const struct cixvpu_queue_event *);
/* Snapshot public scheduler state under the session lifecycle lock. */
void cixvpu_engine_report_stall(struct cixvpu_lease *);
/* Normal stop follows completion of the last submitted frame. Any incomplete
 * frame or hardware/ownership fault retains the lease and its pages. */
int cixvpu_engine_stop(struct cixvpu_lease **);
#endif
