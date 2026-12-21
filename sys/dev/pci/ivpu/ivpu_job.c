/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * Job queues with the firmware hardware scheduler: registration, submission,
 * completion, timeout, cancel and release.  All functions run with sc_lock
 * held.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/kmem.h>
#include <sys/proc.h>
#include <sys/systm.h>

#include "ivpuvar.h"

#define IVPU_BAND_COUNT		VPU_JOB_SCHEDULING_PRIORITY_BAND_COUNT
__CTASSERT(IVPU_BAND_COUNT == IVPU_NUM_PRIORITIES);

/* Userland priority 0 (default) to 4 (realtime) as a firmware band. */
static const uint8_t ivpu_priority_band[] = {
	VPU_JOB_SCHEDULING_PRIORITY_BAND_NORMAL,
	VPU_JOB_SCHEDULING_PRIORITY_BAND_IDLE,
	VPU_JOB_SCHEDULING_PRIORITY_BAND_NORMAL,
	VPU_JOB_SCHEDULING_PRIORITY_BAND_FOCUS,
	VPU_JOB_SCHEDULING_PRIORITY_BAND_REALTIME,
};

#define IVPU_QUEUE_SLOTS						\
	((IVPU_CMDQ_SIZE - sizeof(struct vpu_job_queue_header)) /	\
	    sizeof(union vpu_jobq_slot))

/* Tell the firmware how to share time between the priority bands. */
int
ivpu_job_setup_firmware(struct ivpu_softc *sc)
{
	static const struct {
		uint32_t grace, process_grace, quantum;
	} band[IVPU_BAND_COUNT] = {
		[VPU_JOB_SCHEDULING_PRIORITY_BAND_IDLE] =
		    { 0, 50000, 160000 },
		[VPU_JOB_SCHEDULING_PRIORITY_BAND_NORMAL] =
		    { 50000, 50000, 300000 },
		[VPU_JOB_SCHEDULING_PRIORITY_BAND_FOCUS] =
		    { 50000, 50000, 200000 },
		[VPU_JOB_SCHEDULING_PRIORITY_BAND_REALTIME] =
		    { 0, 50000, 200000 },
	};
	struct vpu_ipc_msg req;
	unsigned i;

	memset(&req, 0, sizeof(req));
	req.type = VPU_IPC_MSG_SET_PRIORITY_BAND_SETUP;
	for (i = 0; i < IVPU_BAND_COUNT; i++) {
		req.payload.hws_priority_band_setup.grace_period[i] =
		    band[i].grace;
		req.payload.hws_priority_band_setup.process_grace_period[i] =
		    band[i].process_grace;
		req.payload.hws_priority_band_setup.process_quantum[i] =
		    band[i].quantum;
	}
	req.payload.hws_priority_band_setup.normal_band_percentage = 10;
	return ivpu_ipc_call(sc, &req, VPU_IPC_MSG_SET_PRIORITY_BAND_SETUP_RSP,
	    NULL);
}

static int
ivpu_db_alloc(struct ivpu_softc *sc, uint32_t *dbp)
{
	unsigned n;

	for (n = IVPU_DB_MIN; n <= IVPU_DB_MAX; n++) {
		if ((sc->sc_db_map[n / 64] & __BIT(n % 64)) == 0) {
			sc->sc_db_map[n / 64] |= __BIT(n % 64);
			*dbp = n;
			return 0;
		}
	}
	return EBUSY;
}

static void
ivpu_db_free(struct ivpu_softc *sc, uint32_t db)
{

	sc->sc_db_map[db / 64] &= ~__BIT(db % 64);
}

/* Free the memory of a queue that the firmware does not know any more. */
static void
ivpu_cmdq_free(struct ivpu_softc *sc, struct ivpu_ctx *ctx,
    struct ivpu_cmdq *cq)
{

	if (!cq->allocated)
		return;
	if (cq->preempt1 != NULL)
		ivpu_bo_rele(sc, ctx, cq->preempt1);
	if (cq->preempt2 != NULL)
		ivpu_bo_rele(sc, ctx, cq->preempt2);
	ivpu_gbuf_free(sc, &cq->buf);
	ivpu_db_free(sc, cq->db);
	memset(cq, 0, sizeof(*cq));
}

static int
ivpu_cmdq_alloc(struct ivpu_softc *sc, struct ivpu_ctx *ctx,
    struct ivpu_cmdq *cq)
{
	int error;

	if (cq->allocated)
		return 0;

