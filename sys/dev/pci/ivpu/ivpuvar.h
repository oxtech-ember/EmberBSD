/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * Internal interfaces of the Intel NPU driver.  See README.md for the
 * contract and the split between common code and the hardware adapter.
 */

#ifndef _DEV_PCI_IVPU_IVPUVAR_H_
#define _DEV_PCI_IVPU_IVPUVAR_H_

#include <sys/param.h>
#include <sys/bus.h>
#include <sys/condvar.h>
#include <sys/device.h>
#include <sys/mutex.h>
#include <sys/queue.h>
#include <sys/sysctl.h>
#include <sys/vmem.h>

#include <uvm/uvm_extern.h>
#include <uvm/uvm_object.h>

#include <dev/pci/pcireg.h>
#include <dev/pci/pcivar.h>

#include "ivpu_fwimage.h"
#include "ivpuio.h"

/*
 * Activation stages.  Each stage includes the lower ones.  See README.md.
 */
#define IVPU_STAGE_OFF		0	/* no register access */
#define IVPU_STAGE_PROBE	1	/* D0, read buttress fuses */
#define IVPU_STAGE_POWER	2	/* power islands, no DMA */
#define IVPU_STAGE_MMU		3	/* bus master and NPU MMU */
#define IVPU_STAGE_RUN		4	/* firmware running */

/* Stream and substream identifiers of the NPU MMU. */
#define IVPU_SSID_GLOBAL	0
#define IVPU_SSID_FIRST_USER	2
#define IVPU_NUM_CONTEXTS	64
#define IVPU_SSID_MAX		(IVPU_SSID_FIRST_USER + IVPU_NUM_CONTEXTS)

/*
 * NPU virtual address ranges of the 3720.  The global range belongs to the
 * firmware context; each user context has its own tables for the others.
 */
#define IVPU_VA_SHARED_SIZE	(256UL * 1024 * 1024)
#define IVPU_VA_USER_START	0x88000000UL
#define IVPU_VA_USER_SIZE	(511UL * 1024 * 1024)
#define IVPU_VA_SHAVE_START	0x180000000UL
#define IVPU_VA_SHAVE_SIZE	(2UL * 1024 * 1024 * 1024)
#define IVPU_VA_DMA_START	0x200000000UL
#define IVPU_VA_DMA_SIZE	(128UL * 1024 * 1024 * 1024)

/* The device address limit of the NPU. */
#define IVPU_DMA_BITS		38

#define IVPU_BO_SIZE_MAX	(1UL * 1024 * 1024 * 1024)
#define IVPU_BO_PER_CTX_MAX	65536
#define IVPU_JOB_BUFFERS_MAX	4096

#define IVPU_NUM_PRIORITIES	4
#define IVPU_DB_MIN		1
#define IVPU_DB_MAX		255
#define IVPU_CMDQ_SIZE		PAGE_SIZE

/* Timeouts, milliseconds. */
#define IVPU_TIMEOUT_BOOT	1000
#define IVPU_TIMEOUT_JSM	500
#define IVPU_TIMEOUT_TDR	2000
#define IVPU_TIMEOUT_INFERENCE	60000

/* Events that the hardware adapter reports from the interrupt handler. */
#define IVPU_EV_IPC		__BIT(0)
#define IVPU_EV_MMU_FAULT	__BIT(1)
#define IVPU_EV_MMU_ERROR	__BIT(2)
#define IVPU_EV_WATCHDOG	__BIT(3)
#define IVPU_EV_FATAL		__BIT(4)	/* bus or buttress error */
#define IVPU_EV_HANDLED		__BIT(5)

/* Coherent, physically scattered memory that the NPU can reach. */
struct ivpu_dmamem {
	bus_dmamap_t		map;
	bus_dma_segment_t	*segs;
	int			nsegs;
	int			maxsegs;
	void			*kva;
	size_t			size;
};

/* A driver buffer mapped into the global (firmware) context. */
struct ivpu_gbuf {
	struct ivpu_dmamem	mem;
	uint64_t		vaddr;
};

/* One page table of the NPU MMU and its software shadow. */
struct ivpu_pt {
	struct ivpu_dmamem	mem;
	uint64_t		*ent;
	bus_addr_t		pa;
	struct ivpu_pt		**child;	/* NULL at the last level */
};

