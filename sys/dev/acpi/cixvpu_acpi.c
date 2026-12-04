/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: original native implementation, AI-assisted. */

#include <sys/param.h>
#include <sys/bus.h>
#include <sys/device.h>
#include <sys/kmem.h>
#include <sys/sha2.h>
#include <sys/systm.h>

#include <dev/acpi/acpireg.h>
#include <dev/acpi/acpivar.h>
#include <dev/acpi/cixvpu_acpi_control.h>
#include <dev/acpi/cixvpu_acpi_boot.h>
#include <dev/firmload.h>
#include <dev/ic/cixvpu_dma.h>
#include <dev/ic/cixvpu_prepare.h>
#include <dev/ic/cixvpu_resources.h>
#if defined(_KERNEL_OPT)
#include "video.h"
#endif
#if defined(NVIDEO) && NVIDEO > 0
#include <dev/acpi/cixvpu_acpi_engine.h>
#include <dev/acpi/cixvpu_acpi_media.h>
#endif

__CTASSERT(CIXVPU_ACPI_FIXED_MEMORY32 == ACPI_RESOURCE_TYPE_FIXED_MEMORY32);
__CTASSERT(CIXVPU_ACPI_EXTENDED_IRQ == ACPI_RESOURCE_TYPE_EXTENDED_IRQ);
__CTASSERT(CIXVPU_ACPI_END_TAG == ACPI_RESOURCE_TYPE_END_TAG);

struct cixvpu_acpi_softc {
#if defined(NVIDEO) && NVIDEO > 0
	struct cixvpu_media *sc_media;
	void *sc_media_fw;
	size_t sc_media_bytes;
#endif
	device_t sc_dev;
	struct acpi_attach_args sc_aa;
	struct cixvpu_resources sc_resources;
	struct cixvpu_acpi_control sc_control;
	/* Retain CPU owners on failed cleanup or after a boot attempt. */
	struct cixvpu_dma *sc_dma, *sc_next_dma, *sc_reopen_dma;
	struct cixvpu_prepared *sc_prepared, *sc_next_prepared, *sc_reopen_prepared;
	struct cixvpu_acpi_boot *sc_boot, *sc_next_boot, *sc_reopen_boot;
	struct cixvpu_boot_report sc_boot_report;
	bool sc_boot_once_invoked;
	unsigned int sc_mode;
	bool sc_probe_ran;
};

