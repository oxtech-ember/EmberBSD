/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * Messages between the driver and the firmware.  sc_lock serializes the
 * callers, thus one synchronous command is in flight.  The receive side
 * runs in the interrupt handler and copies what it needs.  It treats all
 * addresses from the device as untrusted.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/kernel.h>
#include <sys/proc.h>
#include <sys/systm.h>

#include "ivpuvar.h"

#define IPC_BUF_SIZE		(16 * 1024)
#define IPC_CHAN_BOOT		0x3ff
#define IPC_BOOT_MAGIC		0x424f4f54
#define IPC_HDR_FREE		0
#define IPC_HDR_ALLOCATED	1
#define IPC_NODE_HOST		0
#define IPC_NODE_NPU		1
#define IPC_MSG_OFFSET		64
#define IPC_DRAIN_MAX		256

/* The firmware ABI of one transfer. */
struct ivpu_ipc_hdr {
	uint32_t	data_addr;
	uint32_t	data_size;
	uint16_t	channel;
	uint8_t		src_node;
	uint8_t		dst_node;
	uint8_t		status;
} __packed __aligned(64);
__CTASSERT(sizeof(struct ivpu_ipc_hdr) == 64);
__CTASSERT(IPC_MSG_OFFSET + sizeof(struct vpu_ipc_msg) <= IPC_BUF_SIZE);

int
ivpu_ipc_init(struct ivpu_softc *sc)
{
	int error;

	error = ivpu_gbuf_alloc(sc, IPC_BUF_SIZE, &sc->sc_ipc_tx);
	if (error)
		return error;
	error = ivpu_gbuf_alloc(sc, IPC_BUF_SIZE, &sc->sc_ipc_rx);
	if (error)
		ivpu_gbuf_free(sc, &sc->sc_ipc_tx);
	return error;
}

void
ivpu_ipc_fini(struct ivpu_softc *sc)
{

	ivpu_gbuf_free(sc, &sc->sc_ipc_rx);
	ivpu_gbuf_free(sc, &sc->sc_ipc_tx);
}

/* Forget all messages.  The device is stopped. */
void
ivpu_ipc_reset(struct ivpu_softc *sc)
{

	memset(sc->sc_ipc_tx.mem.kva, 0, sc->sc_ipc_tx.mem.size);
	memset(sc->sc_ipc_rx.mem.kva, 0, sc->sc_ipc_rx.mem.size);
	mutex_spin_enter(&sc->sc_intr_lock);
	sc->sc_wait_request = 0;
	sc->sc_reply_valid = false;
	sc->sc_ncompletions = 0;
	sc->sc_completion_lost = false;
	sc->sc_events = 0;
	mutex_spin_exit(&sc->sc_intr_lock);
}

/* Return the kernel address of [addr, addr + size) in the receive buffer. */
static void *
ivpu_ipc_rx_ptr(struct ivpu_softc *sc, uint32_t addr, size_t size)
{
	const uint64_t start = sc->sc_ipc_rx.vaddr;
	const uint64_t len = sc->sc_ipc_rx.mem.size;

	if (addr < start || (addr & 63) != 0 || size > len ||
	    addr - start > len - size)
		return NULL;
	return (uint8_t *)sc->sc_ipc_rx.mem.kva + (addr - start);
}

static bool
ivpu_ipc_receive_one(struct ivpu_softc *sc, uint32_t addr)
{
	struct ivpu_ipc_hdr *hdr;
	struct vpu_ipc_msg *ring, msg;
	bool boot = false;

	KASSERT(mutex_owned(&sc->sc_intr_lock));

	hdr = ivpu_ipc_rx_ptr(sc, addr, sizeof(*hdr));
	if (hdr == NULL) {
		printf("%s: bad message address %#x\n",
		    device_xname(sc->sc_dev), addr);
		return false;
	}
	membar_acquire();

	if (hdr->channel == IPC_CHAN_BOOT) {
		boot = hdr->data_addr == IPC_BOOT_MAGIC;
		goto done;
	}
	ring = ivpu_ipc_rx_ptr(sc, hdr->data_addr, sizeof(msg));
	if (ring == NULL) {
		printf("%s: bad message data address %#x\n",
		    device_xname(sc->sc_dev), hdr->data_addr);
		goto done;
	}
	memcpy(&msg, ring, sizeof(msg));
	ring->status = VPU_IPC_MSG_FREE;

	if (msg.type == VPU_IPC_MSG_JOB_DONE) {
		if (sc->sc_ncompletions == IVPU_COMPLETIONS) {
			sc->sc_completion_lost = true;
		} else {
			struct ivpu_completion *c =
			    &sc->sc_completions[sc->sc_ncompletions++];

			c->job_id = msg.payload.job_done.job_id;
			c->status = msg.payload.job_done.job_status;
		}
		sc->sc_work_pending = true;
		cv_signal(&sc->sc_work_cv);
	} else if (sc->sc_wait_request != 0 &&
	    msg.request_id == sc->sc_wait_request &&
	    msg.type == sc->sc_wait_type) {
		sc->sc_reply = msg;
		sc->sc_reply_valid = true;
		cv_broadcast(&sc->sc_ipc_cv);
	}
done:
	membar_release();
	hdr->status = IPC_HDR_FREE;
	return boot;
}