struct ivpu_mmu {
	struct ivpu_dmamem	strtab;
	struct ivpu_dmamem	cdtab;
	struct ivpu_dmamem	cmdq;
	struct ivpu_dmamem	evtq;
	struct ivpu_pt		*global_pgd;
	uint32_t		cmdq_prod;
	uint32_t		evtq_cons;
	bool			on;
};

struct ivpu_bo {
	LIST_ENTRY(ivpu_bo)	link;		/* context or retained list */
	uint32_t		handle;
	uint32_t		flags;
	size_t			size;
	uint64_t		vaddr;
	vmem_t			*arena;
	struct uvm_object	*uobj;
	unsigned		refs;		/* handle and jobs */
	unsigned		busy;		/* unfinished jobs */
	uint32_t		job_status;	/* of the last command job */
};

struct ivpu_cmdq {
	bool			allocated;
	bool			registered;	/* the firmware knows it */
	uint32_t		id;
	uint32_t		db;
	struct ivpu_gbuf	buf;
	struct ivpu_bo		*preempt1;
	struct ivpu_bo		*preempt2;
};

struct ivpu_ctx {
	LIST_ENTRY(ivpu_ctx)	link;
	struct ivpu_softc	*sc;
	uint32_t		ssid;
	struct ivpu_pt		*pgd;
	vmem_t			*va_user;
	vmem_t			*va_shave;
	vmem_t			*va_dma;
	LIST_HEAD(, ivpu_bo)	bos;
	unsigned		nbos;
	uint32_t		next_handle;
	unsigned		njobs;		/* unfinished */
	bool			faulty;
	struct ivpu_cmdq	cmdq[IVPU_NUM_PRIORITIES];
};

struct ivpu_job {
	TAILQ_ENTRY(ivpu_job)	link;
	struct ivpu_ctx		*ctx;
	uint32_t		id;
	uint32_t		nbos;
	struct ivpu_bo		**bos;		/* [0] is the command buffer */
	time_t			started_ms;
};

struct ivpu_completion {
	uint32_t		job_id;
	uint32_t		status;
};
#define IVPU_COMPLETIONS	128

struct ivpu_softc {
	device_t		sc_dev;
	pci_chipset_tag_t	sc_pc;
	pcitag_t		sc_tag;
	struct pci_attach_args	sc_pa;
	pcireg_t		sc_id;
	uint8_t			sc_revision;

	bus_space_tag_t		sc_vt, sc_bt;
	bus_space_handle_t	sc_vh, sc_bh;
	bus_size_t		sc_vsize, sc_bsize;
	bus_dma_tag_t		sc_dmat;
	bool			sc_dmat_sub;

	pci_intr_handle_t	*sc_ih_array;
	void			*sc_ih;
	unsigned		sc_spurious;
	bool			sc_irq_live;	/* sc_intr_lock */

	/* Serializes all driver state except the interrupt data below. */
	kmutex_t		sc_lock;
	kcondvar_t		sc_job_cv;

	/* Interrupt data. */
	kmutex_t		sc_intr_lock;
	kcondvar_t		sc_ipc_cv;
	kcondvar_t		sc_work_cv;
	uint32_t		sc_events;
	struct ivpu_completion	sc_completions[IVPU_COMPLETIONS];
	unsigned		sc_ncompletions;
	bool			sc_completion_lost;
	bool			sc_work_exit;
	bool			sc_work_pending;
	uint32_t		sc_wait_request;	/* 0: no waiter */
	uint32_t		sc_wait_type;
	bool			sc_reply_valid;
	struct vpu_ipc_msg	sc_reply;

	struct lwp		*sc_work_lwp;
	bool			sc_config_done;

	int			sc_stage;
	bool			sc_dead;	/* reset failed: keep memory */
	bool			sc_detaching;
	bool			sc_restart;	/* stopped by a fault: start */
	unsigned		sc_nopen;
	char			sc_error[64];

	/* Hardware adapter data. */
	unsigned		sc_min_ratio, sc_pn_ratio, sc_max_ratio;