	error = ivpu_db_alloc(sc, &cq->db);
	if (error)
		return error;
	error = ivpu_gbuf_alloc(sc, IVPU_CMDQ_SIZE, &cq->buf);
	if (error) {
		ivpu_db_free(sc, cq->db);
		return error;
	}
	cq->allocated = true;
	cq->id = ++sc->sc_cmdq_seq;

	if (sc->sc_fw.primary_preempt_size != 0) {
		error = ivpu_bo_create(sc, ctx, sc->sc_fw.primary_preempt_size,
		    0, false, &cq->preempt1);
		if (error)
			goto fail;
	}
	if (sc->sc_fw.secondary_preempt_size != 0) {
		error = ivpu_bo_create(sc, ctx,
		    sc->sc_fw.secondary_preempt_size, IVPU_BO_DMA_MEM, false,
		    &cq->preempt2);
		if (error)
			goto fail;
	}
	return 0;

fail:
	ivpu_cmdq_free(sc, ctx, cq);
	return error;
}

/* Remove a queue from the firmware. */
static int
ivpu_cmdq_remove(struct ivpu_softc *sc, struct ivpu_ctx *ctx,
    struct ivpu_cmdq *cq)
{
	struct vpu_ipc_msg req;
	int error;

	if (cq->registered) {
		memset(&req, 0, sizeof(req));
		req.type = VPU_IPC_MSG_UNREGISTER_DB;
		req.payload.unregister_db.db_idx = cq->db;
		error = ivpu_ipc_call(sc, &req,
		    VPU_IPC_MSG_UNREGISTER_DB_DONE, NULL);
		if (error)
			return error;
	}
	memset(&req, 0, sizeof(req));
	req.type = VPU_IPC_MSG_DESTROY_CMD_QUEUE;
	req.payload.hws_destroy_cmdq.host_ssid = ctx->ssid;
	req.payload.hws_destroy_cmdq.cmdq_id = cq->id;
	return ivpu_ipc_call(sc, &req, VPU_IPC_MSG_DESTROY_CMD_QUEUE_RSP,
	    NULL);
}

static int
ivpu_cmdq_register(struct ivpu_softc *sc, struct ivpu_ctx *ctx,
    struct ivpu_cmdq *cq, unsigned band)
{
	struct vpu_ipc_msg req;
	int error;

	if (cq->registered)
		return 0;

	memset(cq->buf.mem.kva, 0, cq->buf.mem.size);
	membar_sync();

	memset(&req, 0, sizeof(req));
	req.type = VPU_IPC_MSG_CREATE_CMD_QUEUE;
	req.payload.hws_create_cmdq.process_id = curproc->p_pid;
	req.payload.hws_create_cmdq.host_ssid = ctx->ssid;
	req.payload.hws_create_cmdq.engine_idx = VPU_ENGINE_COMPUTE;
	req.payload.hws_create_cmdq.cmdq_group = ctx->ssid;
	req.payload.hws_create_cmdq.cmdq_id = cq->id;
	req.payload.hws_create_cmdq.cmdq_base = cq->buf.vaddr;
	req.payload.hws_create_cmdq.cmdq_size = cq->buf.mem.size;
	error = ivpu_ipc_call(sc, &req, VPU_IPC_MSG_CREATE_CMD_QUEUE_RSP, NULL);
	if (error)
		return error;

	memset(&req, 0, sizeof(req));
	req.type = VPU_IPC_MSG_SET_CONTEXT_SCHED_PROPERTIES;
	req.payload.hws_set_context_sched_properties.host_ssid = ctx->ssid;
	req.payload.hws_set_context_sched_properties.cmdq_id = cq->id;
	req.payload.hws_set_context_sched_properties.priority_band = band;
	req.payload.hws_set_context_sched_properties.context_quantum = 20000;
	req.payload.hws_set_context_sched_properties.grace_period_same_priority =
	    10000;
	error = ivpu_ipc_call(sc, &req,
	    VPU_IPC_MSG_SET_CONTEXT_SCHED_PROPERTIES_RSP, NULL);
	if (error)
		goto remove;

	memset(&req, 0, sizeof(req));
	req.type = VPU_IPC_MSG_HWS_REGISTER_DB;
	req.payload.hws_register_db.db_id = cq->db;
	req.payload.hws_register_db.host_ssid = ctx->ssid;
	req.payload.hws_register_db.cmdq_id = cq->id;
	req.payload.hws_register_db.cmdq_base = cq->buf.vaddr;
	req.payload.hws_register_db.cmdq_size = cq->buf.mem.size;
	error = ivpu_ipc_call(sc, &req, VPU_IPC_MSG_REGISTER_DB_DONE, NULL);
	if (error)
		goto remove;

