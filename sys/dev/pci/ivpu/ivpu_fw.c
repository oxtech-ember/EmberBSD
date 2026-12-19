/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * The firmware file, the firmware memory and the boot parameters.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/kmem.h>
#include <sys/systm.h>
#include <sys/time.h>

#include <dev/firmload.h>

#include "ivpuvar.h"
#include "ivpureg.h"

#define IVPU_FW_DIR		"intel/vpu"
#define IVPU_FW_NAME		"vpu_37xx_v1.bin"
#define IVPU_FW_FILE_MAX	(16 * 1024 * 1024)

#define IVPU_LOG_CRIT_SIZE	(512 * 1024)
#define IVPU_LOG_VERB_SIZE	(1024 * 1024)
#define IVPU_LOG_LEVEL_ERROR	4

#define IVPU_SHARED_ALIGN	(128 * 1024)
#define IVPU_FOCUS_TIMER_MS	1000

/* Read and check the firmware file.  Memory only, no device access. */
int
ivpu_fw_open(struct ivpu_softc *sc)
{
	firmware_handle_t fh;
	const char *reason;
	void *buf;
	off_t size;
	int error;

	if (sc->sc_fwfile != NULL)
		return 0;

	error = firmware_open(IVPU_FW_DIR, IVPU_FW_NAME, &fh);
	if (error) {
		IVPU_ERR(sc, "firmware %s/%s not available: %d", IVPU_FW_DIR,
		    IVPU_FW_NAME, error);
		return error;
	}
	size = firmware_get_size(fh);
	if (size <= 0 || size > IVPU_FW_FILE_MAX) {
		firmware_close(fh);
		return EINVAL;
	}
	buf = kmem_alloc(size, KM_SLEEP);
	error = firmware_read(fh, 0, buf, size);
	firmware_close(fh);
	if (error)
		goto fail;

	reason = ivpu_fwimage_parse(buf, size, &sc->sc_fw);
	if (reason != NULL) {
		IVPU_ERR(sc, "bad firmware: %s", reason);
		error = EINVAL;
		goto fail;
	}
	/* The global context holds the runtime area and the shared area. */
	if (sc->sc_fw.runtime_addr + sc->sc_fw.runtime_size +
	    IVPU_SHARED_ALIGN + IVPU_VA_SHARED_SIZE > 0xc0000000UL) {
		IVPU_ERR(sc, "firmware runtime area too high");
		error = EINVAL;
		goto fail;
	}
	sc->sc_fwfile = buf;
	sc->sc_fwfile_size = size;
	aprint_normal_dev(sc->sc_dev,
	    "firmware %.64s, boot API %u.%u, job API %u.%u\n",
	    sc->sc_fw.version, sc->sc_fw.boot_api >> 16,
	    sc->sc_fw.boot_api & 0xffff, sc->sc_fw.jsm_api >> 16,
	    sc->sc_fw.jsm_api & 0xffff);
	return 0;

fail:
	kmem_free(buf, size);
	return error;
}

/* Allocate the firmware memory in the global context. */
int
ivpu_fw_init(struct ivpu_softc *sc)
{
	const struct ivpu_fwimage *fw = &sc->sc_fw;
	int error;

	KASSERT(sc->sc_fwfile != NULL);

	sc->sc_va_shared_start = roundup2(fw->runtime_addr + fw->runtime_size,
	    IVPU_SHARED_ALIGN);
	sc->sc_va_global = vmem_create("ivpuglobal", sc->sc_va_shared_start,
	    IVPU_VA_SHARED_SIZE, PAGE_SIZE, NULL, NULL, NULL, 0, VM_SLEEP,
	    IPL_NONE);

	error = ivpu_dmamem_alloc(sc, fw->runtime_size, &sc->sc_fw_runtime);
	if (error)
		goto fail;
	error = ivpu_mmu_map_mem(sc, sc->sc_mmu.global_pgd, fw->runtime_addr,
	    &sc->sc_fw_runtime);
	if (error) {
		ivpu_dmamem_free(sc, &sc->sc_fw_runtime);
		goto fail;
	}
	error = ivpu_gbuf_alloc(sc, IVPU_LOG_CRIT_SIZE, &sc->sc_log_crit);
	if (error)
		goto fail;
	error = ivpu_gbuf_alloc(sc, IVPU_LOG_VERB_SIZE, &sc->sc_log_verb);
	if (error)
		goto fail;

	/* The SHAVE kernels of the firmware live in their own window. */
	if (fw->shave_nn_size != 0) {
		error = ivpu_dmamem_alloc(sc, fw->shave_nn_size,
		    &sc->sc_fw_shave);
		if (error)
			goto fail;
		error = ivpu_mmu_map_mem(sc, sc->sc_mmu.global_pgd,
		    IVPU_VA_SHAVE_START, &sc->sc_fw_shave);
		if (error) {
			ivpu_dmamem_free(sc, &sc->sc_fw_shave);
			goto fail;
		}
		sc->sc_shave_vaddr = IVPU_VA_SHAVE_START;
	}
	error = ivpu_mmu_flush(sc, IVPU_SSID_GLOBAL);
	if (error)
		goto fail;
	return 0;

fail:
	IVPU_ERR(sc, "firmware memory: %d", error);
	ivpu_fw_fini(sc);
	return error;
}