static void
cixvpu_acpi_boot_print(device_t self, const struct cixvpu_acpi_softc *sc,
    bool valid)
{
	const struct cixvpu_boot_report *r = &sc->sc_boot_report;
	unsigned int i;

	aprint_normal_dev(self,
	    "native boot: once invoked %s, caller prepared %s, DMA %s\n",
	    sc->sc_boot_once_invoked ? "yes" : "no",
	    sc->sc_prepared != NULL ? "yes" : "no",
	    sc->sc_dma != NULL ? "yes" : "no");
	aprint_normal_dev(self, "boot report valid %s\n", valid ? "yes" : "no");
	if (!valid)
		return;
	aprint_normal_dev(self, "boot stage %u last stage %u, primary %d cleanup %d\n",
	    (unsigned int)r->stage, (unsigned int)r->last_stage,
	    r->error, r->cleanup_error);
	aprint_normal_dev(self,
	    "boot attempted %s moved %s exposed %s held %s, "
	    "prepared retained %s IRQ registered %s masked %s\n",
	    r->started ? "yes" : "no", r->moved ? "yes" : "no",
	    r->exposed ? "yes" : "no", r->held ? "yes" : "no",
	    r->prepared_retained ? "yes" : "no",
	    r->irq_registered ? "yes" : "no", r->irq_masked ? "yes" : "no");
	aprint_normal_dev(self,
	    "boot ID %#x cores %u slots %u SVN %#x, identity valid %s\n",
	    r->control.id, r->control.ncores, r->control.nlsid, r->control.svn,
	    r->control.identity_valid ? "yes" : "no");
	aprint_normal_dev(self, "SWITCHED_IN %s PONG %s, IRQ seen %#x unexpected %#x\n",
	    r->switched_in ? "yes" : "no", r->pong ? "yes" : "no",
	    r->irq_seen, r->irq_unexpected);
	aprint_normal_dev(self, "boot terminate reads %u visits %u messages %u\n",
	    r->terminate_reads, r->visits, r->messages);
	aprint_normal_dev(self,
	    "boot RPC header valid %s state %#x callid %#x size %#x, "
	    "header error %d stage %u primary %d\n",
	    r->rpc_header_valid ? "yes" : "no", r->rpc_state,
	    r->rpc_callid, r->rpc_size, r->rpc_header_error,
	    (unsigned int)r->last_stage, r->error);
	aprint_normal_dev(self,
	    "boot RPC alloc valid %s size %u max_size %u region %u "
	    "log2_alignment %u\n",
	    r->rpc_alloc_valid ? "yes" : "no", r->rpc_alloc_size,
	    r->rpc_alloc_max_size, (unsigned int)r->rpc_alloc_region,
	    (unsigned int)r->rpc_alloc_log2_alignment);
	aprint_normal_dev(self,
	    "boot RPC resize valid %s address %#x new_size %u\n",
	    r->rpc_resize_valid ? "yes" : "no", r->rpc_resize_address,
	    r->rpc_resize_new_size);
	aprint_normal_dev(self,
	    "boot RPC replies %u notifications %u allocation replied %s\n",
	    r->rpc_commits, r->rpc_notifications,
	    r->rpc_alloc_replied ? "yes" : "no");
	aprint_normal_dev(self, "boot RPC resize replied %s\n",
	    r->rpc_resize_replied ? "yes" : "no");
	aprint_normal_dev(self, "boot RPC second allocation replied %s\n",
	    r->rpc_second_alloc_replied ? "yes" : "no");
	if (sc->sc_mode >= 10) {
		aprint_normal_dev(self,
		    "frame action %u option %u complete %s, messages %u bytes %u visits %u\n",
		    r->frame_action, r->frame_option, r->frame_complete ? "yes" : "no",
		    r->frame_messages, r->frame_received_bytes, r->frame_visits);
		aprint_normal_dev(self,
		    "frame publications %u notifications %u, input flags %#x "
		    "output flags %#x returns %u host bytes %u\n",
		    r->frame_publications, r->frame_notifications, r->frame_input_flags,
		    r->frame_output_flags, r->frame_output_returns, r->frame_output_bytes);
		aprint_normal_dev(self,
		    "immutable host export hw.%s.frame_status and hw.%s.hevc_frame\n",
		    device_xname(self), device_xname(self));
	}
	if (sc->sc_mode >= CIXVPU_BOOT_FRAME_STOP_FLAGS) {
		aprint_normal_dev(self, "firmware STOP published %s, STOPPED observed %s\n",
		    r->stop_published ? "yes" : "no", r->stopped_observed ? "yes" : "no");
		if (r->exposed)
			aprint_normal_dev(self, "final raw IRQ %#x\n", r->final_irq);
	}
	if (r->frame_rpc_error != 0 || r->frame_receive_error != 0)
		aprint_normal_dev(self, "frame RPC errno %d, message errno %d "
		    "code %u length %u event %u\n", r->frame_rpc_error,
		    r->frame_receive_error, r->rejected_code, r->rejected_length,
		    r->rejected_event);
	if (sc->sc_mode >= CIXVPU_BOOT_FRAME_STOP_FLAGS && r->rejected_length != 0) {
		static const char digits[] = "0123456789abcdef";
		char hex[2 * sizeof(r->rejected_prefix) + 1];
		size_t n = r->rejected_length;

		if (n > sizeof(r->rejected_prefix))
			n = sizeof(r->rejected_prefix);

		for (size_t j = 0; j < n; j++) {
			hex[2 * j] = digits[r->rejected_prefix[j] >> 4];
			hex[2 * j + 1] = digits[r->rejected_prefix[j] & 15];
		}
		hex[2 * n] = 0;
		aprint_normal_dev(self, "rejected firmware payload prefix (%u bytes) %s\n",
		    (unsigned int)n, hex);
	}
	if (r->switch_out_seen)
		aprint_normal_dev(self, "tail SWITCHED_OUT core %u reason %#x subreason %#x, "
		    "resume checked %u written %u SWITCHED_IN %u\n", r->switch_core,
		    r->switch_reason, r->switch_subreason, (unsigned int)r->resume_checked,
		    (unsigned int)r->resume_written, (unsigned int)r->switch_in_seen);
	if (r->resume_attempted && !r->stopped_observed)
		aprint_normal_dev(self, "pending STOP wake: ALLOC %#x NPROT %#x SCHED %#x root matches %u "
		    "CORELSID %#x JOBQUEUE %#x\n", r->gate_alloc, r->gate_nprot,
		    r->gate_sched, (unsigned int)r->gate_root_matches, r->wake_corelsid, r->wake_jobqueue);
	if (sc->sc_mode >= CIXVPU_BOOT_FRAME_FLUSH_FLAGS)
		aprint_normal_dev(self, "firmware jobs dequeued %u last valid %u service job %u, "
		    "idle seen %u ack %u, flush input sent %u seen %u output sent %u seen %u\n", r->dequeued,
		    r->last_valid_job, (unsigned int)r->service_job, r->idle_seen, r->idle_replied,
		    (unsigned int)r->input_flush_sent, (unsigned int)r->input_flushed,
		    (unsigned int)r->output_flush_sent, (unsigned int)r->output_flushed);
	if (sc->sc_mode >= CIXVPU_BOOT_FRAME_FLUSH_FLAGS && r->stop_published)
		aprint_normal_dev(self, "message cursor STOP write %u error %d, "
		    "final read %u write %u error %d\n", r->stop_cursor_write,
		    r->stop_cursor_error, r->final_cursor_read, r->final_cursor_write,
		    r->final_cursor_error);
	if (r->stopped_observed)
		aprint_normal_dev(self, "after STOPPED: CORELSID %#x JOBQUEUE %#x\n",
		    r->stop_corelsid, r->stop_jobqueue);
	if (sc->sc_mode >= CIXVPU_BOOT_FRAME_TERMINATE_FLAGS) {
		aprint_normal_dev(self, "LSID0 TERMINATE requested %s cleared %s\n",
		    r->term_requested ? "yes" : "no", r->term_cleared ? "yes" : "no");
		if (r->term_cleared)
			aprint_normal_dev(self, "after TERMINATE: CORELSID %#x JOBQUEUE %#x IRQ %#x\n",
			    r->term_corelsid, r->term_jobqueue, r->term_irq);
	}
	if (sc->sc_mode >= CIXVPU_BOOT_FRAME_GATE_FLAGS &&
	    (r->last_stage == CIXVPU_BOOT_FRAME_GATE || r->last_stage == CIXVPU_BOOT_FRAME_GATED ||
	    r->last_stage == CIXVPU_BOOT_FRAME_UNMAP_LSID || r->last_stage == CIXVPU_BOOT_FRAME_LSID_FREE)) {
		aprint_normal_dev(self, "LSID0 scheduling gate requested %s, "
		    "ALLOC %#x NPROT %#x SCHED %#x root matches %u\n",
		    r->gate_requested ? "yes" : "no", r->gate_alloc,
		    r->gate_nprot, r->gate_sched, (unsigned int)r->gate_root_matches);
		aprint_normal_dev(self, "LSID0 gate sample: CORELSID %#x "
		    "JOBQUEUE %#x IRQ %#x\n", r->gate_corelsid,
		    r->gate_jobqueue, r->gate_irq);
	}
	if (r->last_stage == CIXVPU_BOOT_FRAME_UNMAP_LSID ||
	    r->last_stage == CIXVPU_BOOT_FRAME_LSID_FREE) {
		aprint_normal_dev(self, "LSID0 deallocation written %s; DMA %s\n",
		    r->lsid_free_written ? "yes" : "no", r->released_owner_pages ? "released" : "retained");
		if (r->lsid_free_written)
			aprint_normal_dev(self, "after LSID0 deallocation: ALLOC %#x "
			    "SCHED %#x TERMINATE %#x CORELSID %#x JOBQUEUE %#x IRQ %#x\n",
			    r->free_alloc, r->free_sched, r->free_term, r->free_cores,
			    r->free_jobs, r->free_irq);
	}
	for (i = 0; i < __arraycount(r->core_status); i++) {
		aprint_normal_dev(self,
		    "boot core %u attempted %s released %s status %s cleanup %s\n",
		    i, (r->core_attempted & (1U << i)) != 0 ? "yes" : "no",
		    (r->core_released & (1U << i)) != 0 ? "yes" : "no",
		    AcpiFormatException(r->core_status[i]),
		    AcpiFormatException(r->core_cleanup[i]));
	}
}