	cq->registered = true;
	return 0;

remove:
	/* The firmware must not keep a queue of memory that can go. */
	if (ivpu_cmdq_remove(sc, ctx, cq) != 0)
		ivpu_recover(sc, "command queue removal failed");
	return error;
}

static uint32_t
ivpu_job_new_id(struct ivpu_softc *sc, const struct ivpu_ctx *ctx)
{
	struct ivpu_job *job;
	uint32_t id;

	/* At most 252 jobs per context are queued: a free number exists. */
	do {
		id = ((ctx->ssid - 1) << 8) | (++sc->sc_job_seq & 0xff);
		TAILQ_FOREACH(job, &sc->sc_jobs, link) {
			if (job->id == id)
				break;
		}
	} while (job != NULL);
	return id;
}

static int
ivpu_cmdq_push(struct ivpu_softc *sc, struct ivpu_cmdq *cq,
    uint32_t job_id, uint64_t batch)
{
	struct vpu_job_queue *q = cq->buf.mem.kva;
	const uint32_t tail = q->header.tail;
	const uint32_t next = (tail + 1) % IVPU_QUEUE_SLOTS;
	struct vpu_job *slot;

	/* "head" comes from the device. */
	if (tail >= IVPU_QUEUE_SLOTS)
		return EIO;
	if (next == *(volatile uint32_t *)&q->header.head)
		return EBUSY;

	slot = &q->slot[tail].job;
	memset(slot, 0, sizeof(*slot));
	slot->batch_buf_addr = batch;
	slot->job_id = job_id;
	if (cq->preempt1 != NULL) {
		slot->primary_preempt_buf_addr = cq->preempt1->vaddr;
		slot->primary_preempt_buf_size = cq->preempt1->size;
	}
	if (cq->preempt2 != NULL) {
		slot->secondary_preempt_buf_addr = cq->preempt2->vaddr;
		slot->secondary_preempt_buf_size = cq->preempt2->size;
	}
	membar_producer();
	q->header.tail = next;
	membar_sync();
	ivpu_hw_doorbell(sc, cq->db);
	return 0;
}

int
ivpu_job_submit(struct ivpu_softc *sc, struct ivpu_ctx *ctx,
    const struct ivpu_submit *args, const uint32_t *handles)
{
	struct ivpu_job *job;
	struct ivpu_cmdq *cq;
	unsigned band, i;
	int error;

	KASSERT(mutex_owned(&sc->sc_lock));

	if (sc->sc_stage != IVPU_STAGE_RUN)
		return ENODEV;
	if (ctx->faulty)
		return EIO;
	if (args->engine != IVPU_ENGINE_COMPUTE || args->flags != 0 ||
	    args->priority >= __arraycount(ivpu_priority_band))
		return EINVAL;

	job = kmem_zalloc(sizeof(*job), KM_SLEEP);
	job->ctx = ctx;
	job->nbos = args->buffer_count;
	job->bos = kmem_zalloc(job->nbos * sizeof(*job->bos), KM_SLEEP);
	error = ENOENT;
	for (i = 0; i < job->nbos; i++) {
		job->bos[i] = ivpu_bo_lookup(ctx, handles[i]);
		if (job->bos[i] == NULL)
			goto fail;
	}
	error = EINVAL;
	if ((args->commands_offset & 7) != 0 ||
	    args->commands_offset >= job->bos[0]->size)
		goto fail;

	band = ivpu_priority_band[args->priority];
	cq = &ctx->cmdq[band];
	error = ivpu_cmdq_alloc(sc, ctx, cq);
	if (error)
		goto fail;
	error = ivpu_cmdq_register(sc, ctx, cq, band);
	if (error) {
		ivpu_recover(sc, "command queue registration failed");
		goto fail;
	}

	job->id = ivpu_job_new_id(sc, ctx);
	job->started_ms = ivpu_uptime_ms();
	if (TAILQ_EMPTY(&sc->sc_jobs)) {
		sc->sc_tdr_checked_ms = job->started_ms;
		sc->sc_tdr_heartbeat = 0;
	}
	error = ivpu_cmdq_push(sc, cq, job->id,
	    job->bos[0]->vaddr + args->commands_offset);
	if (error)
		goto fail;

	/* Completion needs sc_lock, thus it cannot overtake this. */
	for (i = 0; i < job->nbos; i++) {
		job->bos[i]->refs++;
		job->bos[i]->busy++;
	}
	ctx->njobs++;
	TAILQ_INSERT_TAIL(&sc->sc_jobs, job, link);
	return 0;

fail:
	kmem_free(job->bos, job->nbos * sizeof(*job->bos));
	kmem_free(job, sizeof(*job));
	return error;
}