	/* Firmware. */
	void			*sc_fwfile;
	size_t			sc_fwfile_size;
	struct ivpu_fwimage	sc_fw;
	struct ivpu_dmamem	sc_fw_runtime;
	struct ivpu_dmamem	sc_fw_shave;
	struct ivpu_gbuf	sc_log_crit;
	struct ivpu_gbuf	sc_log_verb;
	uint64_t		sc_shave_vaddr;

	/* Global context. */
	struct ivpu_mmu		sc_mmu;
	struct ivpu_pt		*sc_reserved_pgd;
	vmem_t			*sc_va_global;
	uint64_t		sc_va_shared_start;

	/* IPC. */
	struct ivpu_gbuf	sc_ipc_tx;
	struct ivpu_gbuf	sc_ipc_rx;
	uint32_t		sc_request_id;

	/* Contexts and jobs. */
	LIST_HEAD(, ivpu_ctx)	sc_ctxs;
	LIST_HEAD(, ivpu_bo)	sc_retained_bos;
	TAILQ_HEAD(, ivpu_job)	sc_jobs;
	uint64_t		sc_ssid_map[2];
	uint64_t		sc_db_map[4];
	uint32_t		sc_job_seq;
	uint32_t		sc_cmdq_seq;
	uint64_t		sc_inference_id;
	uint64_t		sc_tdr_heartbeat;
	time_t			sc_tdr_checked_ms;
	uint64_t		sc_jobs_done;
	uint32_t		sc_recoveries;
	uint32_t		sc_failures;	/* since the last good job */
	int			sc_resume_stage;
	int			sc_auto;	/* start at open, stop when idle */
	int			sc_idle_ms;	/* idle time before the stop */
	time_t			sc_idle_since_ms;

	struct sysctllog	*sc_sysctllog;
};