static void
cixvpu_acpi_print_start(device_t self, const char *name, const struct cixvpu_boot_report *report)
{
	for (unsigned int j = 0; j < 2; j++) {
		const struct cixvpu_start_sample *v = &report->restart_samples[j];
		if ((report->restart_samples_valid & (1U << j)) == 0)
			continue;
		aprint_normal_dev(self, "%s startup %s TERMINATE: ENABLE %#x "
		    "ALLOC %#x NPROT %#x SCHED %#x TERM %#x CORELSID %#x JOBQUEUE %#x IRQ %#x "
		    "root zero %u prior %u cold %u\n", name, j == 0 ? "before" : "after",
		    v->enable, v->alloc, v->nprot, v->sched, v->term, v->cores, v->jobs,
		    v->irq, (unsigned int)v->root_zero, (unsigned int)v->root_prior,
		    (unsigned int)v->root_initial);
	}
}

static const uint8_t cixvpu_hevc_digest[SHA256_DIGEST_LENGTH] = {
	0x2f, 0x74, 0x53, 0x94, 0xcc, 0x87, 0x00, 0x23,
	0x34, 0x48, 0xd7, 0x4c, 0xf4, 0xfb, 0x14, 0xd1,
	0x8e, 0xba, 0x54, 0x7d, 0x22, 0x59, 0xde, 0x5e,
	0x0b, 0xbf, 0x82, 0x5a, 0x1e, 0xfe, 0xf5, 0x6d
};

static int
cixvpu_acpi_firmware(void **out, size_t *size, int *close_error)
{
	firmware_handle_t handle;
	SHA256_CTX hash;
	uint8_t digest[SHA256_DIGEST_LENGTH];
	off_t extent;
	int error;

	error = firmware_open("cixvpu", "hevcenc.fwb", &handle);
	if (error != 0)
		return error;
	extent = firmware_get_size(handle);
	if (extent != 420736) {
		error = EINVAL;
	} else {
		*size = (size_t)extent;
		*out = firmware_malloc(*size);
		error = *out == NULL ? ENOMEM : firmware_read(handle, 0, *out, *size);
	}
	*close_error = firmware_close(handle);
	if (error != 0 || *close_error != 0)
		return error;
	(void)SHA256_Init(&hash);
	(void)SHA256_Update(&hash, *out, *size);
	(void)SHA256_Final(digest, &hash);
	return memcmp(digest, cixvpu_hevc_digest, sizeof(digest)) == 0 ? 0 : EINVAL;
}

#if defined(NVIDEO) && NVIDEO > 0
static void
cixvpu_acpi_media_start(device_t dev)
{
	struct cixvpu_acpi_softc *sc = device_private(dev);
	int close_error = 0;
	int error = cixvpu_acpi_firmware(&sc->sc_media_fw, &sc->sc_media_bytes, &close_error);
	if (error == 0)
		error = close_error;
	if (error == 0)
		error = cixvpu_media_attach(dev, &sc->sc_aa, &sc->sc_resources,
		    sc->sc_media_fw, sc->sc_media_bytes, cixvpu_hevc_digest, &sc->sc_media);
	if (error != 0) {
		if (sc->sc_media == NULL && sc->sc_media_fw != NULL) {
			firmware_free(sc->sc_media_fw, sc->sc_media_bytes);
			sc->sc_media_fw = NULL;
		}
		aprint_error_dev(dev, "M2M endpoint unavailable: %d\n", error);
	}
}

static int
cixvpu_acpi_media_remove(device_t dev, int flags)
{
	struct cixvpu_acpi_softc *sc = device_private(dev);
	if (sc->sc_mode != CIXVPU_ENGINE_FLAGS)
		return EOPNOTSUPP;
	if (sc->sc_media != NULL) {
		int error = cixvpu_media_detach(&sc->sc_media, flags);
		if (error)
			return error;
	}
	if (sc->sc_media_fw != NULL) {
		firmware_free(sc->sc_media_fw, sc->sc_media_bytes);
		sc->sc_media_fw = NULL;
	}
	return 0;
}
#define CIXVPU_ACPI_DETACH cixvpu_acpi_media_remove
#else
#define CIXVPU_ACPI_DETACH NULL
#endif