/* Drain the receive FIFO.  Return true if the boot message arrived. */
static bool
ivpu_ipc_drain(struct ivpu_softc *sc)
{
	bool boot = false;
	unsigned n;

	KASSERT(mutex_owned(&sc->sc_intr_lock));

	for (n = 0; n < IPC_DRAIN_MAX && ivpu_hw_ipc_rx_pending(sc); n++)
		boot |= ivpu_ipc_receive_one(sc, ivpu_hw_ipc_rx_pop(sc));
	return boot;
}

void
ivpu_ipc_intr(struct ivpu_softc *sc)
{

	(void)ivpu_ipc_drain(sc);
}

/* The interrupts are still off: poll for the first message. */
int
ivpu_ipc_wait_boot(struct ivpu_softc *sc)
{
	const time_t end = ivpu_uptime_ms() + IVPU_TIMEOUT_BOOT;
	bool boot, last = false;

	for (;;) {
		mutex_spin_enter(&sc->sc_intr_lock);
		boot = ivpu_ipc_drain(sc);
		mutex_spin_exit(&sc->sc_intr_lock);
		if (boot)
			return 0;
		if (last)
			return ETIMEDOUT;
		last = ivpu_uptime_ms() >= end;
		kpause("ivpuboot", false, 1, NULL);
	}
}

/*
 * Send "req" and wait for the reply of type "rtype" with the same request
 * identifier.
 */
int
ivpu_ipc_call(struct ivpu_softc *sc, struct vpu_ipc_msg *req, uint32_t rtype,
    struct vpu_ipc_msg *resp)
{
	uint8_t *tx = sc->sc_ipc_tx.mem.kva;
	struct ivpu_ipc_hdr *hdr = (struct ivpu_ipc_hdr *)tx;
	const time_t end = ivpu_uptime_ms() + IVPU_TIMEOUT_JSM;
	uint32_t result = VPU_JSM_STATUS_SUCCESS;
	int error = 0;

	KASSERT(mutex_owned(&sc->sc_lock));

	if (++sc->sc_request_id == 0)
		sc->sc_request_id = 1;
	req->request_id = sc->sc_request_id;
	req->status = VPU_IPC_MSG_ALLOCATED;
	memcpy(tx + IPC_MSG_OFFSET, req, sizeof(*req));

	memset(hdr, 0, sizeof(*hdr));
	hdr->data_addr = sc->sc_ipc_tx.vaddr + IPC_MSG_OFFSET;
	hdr->data_size = sizeof(*req);
	hdr->channel = VPU_IPC_CHAN_ASYNC_CMD;
	hdr->src_node = IPC_NODE_HOST;
	hdr->dst_node = IPC_NODE_NPU;
	hdr->status = IPC_HDR_ALLOCATED;

	mutex_spin_enter(&sc->sc_intr_lock);
	sc->sc_wait_request = req->request_id;
	sc->sc_wait_type = rtype;
	sc->sc_reply_valid = false;
	mutex_spin_exit(&sc->sc_intr_lock);

	ivpu_hw_ipc_tx(sc, sc->sc_ipc_tx.vaddr);

	mutex_spin_enter(&sc->sc_intr_lock);
	while (!sc->sc_reply_valid) {
		const time_t left = end - ivpu_uptime_ms();

		if (left <= 0) {
			error = ETIMEDOUT;
			break;
		}
		(void)cv_timedwait(&sc->sc_ipc_cv, &sc->sc_intr_lock,
		    uimax(1, mstohz(left)));
	}
	sc->sc_wait_request = 0;
	if (error == 0) {
		result = sc->sc_reply.result;
		if (result != VPU_JSM_STATUS_SUCCESS)
			error = EIO;
		if (resp != NULL)
			*resp = sc->sc_reply;
	}
	mutex_spin_exit(&sc->sc_intr_lock);

	if (result != VPU_JSM_STATUS_SUCCESS) {
		IVPU_ERR(sc, "firmware command %#x failed: result %#x",
		    (unsigned)req->type, result);
	} else if (error) {
		IVPU_ERR(sc, "firmware command %#x failed: %d",
		    (unsigned)req->type, error);
	}
	return error;
}

int
ivpu_ipc_heartbeat(struct ivpu_softc *sc, uint64_t *heartbeat)
{
	struct vpu_ipc_msg req, resp;
	int error;

	memset(&req, 0, sizeof(req));
	req.type = VPU_IPC_MSG_QUERY_ENGINE_HB;
	req.payload.query_engine_hb.engine_idx = VPU_ENGINE_COMPUTE;
	error = ivpu_ipc_call(sc, &req, VPU_IPC_MSG_QUERY_ENGINE_HB_DONE,
	    &resp);
	if (error == 0)
		*heartbeat = resp.payload.query_engine_hb_done.heartbeat;
	return error;
}