void
ivpu_fw_fini(struct ivpu_softc *sc)
{

	if (sc->sc_va_global == NULL)
		return;
	if (sc->sc_fw_shave.size != 0) {
		ivpu_mmu_unmap(sc, sc->sc_mmu.global_pgd, sc->sc_shave_vaddr,
		    sc->sc_fw_shave.size);
		ivpu_dmamem_free(sc, &sc->sc_fw_shave);
	}
	ivpu_gbuf_free(sc, &sc->sc_log_verb);
	ivpu_gbuf_free(sc, &sc->sc_log_crit);
	if (sc->sc_fw_runtime.size != 0) {
		ivpu_mmu_unmap(sc, sc->sc_mmu.global_pgd,
		    sc->sc_fw.runtime_addr, sc->sc_fw_runtime.size);
		ivpu_dmamem_free(sc, &sc->sc_fw_runtime);
	}
	(void)ivpu_mmu_flush(sc, IVPU_SSID_GLOBAL);
	vmem_destroy(sc->sc_va_global);
	sc->sc_va_global = NULL;
}

/*
 * Load a fresh image and write the boot parameters.  Each start is a cold
 * boot: nothing survives from an earlier firmware run.
 */
void
ivpu_fw_prepare_boot(struct ivpu_softc *sc)
{
	const struct ivpu_fwimage *fw = &sc->sc_fw;
	uint8_t *runtime = sc->sc_fw_runtime.kva;
	struct vpu_boot_params *bp = sc->sc_fw_runtime.kva;
	const uint64_t rx = sc->sc_ipc_rx.vaddr;
	const size_t rx_half = sc->sc_ipc_rx.mem.size / 2;
	struct timeval tv;

	memset(runtime, 0, sc->sc_fw_runtime.size);
	memcpy(runtime + fw->image_load_offset,
	    (const uint8_t *)sc->sc_fwfile + IVPU_FW_IMAGE_OFFSET,
	    fw->image_size);
	memset(sc->sc_log_crit.mem.kva, 0, sc->sc_log_crit.mem.size);
	memset(sc->sc_log_verb.mem.kva, 0, sc->sc_log_verb.mem.size);

	bp->magic = VPU_BOOT_PARAMS_MAGIC;
	bp->vpu_id = sc->sc_pa.pa_bus;
	bp->perf_clk_frequency = IVPU_PERF_CLK_HZ;

	bp->shared_region_base = sc->sc_va_shared_start;
	bp->shared_region_size = IVPU_VA_SHARED_SIZE;
	bp->ipc_header_area_start = rx;
	bp->ipc_header_area_size = rx_half;
	bp->ipc_payload_area_start = rx + rx_half;
	bp->ipc_payload_area_size = rx_half;
	bp->global_aliased_pio_base = IVPU_VA_USER_START;
	bp->global_aliased_pio_size = IVPU_VA_USER_SIZE;

	bp->autoconfig = 1;
	bp->cache_defaults[VPU_BOOT_L2_CACHE_CFG_NN].use = 1;
	bp->cache_defaults[VPU_BOOT_L2_CACHE_CFG_NN].cfg =
	    IVPU_VA_SHAVE_START >> 31;
	bp->shave_nn_fw_base = sc->sc_shave_vaddr;

	bp->watchdog_irq_mss = 32;
	bp->watchdog_irq_nce = 33;
	bp->si_stepping = sc->sc_revision;
	bp->device_id = PCI_PRODUCT(sc->sc_id);
	bp->feature_exclusion = 0;		/* both tiles */
	bp->sku = IVPU_SKU;
	bp->min_freq_pll_ratio = sc->sc_min_ratio;
	bp->pn_freq_pll_ratio = sc->sc_pn_ratio;
	bp->max_freq_pll_ratio = sc->sc_max_ratio;

	bp->default_trace_level = IVPU_LOG_LEVEL_ERROR;
	bp->tracing_buff_message_format_mask = 1ULL << VPU_TRACING_FORMAT_STRING;
	bp->trace_destination_mask = VPU_TRACE_DESTINATION_VERBOSE_TRACING;
	bp->trace_hw_component_mask = ~0ULL;
	bp->crit_tracing_buff_addr = sc->sc_log_crit.vaddr;
	bp->crit_tracing_buff_size = sc->sc_log_crit.mem.size;
	bp->verbose_tracing_buff_addr = sc->sc_log_verb.vaddr;
	bp->verbose_tracing_buff_size = sc->sc_log_verb.mem.size;

	bp->punit_telemetry_sram_base = IVPU_RDB(sc, BTRS_TELEMETRY_OFFSET);
	bp->punit_telemetry_sram_size = IVPU_RDB(sc, BTRS_TELEMETRY_SIZE);
	bp->vpu_telemetry_enable = IVPU_RDB(sc, BTRS_TELEMETRY_ENABLE);

	bp->vpu_scheduling_mode = VPU_SCHEDULING_MODE_HW;
	bp->vpu_focus_present_timer_ms = IVPU_FOCUS_TIMER_MS;
	bp->d0i3_delayed_entry = 1;
	microtime(&tv);
	bp->system_time_us = (uint64_t)tv.tv_sec * 1000000 + tv.tv_usec;
	membar_sync();
}