static int
cixvpu_acpi_reopen_frame(struct cixvpu_acpi_softc *sc, const struct cixvpu_fw_plan *plan)
{
	struct cixvpu_boot_report r;
	struct cixvpu_frame_source source;
	void *image = NULL;
	uint8_t *data = NULL;
	size_t size = 0;
	int error, close_error = 0;

	error = cixvpu_acpi_firmware(&image, &size, &close_error);
	if (error == 0)
		error = close_error;
	if (error != 0)
		goto out;
	data = kmem_alloc(24576, KM_NOSLEEP);
	if (data == NULL) {
		error = ENOMEM;
		goto out;
	}
	for (unsigned int y = 0; y < 128; y++)
		for (unsigned int x = 0; x < 128; x++)
			data[128*y+x] = (uint8_t)(16 + 28 * ((x/16 + y/16) % 8));
	for (unsigned int i = 16384; i < 24576; i += 2) {
		data[i] = 110;
		data[i+1] = 140;
	}
	source = (struct cixvpu_frame_source){data, data + 16384, 16384, 8192};
	error = cixvpu_dma_alloc(sc->sc_aa.aa_dmat, sc->sc_aa.aa_dmat64, plan, &sc->sc_reopen_dma);
	if (error == 0)
		error = cixvpu_prepare_frame_slots_cpu(&sc->sc_reopen_dma, plan, image, size,
		    cixvpu_hevc_digest, &source, &sc->sc_reopen_prepared);
out:
	if (data != NULL)
		kmem_free(data, 24576);
	if (image != NULL)
		firmware_free(image, size);
	if (error == 0)
		error = cixvpu_acpi_boot_reopen(sc->sc_boot, &sc->sc_reopen_prepared, &sc->sc_reopen_boot);
	if (sc->sc_reopen_prepared != NULL) {
		int cleanup = cixvpu_prepared_free(&sc->sc_reopen_prepared);
		if (cleanup != 0) {
			aprint_error_dev(sc->sc_dev, "reopen prepared cleanup %d\n", cleanup);
			if (error == 0)
				error = cleanup;
		}
	}
	if (sc->sc_reopen_dma != NULL) {
		int cleanup = cixvpu_dma_free(&sc->sc_reopen_dma);
		if (cleanup != 0) {
			aprint_error_dev(sc->sc_dev, "reopen DMA cleanup %d\n", cleanup);
			if (error == 0)
				error = cleanup;
		}
	}
	if (sc->sc_reopen_boot != NULL) {
		int report_error = cixvpu_acpi_boot_report(sc->sc_reopen_boot, &r);
		if (report_error != 0) {
			aprint_error_dev(sc->sc_dev, "new session report %d\n", report_error);
			return error != 0 ? error : report_error;
		}
		cixvpu_acpi_print_start(sc->sc_dev, "third", &r);
		aprint_normal_dev(sc->sc_dev, "new session after release: stage %u error %d "
		    "complete %u HEVC bytes %u STOPPED %u flush %u/%u TERMINATE %u LSID free %u "
		    "controls released %u DMA pages %u final errno %d\n",
		    (unsigned int)r.last_stage, r.error, (unsigned int)r.frame_complete, r.frame_output_bytes,
		    (unsigned int)r.stopped_observed, (unsigned int)r.input_flushed, (unsigned int)r.output_flushed,
		    (unsigned int)r.term_cleared, (unsigned int)r.lsid_free_written,
		    (unsigned int)r.resources_released, r.released_owner_pages, error);
	}
	return error;
}