static void
ivpu_job_finish(struct ivpu_softc *sc, struct ivpu_job *job, uint32_t status)
{
	struct ivpu_ctx *ctx = job->ctx;
	unsigned i;

	TAILQ_REMOVE(&sc->sc_jobs, job, link);
	job->bos[0]->job_status = status;
	for (i = 0; i < job->nbos; i++) {
		job->bos[i]->busy--;
		ivpu_bo_rele(sc, ctx, job->bos[i]);
	}
	ctx->njobs--;
	sc->sc_jobs_done++;
	kmem_free(job->bos, job->nbos * sizeof(*job->bos));
	kmem_free(job, sizeof(*job));
	cv_broadcast(&sc->sc_job_cv);
}

/* A completion message.  The job identifier comes from the device. */
void
ivpu_job_complete(struct ivpu_softc *sc, uint32_t job_id, uint32_t status)
{
	struct ivpu_job *job;

	TAILQ_FOREACH(job, &sc->sc_jobs, link) {
		if (job->id == job_id) {
			/* Its context cannot submit again. */
			if (status ==
			    VPU_JSM_STATUS_MVNCI_CONTEXT_VIOLATION_HW)
				job->ctx->faulty = true;
			ivpu_job_finish(sc, job, status);
			return;
		}
	}
}

void
ivpu_job_abort_all(struct ivpu_softc *sc)
{
	struct ivpu_job *job;

	while ((job = TAILQ_FIRST(&sc->sc_jobs)) != NULL)
		ivpu_job_finish(sc, job, IVPU_JOB_STATUS_ABORTED);
}

/* The firmware restarted or stopped: it knows no queue. */
void
ivpu_job_reset_queues(struct ivpu_softc *sc)
{
	struct ivpu_ctx *ctx;
	unsigned i;

	LIST_FOREACH(ctx, &sc->sc_ctxs, link) {
		for (i = 0; i < IVPU_NUM_PRIORITIES; i++)
			ctx->cmdq[i].registered = false;
	}
}

/*
 * A job can run long if the engine heartbeat advances, but not longer than
 * the inference limit.
 */
bool
ivpu_job_timed_out(struct ivpu_softc *sc)
{
	struct ivpu_job *job = TAILQ_FIRST(&sc->sc_jobs);
	const time_t now = ivpu_uptime_ms();
	uint64_t heartbeat;

	if (job == NULL || sc->sc_stage != IVPU_STAGE_RUN)
		return false;
	if (now - job->started_ms > IVPU_TIMEOUT_INFERENCE)
		return true;
	if (now - sc->sc_tdr_checked_ms < IVPU_TIMEOUT_TDR)
		return false;
	sc->sc_tdr_checked_ms = now;
	if (ivpu_ipc_heartbeat(sc, &heartbeat) != 0 ||
	    heartbeat == sc->sc_tdr_heartbeat)
		return true;
	sc->sc_tdr_heartbeat = heartbeat;
	return false;
}

/*
 * The owner of the context goes away: stop its work, remove its queues.
 * With hardware scheduling the removal of the queues is all that the firmware
 * needs.  SSID_RELEASE belongs to OS scheduling, and the firmware rejects it.
 */
void
ivpu_job_ctx_release(struct ivpu_softc *sc, struct ivpu_ctx *ctx)
{
	const time_t end = ivpu_uptime_ms() + IVPU_TIMEOUT_TDR;
	unsigned i;
	int error = 0;

	while (ctx->njobs != 0 && ivpu_uptime_ms() < end) {
		(void)cv_timedwait(&sc->sc_job_cv, &sc->sc_lock,
		    mstohz(100));
	}
	/* Only a restart removes running work for certain. */
	if (ctx->njobs != 0)
		ivpu_recover(sc, "context closed with unfinished jobs");

	for (i = 0; i < IVPU_NUM_PRIORITIES; i++) {
		struct ivpu_cmdq *cq = &ctx->cmdq[i];

		if (cq->registered && sc->sc_stage == IVPU_STAGE_RUN &&
		    error == 0)
			error = ivpu_cmdq_remove(sc, ctx, cq);
	}
	/* The memory can go only when the firmware forgot the context. */
	if (error)
		ivpu_recover(sc, "context release failed");
	if (sc->sc_dead)
		return;

	for (i = 0; i < IVPU_NUM_PRIORITIES; i++)
		ivpu_cmdq_free(sc, ctx, &ctx->cmdq[i]);
}