#define IVPU_ERR(sc, fmt, ...)						\
	do {								\
		snprintf((sc)->sc_error, sizeof((sc)->sc_error),	\
		    fmt, ## __VA_ARGS__);				\
		aprint_error_dev((sc)->sc_dev, fmt "\n", ## __VA_ARGS__); \
	} while (0)

/* Register access. */
#define IVPU_RDV(sc, r)		bus_space_read_4((sc)->sc_vt, (sc)->sc_vh, (r))
#define IVPU_WRV(sc, r, v)	\
	bus_space_write_4((sc)->sc_vt, (sc)->sc_vh, (r), (v))
#define IVPU_RDB(sc, r)		bus_space_read_4((sc)->sc_bt, (sc)->sc_bh, (r))
#define IVPU_WRB(sc, r, v)	\
	bus_space_write_4((sc)->sc_bt, (sc)->sc_bh, (r), (v))
void	ivpu_wrv8(struct ivpu_softc *, bus_size_t, uint64_t);

time_t	ivpu_uptime_ms(void);

/* ivpu_hw.c: hardware adapter of the 3720. */
int	ivpu_hw_probe(struct ivpu_softc *);
int	ivpu_hw_power_up(struct ivpu_softc *);
int	ivpu_hw_power_down(struct ivpu_softc *);
void	ivpu_hw_boot_fw(struct ivpu_softc *, uint64_t);
void	ivpu_hw_irq_enable(struct ivpu_softc *);
void	ivpu_hw_irq_disable(struct ivpu_softc *);
uint32_t ivpu_hw_irq(struct ivpu_softc *);
bool	ivpu_hw_ipc_rx_pending(struct ivpu_softc *);
uint32_t ivpu_hw_ipc_rx_pop(struct ivpu_softc *);
void	ivpu_hw_ipc_tx(struct ivpu_softc *, uint32_t);
void	ivpu_hw_doorbell(struct ivpu_softc *, unsigned);
uint64_t ivpu_hw_clock_hz(struct ivpu_softc *);
int	ivpu_hw_wait(struct ivpu_softc *, bool, bus_size_t, uint32_t, uint32_t,
	    unsigned);

/* ivpu_mem.c: DMA memory, contexts and buffer objects. */
int	ivpu_dmamem_alloc(struct ivpu_softc *, size_t, struct ivpu_dmamem *);
int	ivpu_dmamem_alloc_contig(struct ivpu_softc *, size_t,
	    struct ivpu_dmamem *);
void	ivpu_dmamem_free(struct ivpu_softc *, struct ivpu_dmamem *);
int	ivpu_gbuf_alloc(struct ivpu_softc *, size_t, struct ivpu_gbuf *);
void	ivpu_gbuf_free(struct ivpu_softc *, struct ivpu_gbuf *);
int	ivpu_ctx_create(struct ivpu_softc *, struct ivpu_ctx **);
void	ivpu_ctx_destroy(struct ivpu_softc *, struct ivpu_ctx *);
int	ivpu_bo_create(struct ivpu_softc *, struct ivpu_ctx *, size_t,
	    uint32_t, bool, struct ivpu_bo **);
struct ivpu_bo *ivpu_bo_lookup(struct ivpu_ctx *, uint32_t);
void	ivpu_bo_close(struct ivpu_softc *, struct ivpu_ctx *,
	    struct ivpu_bo *);
void	ivpu_bo_rele(struct ivpu_softc *, struct ivpu_ctx *,
	    struct ivpu_bo *);

/* ivpu_mmu.c: the MMU inside the NPU. */
int	ivpu_mmu_init(struct ivpu_softc *);
void	ivpu_mmu_fini(struct ivpu_softc *);
int	ivpu_mmu_enable(struct ivpu_softc *);
void	ivpu_mmu_disable(struct ivpu_softc *);
int	ivpu_mmu_ctx_alloc(struct ivpu_softc *, uint32_t, struct ivpu_pt **);
void	ivpu_mmu_ctx_free(struct ivpu_softc *, uint32_t, struct ivpu_pt *);
int	ivpu_mmu_map_page(struct ivpu_softc *, struct ivpu_pt *, uint64_t,
	    bus_addr_t);
void	ivpu_mmu_unmap(struct ivpu_softc *, struct ivpu_pt *, uint64_t,
	    size_t);
int	ivpu_mmu_map_mem(struct ivpu_softc *, struct ivpu_pt *, uint64_t,
	    const struct ivpu_dmamem *);
int	ivpu_mmu_flush(struct ivpu_softc *, uint32_t);
uint32_t ivpu_mmu_event(struct ivpu_softc *, bool *);

/* ivpu_fw.c: firmware file and boot parameters. */
int	ivpu_fw_open(struct ivpu_softc *);
int	ivpu_fw_init(struct ivpu_softc *);
void	ivpu_fw_fini(struct ivpu_softc *);
void	ivpu_fw_prepare_boot(struct ivpu_softc *);

/* ivpu_ipc.c: messages to the firmware. */
int	ivpu_ipc_init(struct ivpu_softc *);
void	ivpu_ipc_fini(struct ivpu_softc *);
void	ivpu_ipc_reset(struct ivpu_softc *);
int	ivpu_ipc_wait_boot(struct ivpu_softc *);
void	ivpu_ipc_intr(struct ivpu_softc *);
int	ivpu_ipc_call(struct ivpu_softc *, struct vpu_ipc_msg *, uint32_t,
	    struct vpu_ipc_msg *);
int	ivpu_ipc_heartbeat(struct ivpu_softc *, uint64_t *);

/* ivpu_job.c: job queues, completion, timeout and cancel. */
int	ivpu_job_setup_firmware(struct ivpu_softc *);
int	ivpu_job_submit(struct ivpu_softc *, struct ivpu_ctx *,
	    const struct ivpu_submit *, const uint32_t *);
void	ivpu_job_complete(struct ivpu_softc *, uint32_t, uint32_t);
void	ivpu_job_abort_all(struct ivpu_softc *);
void	ivpu_job_reset_queues(struct ivpu_softc *);
bool	ivpu_job_timed_out(struct ivpu_softc *);
void	ivpu_job_ctx_release(struct ivpu_softc *, struct ivpu_ctx *);

/* ivpu.c */
int	ivpu_set_stage(struct ivpu_softc *, int);
void	ivpu_recover(struct ivpu_softc *, const char *);
void	ivpu_mmu_broken(struct ivpu_softc *);

#endif /* !_DEV_PCI_IVPU_IVPUVAR_H_ */