static void
cixvpu_acpi_allocation(device_t self)
{
	struct cixvpu_acpi_softc *sc = device_private(self);
	struct cixvpu_fw_plan plan;
	struct cixvpu_dma_page page;
	static const struct cixvpu_fw_slot_request slots = {
		.width = 2, .height = 4, .stride_y = 4097, .stride_uv = 2051,
		.bitstream_bytes = 4097
	};
	/* Synthetic CPU fixture, not a selected encoder geometry or capacity. */
	enum {
		Y_BYTES = 16388, UV_BYTES = 4102,
		PIXEL_BYTES = Y_BYTES + UV_BYTES
	};
	static const struct cixvpu_fw_slot_request frame_slots = {
		.width = 128, .height = 128, .stride_y = 128, .stride_uv = 128,
		.bitstream_bytes = 65536
	};
	const bool frame = sc->sc_mode >= 10;
	const size_t y_bytes = frame ? 16384 : Y_BYTES;
	const size_t uv_bytes = frame ? 8192 : UV_BYTES;
	const size_t pixel_bytes = y_bytes + uv_bytes;
	struct cixvpu_frame_source pixels = { 0 };

	uint8_t *pixel_data = NULL;
	unsigned int roles[CIXVPU_FW_PLAN_FRAME_RPC_DATA + 1] = { 0 };
	unsigned int i, j, pages = 0, checked = 0;
	size_t size = 0;
	void *image = NULL;
	int error, close_error = 0, cleanup_error = 0;
	int prepare_error = 0, prepared_cleanup_error = 0;
	int boot_report_error = 0, sync_error = 0;
	bool sync_attempted = false;
	bool boot_report_valid = false;
	bool prepare_attempted = false;

	if (sc->sc_probe_ran)
		return;
	sc->sc_probe_ran = true;
	/* Load and audit one fixed image before the selected owner transition. */
	error = cixvpu_acpi_firmware(&image, &size, &close_error);
	if (error != 0 || close_error != 0)
		goto out;
	if (frame)
		error = cixvpu_fw_plan_build_frame_probe(image, size, 1,
		    &frame_slots, &plan);
	else if (sc->sc_mode == 9)
		error = cixvpu_fw_plan_build_frame_slots(image, size, 1, &slots, &plan);
	else if (sc->sc_mode == 8)
		error = cixvpu_fw_plan_build_boot_rpc(image, size, 1, &plan);
	else
		error = cixvpu_fw_plan_build(image, size, 1, &plan);
	if (error != 0)
		goto out;
	if (sc->sc_mode == 4) {
		firmware_free(image, size);
		image = NULL;
	}
	if (sc->sc_mode == 9 || frame) {
		pixel_data = kmem_alloc(pixel_bytes, KM_NOSLEEP);
		if (pixel_data == NULL) {
			error = ENOMEM;
			goto out;
		}
		pixels = (struct cixvpu_frame_source){
			.y = pixel_data, .uv = pixel_data + y_bytes,
			.y_bytes = y_bytes, .uv_bytes = uv_bytes
		};
		if (frame) {
			/* Fixed host-verifiable NV12 fixture, not camera input. */
			for (i = 0; i < 128; i++)
				for (j = 0; j < 128; j++)
					pixel_data[128 * i + j] = (uint8_t)
					    (16 + 28 * ((j / 16 + 2 * (i / 16)) % 8));
			for (i = 0; i < uv_bytes; i++)
				pixel_data[y_bytes + i] = i % 2 ? 160 : 90;
		} else {
			for (i = 0; i < Y_BYTES; i++)
				pixel_data[i] = (uint8_t)(i * 17U + 3U);
			for (i = 0; i < UV_BYTES; i++)
				pixel_data[Y_BYTES + i] = (uint8_t)(i * 29U + 0x91U);
		}
	}
	pages = plan.backing_pages;
	error = cixvpu_dma_alloc(sc->sc_aa.aa_dmat, sc->sc_aa.aa_dmat64,
	    &plan, &sc->sc_dma);
	if (error != 0)
		goto out;
	for (i = 0; i < pages; i++) {
		error = cixvpu_dma_page(sc->sc_dma, i, &page);
		if (error != 0)
			break;
		if (page.kva == NULL || page.plan_page.backing_index != i ||
		    (unsigned int)page.plan_page.role >= __arraycount(roles)) {
			error = EIO;
			break;
		}
		for (j = 0; j < CIXVPU_FW_PAGE_SIZE; j++) {
			if (((const uint8_t *)page.kva)[j] != 0) {
				error = EIO;
				break;
			}
		}
		if (error != 0)
			break;
		roles[page.plan_page.role]++;
		checked++;
	}
	if ((sc->sc_mode == 5 || sc->sc_mode == 7 || sc->sc_mode == 8 ||
	    sc->sc_mode == 9 || frame) &&
	    error == 0) {
		/* No page view survives this CPU ownership MOVE. */
		prepare_attempted = true;
		if (sc->sc_mode == 9 || frame)
			prepare_error = cixvpu_prepare_frame_slots_cpu(&sc->sc_dma,
			    &plan, image, size, cixvpu_hevc_digest, &pixels,
			    &sc->sc_prepared);
		else if (sc->sc_mode == 7 || sc->sc_mode == 8)
			prepare_error = cixvpu_prepare_boot_cpu(&sc->sc_dma,
			    &plan, image, size, cixvpu_hevc_digest, &sc->sc_prepared);
		else
			prepare_error = cixvpu_prepare_cpu(&sc->sc_dma, &plan,
			    image, size, cixvpu_hevc_digest, &sc->sc_prepared);
		error = prepare_error;
	}
	if (sc->sc_mode >= CIXVPU_BOOT_FRAME_PAIR_FLAGS && error == 0) {
		/* A's pixels are already sealed. B copies a distinct NV12 image. */
		for (i = 0; i < y_bytes; i++)
			pixel_data[i] = (uint8_t)(240 - pixel_data[i]);
		for (i = 0; i < uv_bytes; i++)
			pixel_data[y_bytes + i] = i % 2 ? 96 : 166;
		error = cixvpu_dma_alloc(sc->sc_aa.aa_dmat, sc->sc_aa.aa_dmat64,
		    &plan, &sc->sc_next_dma);
		if (error == 0)
			error = cixvpu_prepare_frame_slots_cpu(&sc->sc_next_dma, &plan,
			    image, size, cixvpu_hevc_digest, &pixels, &sc->sc_next_prepared);
	}
	if ((sc->sc_mode == 7 || sc->sc_mode == 8 || frame) && error == 0) {
		firmware_free(image, size);
		image = NULL;
		/* Staging never survives the boot-owned initial DMA sync. */
		if (pixel_data != NULL) {
			kmem_free(pixel_data, pixel_bytes);
			pixel_data = NULL;
		}
		if (frame)
			error = cixvpu_acpi_boot_create_frame(self, &sc->sc_aa,
			    &sc->sc_resources, &sc->sc_boot);
		else if (sc->sc_mode == 8)
			error = cixvpu_acpi_boot_create_rpc(self, &sc->sc_aa,
			    &sc->sc_resources, &sc->sc_boot);
		else
			error = cixvpu_acpi_boot_create(self, &sc->sc_aa,
			    &sc->sc_resources, &sc->sc_boot);
		if (error != 0)
			goto out;
		/* Boot owns sync. Preserve every ownership state it returns. */
		sc->sc_boot_once_invoked = true;
		error = cixvpu_acpi_boot_once(sc->sc_boot, &sc->sc_prepared);
		boot_report_error = cixvpu_acpi_boot_report(sc->sc_boot,
		    &sc->sc_boot_report);
		boot_report_valid = boot_report_error == 0;
		if (sc->sc_mode >= CIXVPU_BOOT_FRAME_PAIR_FLAGS && error == 0)
			error = boot_report_error;
		if (sc->sc_mode >= CIXVPU_BOOT_FRAME_PAIR_FLAGS && error == 0) {
			struct cixvpu_boot_report next = { 0 };
			int next_error;

			error = cixvpu_acpi_boot_next(sc->sc_boot, &sc->sc_next_prepared,
			    &sc->sc_next_boot);
			next_error = sc->sc_next_boot == NULL ? ENOENT :
			    cixvpu_acpi_boot_report(sc->sc_next_boot, &next);
			if (error == 0)
				error = next_error;
			if (next_error == 0) {
				aprint_normal_dev(self, "second polled owner: distinct MMU root %u, "
				    "stage %u error %d complete %u HEVC bytes %u "
				    "STOPPED %u flush %u/%u TERMINATE %u LSID free %u; "
				    "prior address space retained during encode\n",
				    (unsigned int)next.distinct_root, (unsigned int)next.last_stage,
				    next.error, (unsigned int)next.frame_complete, next.frame_output_bytes,
				    (unsigned int)next.stopped_observed, (unsigned int)next.input_flushed,
				    (unsigned int)next.output_flushed, (unsigned int)next.term_cleared,
				    (unsigned int)(next.last_stage == CIXVPU_BOOT_FRAME_LSID_FREE));
				cixvpu_acpi_print_start(self, "second", &next);
				if (next.exposed)
					aprint_normal_dev(self, "second final raw IRQ %#x\n", next.final_irq);
			}
			if (sc->sc_mode >= CIXVPU_BOOT_FRAME_RECLAIM_FLAGS) {
				struct cixvpu_boot_report prior;
				boot_report_error = cixvpu_acpi_boot_report(sc->sc_boot, &prior);
				if (error == 0)
					error = boot_report_error;
				if (boot_report_error == 0) {
					sc->sc_boot_report = prior;
					aprint_normal_dev(self, "normal teardown error %d canary armed %u "
					    "verified %u controls released %u verified after power-off %u DMA pages A %u B %u\n",
					    error, (unsigned int)prior.canary_armed,
					    (unsigned int)prior.canary_verified, (unsigned int)prior.resources_released,
					    (unsigned int)(prior.released_owner_pages != 0), prior.released_owner_pages,
					    next.released_owner_pages);
				}
			}
		}
	}
	if (error == 0 && sc->sc_mode == CIXVPU_BOOT_FRAME_REOPEN_FLAGS)
		error = cixvpu_acpi_reopen_frame(sc, &plan);
out:
	if (image != NULL) {
		firmware_free(image, size);
		image = NULL;
	}
	if (pixel_data != NULL) {
		kmem_free(pixel_data, pixel_bytes);
		pixel_data = NULL;
	}
	/* An attempted B keeps every owner it moved. Only unexposed handles remain here. */
	if (sc->sc_next_prepared != NULL) {
		int cleanup = cixvpu_prepared_free(&sc->sc_next_prepared);
		if (cleanup != 0)
			aprint_error_dev(self, "second sealed owner cleanup %d\n", cleanup);
	}
	if (sc->sc_next_dma != NULL) {
		int cleanup = cixvpu_dma_free(&sc->sc_next_dma);
		if (cleanup != 0)
			aprint_error_dev(self, "second CPU DMA cleanup %d\n", cleanup);
	}
	/* Cache/bounce maintenance only; no address is given to the device. */
	if (sc->sc_mode == 9 && error == 0 && close_error == 0) {
		sync_attempted = true;
		sync_error = cixvpu_prepared_sync_initial(sc->sc_prepared);
		error = sync_error;
	}
	if (!sc->sc_boot_once_invoked) {
		if (sc->sc_prepared != NULL)
			prepared_cleanup_error = cixvpu_prepared_free(&sc->sc_prepared);
		if (sc->sc_dma != NULL)
			cleanup_error = cixvpu_dma_free(&sc->sc_dma);
	}
	if (sc->sc_mode == 7 || sc->sc_mode == 8 || frame) {
		cixvpu_acpi_boot_print(self, sc, boot_report_valid);
	} else if (sc->sc_mode == 9) {
		aprint_normal_dev(self,
		    "CPU slot fixture: pages %u checked %u mappings %u tables %u\n",
		    pages, checked, pages != 0 ? plan.mappings : 0,
		    roles[CIXVPU_FW_PLAN_ROOT] + roles[CIXVPU_FW_PLAN_LEAF]);
		aprint_normal_dev(self,
		    "prepare attempted %s, error %d; sync attempted %s, error %d\n",
		    prepare_attempted ? "yes" : "no", prepare_error,
		    sync_attempted ? "yes" : "no", sync_error);
		aprint_normal_dev(self, "retained DMA %s prepared %s, no exposure\n",
		    sc->sc_dma != NULL ? "yes" : "no",
		    sc->sc_prepared != NULL ? "yes" : "no");
	} else if (sc->sc_mode == 5) {
		aprint_normal_dev(self,
		    "one-core CPU prepare fixture: pages %u checked %u, "
		    "retained DMA %s prepared %s\n",
		    pages, checked, sc->sc_dma != NULL ? "yes" : "no",
		    sc->sc_prepared != NULL ? "yes" : "no");
		aprint_normal_dev(self, "prepare attempted %s, error %d\n",
		    prepare_attempted ? "yes" : "no", prepare_error);
	} else {
		aprint_normal_dev(self,
		    "one-core allocation fixture: pages %u checked %u, owner retained %s\n",
		    pages, checked, sc->sc_dma != NULL ? "yes" : "no");
	}
	for (i = 0; i < __arraycount(roles); i++) {
		if (roles[i] != 0)
			aprint_normal_dev(self, "allocation role %u pages %u\n",
			    i, roles[i]);
	}
	if (sc->sc_mode == 7 || sc->sc_mode == 8 || frame) {
		aprint_normal_dev(self,
		    "native boot result %d, primary %d close %d report %d "
		    "prepared cleanup %d DMA cleanup %d\n",
		    error != 0 ? error : close_error != 0 ? close_error :
		    boot_report_error != 0 ? boot_report_error :
		    prepared_cleanup_error != 0 ? prepared_cleanup_error : cleanup_error,
		    error, close_error, boot_report_error,
		    prepared_cleanup_error, cleanup_error);
	} else if (sc->sc_mode == 5 || sc->sc_mode == 9) {
		aprint_normal_dev(self,
		    "%s result %d, primary %d close %d "
		    "prepared cleanup %d DMA cleanup %d\n",
		    sc->sc_mode == 9 ? "slot" : "prepare",
		    error != 0 ? error : close_error != 0 ? close_error :
		    prepared_cleanup_error != 0 ? prepared_cleanup_error : cleanup_error,
		    error, close_error, prepared_cleanup_error, cleanup_error);
	} else {
		aprint_normal_dev(self,
		    "allocation result %d, primary %d close %d cleanup %d\n",
		    error != 0 ? error : close_error != 0 ? close_error : cleanup_error,
		    error, close_error, cleanup_error);
	}
}

static void
cixvpu_acpi_deferred(device_t self)
{
	struct cixvpu_acpi_softc *sc = device_private(self);
	const struct cixvpu_acpi_report *r = &sc->sc_control.report;
	int error;

	if (sc->sc_probe_ran)
		return;
	sc->sc_probe_ran = true;
	if (sc->sc_mode == 6)
		error = cixvpu_acpi_control_probe_native_profile(&sc->sc_control,
		    self, &sc->sc_aa, &sc->sc_resources);
	else if (sc->sc_mode == 3)
		error = cixvpu_acpi_control_probe_native(&sc->sc_control, self,
		    &sc->sc_aa, &sc->sc_resources);
	else
		error = cixvpu_acpi_control_probe(&sc->sc_control, self, &sc->sc_aa,
		    &sc->sc_resources, sc->sc_mode == 2);
	aprint_normal_dev(self,
	    "%s: rate query attempted %s, rate valid %s\n",
	    sc->sc_mode == 1 ? "resource query" :
	    sc->sc_mode == 3 ? "native identity probe" :
	    sc->sc_mode == 6 ? "native hardware profile" : "identity probe",
	    r->rate_query_attempted ? "yes" : "no",
	    r->rate_valid ? "yes" : "no");
	if (r->rate_valid)
		aprint_normal_dev(self, "clock rate %" PRIu64 "\n", r->rate);
	aprint_normal_dev(self,
	    "ID %#x cores %u slots %u SVN %#x, identity valid %s, released %s\n",
	    r->id, r->ncores, r->nlsid, r->svn,
	    r->identity_valid ? "yes" : "no", r->released ? "yes" : "no");
	aprint_normal_dev(self,
	    "probe result %d, primary %d cleanup %d, ACPI %s cleanup ACPI %s\n",
	    error, r->error, r->cleanup_error,
	    AcpiFormatException(r->acpi_status),
	    AcpiFormatException(r->cleanup_acpi_status));
	if (sc->sc_mode == 6) {
		const struct cixvpu_hw_profile *p = &sc->sc_control.profile;

		aprint_normal_dev(self, "profile valid %s\n", p->valid ? "yes" : "no");
		if (p->valid) {
			aprint_normal_dev(self, "STRAP_PIN2 %#x STRAP_PIN0 %#x PGCTRL %#x\n",
			    p->strap_pin2, p->strap_pin0, p->pgctrl);
			aprint_normal_dev(self, "repair raw PASS %#x ENBL %#x BUSY %#x\n",
			    p->repair_pass, p->repair_enable, p->repair_busy);
			aprint_normal_dev(self, "CLKFORCE %#x harvesting %#x usable core mask %#x\n",
			    p->clkforce, p->harvesting_mask, p->usable_core_mask);
		}
	}
}

static const struct device_compatible_entry cixvpu_acpi_compat[] = {
	{ .compat = "CIXH3010" },
	DEVICE_COMPAT_EOL
};

static int
cixvpu_acpi_match(device_t parent, cfdata_t cf, void *aux)
{

	(void)parent;
	(void)cf;
	return acpi_compatible_match(aux, cixvpu_acpi_compat);
}

static ACPI_STATUS
cixvpu_acpi_resource_check(ACPI_RESOURCE *resource, void *context)
{

	if (!cixvpu_acpi_resource_type_allowed(resource->Type)) {
		device_t self = context;

		aprint_error_dev(self, "unsupported _CRS descriptor type %u\n",
		    resource->Type);
		return AE_BAD_DATA;
	}
	return AE_OK;
}

static void
cixvpu_acpi_attach(device_t parent, device_t self, void *aux)
{
	static const char * const reasons[] = {
		"valid",
		"expected two fixed memory resources and one interrupt",
		"invalid memory geometry or address overflow",
		"overlapping memory resources",
		"expected a level-sensitive standard GIC SPI",
		"_CCA is absent or is not zero or one"
	};
	struct cixvpu_acpi_softc *sc = device_private(self);
	const struct acpi_attach_args *aa = aux;
	const ACPI_HANDLE handle = aa->aa_node->ad_handle;
	struct acpi_resources resources;
	struct cixvpu_resources description = { 0 };
	const struct acpi_mem *mem;
	const struct acpi_irq *irq;
	ACPI_INTEGER cca;
	ACPI_STATUS rv;
	enum cixvpu_resource_status status;
	unsigned int i;
	bool defer_probe = false, described = false;

	(void)parent;
	sc->sc_dev = self;
	sc->sc_mode = device_cfdata(self)->cf_flags;
	unsigned int max_mode = CIXVPU_BOOT_FRAME_REOPEN_FLAGS;
#if defined(NVIDEO) && NVIDEO > 0
	max_mode = CIXVPU_ENGINE_FLAGS;
	if (sc->sc_mode == CIXVPU_ENGINE_FLAGS) {
		aprint_naive(": CIX P1 video codec\n");
		aprint_normal(": CIX P1 HEVC encoder\n");
	} else
#endif
	{
		aprint_naive(": CIX P1 video codec (disabled)\n");
		aprint_normal(": CIX P1 video codec (diagnostic attachment)\n");
	}
	if (sc->sc_mode > max_mode) {
		aprint_error_dev(self, "unsupported flags %#x; use 0 through %u\n",
		    sc->sc_mode, max_mode);
		return;
	}

	/* The common parser ignores some descriptor types. Reject those first. */
	rv = AcpiWalkResources(handle, "_CRS", cixvpu_acpi_resource_check, self);
	if (ACPI_FAILURE(rv)) {
		aprint_error_dev(self, "_CRS descriptor validation failed: %s\n",
		    AcpiFormatException(rv));
		goto disabled;
	}
	/* Parse firmware descriptions only. Do not map or activate the block. */
	rv = acpi_resource_parse(self, handle, "_CRS", &resources,
	    &acpi_resource_parse_ops_quiet);
	if (ACPI_FAILURE(rv))
		goto done;
	description.nmem = resources.ar_nmem;
	description.nirq = resources.ar_nirq;
	description.other = resources.ar_nio != 0 ||
	    resources.ar_niorange != 0 || resources.ar_nmemrange != 0 ||
	    resources.ar_ndrq != 0;
	for (i = 0; i < __arraycount(description.mem); i++) {
		mem = acpi_res_mem(&resources, i);
		if (mem == NULL)
			break;
		description.mem[i].base = mem->ar_base;
		description.mem[i].translated = mem->ar_xbase;
		description.mem[i].length = mem->ar_length;
	}
	irq = acpi_res_irq(&resources, 0);
	if (irq != NULL) {
		description.irq = irq->ar_irq;
		description.irq_trigger = irq->ar_type;
	}
	rv = acpi_eval_integer(handle, "_CCA", &cca);
	if (ACPI_SUCCESS(rv)) {
		description.cca_present = 1;
		description.cca = cca;
	} else {
		aprint_error_dev(self, "_CCA unavailable: %s\n",
		    AcpiFormatException(rv));
	}
	status = cixvpu_resources_validate(&description);
	if (status != CIXVPU_RESOURCE_OK) {
		aprint_error_dev(self,
		    "resource description rejected: %s\n", reasons[status]);
		goto done;
	}
	for (i = 0; i < __arraycount(description.mem); i++) {
		aprint_normal_dev(self,
		    "MEM%u bus %#" PRIx64 " CPU %#" PRIx64 " size %#" PRIx64
		    " (not mapped)\n", i, description.mem[i].base,
		    description.mem[i].translated, description.mem[i].length);
	}
	aprint_normal_dev(self, "IRQ %u level, _CCA %" PRIu64
	    " (not activated)\n", description.irq, description.cca);
	described = true;
	if (sc->sc_mode != 0) {
		/* The node is ACPI-owned. Keep no pointer to attach-stack arguments. */
		sc->sc_aa = *aa;
		sc->sc_resources = description;
		defer_probe = true;
	}
done:
	/* The parser initializes its lists before any failure; free them too. */
	acpi_resource_cleanup(&resources);
	if (defer_probe) {
#if defined(NVIDEO) && NVIDEO > 0
		if (sc->sc_mode == CIXVPU_ENGINE_FLAGS) {
			config_mountroot(self, cixvpu_acpi_media_start);
			return;
		}
#endif
		if (sc->sc_mode == 4 || sc->sc_mode == 5 ||
		    sc->sc_mode == 7 || sc->sc_mode == 8 ||
		    sc->sc_mode == 9 || sc->sc_mode >= 10) {
			config_mountroot(self, cixvpu_acpi_allocation);
			return;
		}
		/* Providers attach among the other ACPI children before this callback. */
		config_defer(self, cixvpu_acpi_deferred);
		return;
	}
disabled:
	/* Mode 0 stops here by design; only a rejected description is an error. */
	if (described)
		aprint_normal_dev(self, "codec disabled: resource activation, "
		    "DMA and firmware are not enabled\n");
	else
		aprint_error_dev(self, "codec disabled: resource activation, "
		    "DMA and firmware are not enabled\n");
}

CFATTACH_DECL_NEW(cixvpu_acpi, sizeof(struct cixvpu_acpi_softc),
    cixvpu_acpi_match, cixvpu_acpi_attach, CIXVPU_ACPI_DETACH, NULL);
