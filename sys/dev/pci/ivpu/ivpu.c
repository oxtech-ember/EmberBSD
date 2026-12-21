/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * Intel NPU driver: autoconfiguration, activation stages, recovery, the
 * character device and the module.  See README.md for the contract.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/conf.h>
#include <sys/file.h>
#include <sys/filedesc.h>
#include <sys/kauth.h>
#include <sys/kernel.h>
#include <sys/kmem.h>
#include <sys/kthread.h>
#include <sys/mman.h>
#include <sys/module.h>
#include <sys/pmf.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/systm.h>

#include <uvm/uvm_extern.h>
#include <uvm/uvm_aobj.h>

#include <dev/pci/pcidevs.h>

#include "ivpuvar.h"
#include "ivpureg.h"

#define IVPU_PRODUCT_ARL	0xad1d

#define IVPU_WORK_PERIOD_MS	500
#define IVPU_SPURIOUS_MAX	1000
/* Restarts without a finished job after which the device stays off. */
#define IVPU_RECOVERY_MAX	3
#define IVPU_IDLE_MS		10000

extern struct cfdriver ivpu_cd;

static int	ivpu_match(device_t, cfdata_t, void *);
static void	ivpu_attach(device_t, device_t, void *);
static int	ivpu_detach(device_t, int);

CFATTACH_DECL_NEW(ivpu, sizeof(struct ivpu_softc), ivpu_match, ivpu_attach,
    ivpu_detach, NULL);

time_t
ivpu_uptime_ms(void)
{
	struct timespec ts;

	getnanouptime(&ts);
	return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void
ivpu_bus_master(struct ivpu_softc *sc, bool on)
{
	pcireg_t csr;

	csr = pci_conf_read(sc->sc_pc, sc->sc_tag, PCI_COMMAND_STATUS_REG);
	if (on)
		csr |= PCI_COMMAND_MASTER_ENABLE;
	else
		csr &= ~PCI_COMMAND_MASTER_ENABLE;
	pci_conf_write(sc->sc_pc, sc->sc_tag, PCI_COMMAND_STATUS_REG, csr);
}

/* Interrupts. */

static int
ivpu_intr(void *arg)
{
	struct ivpu_softc *sc = arg;
	uint32_t events;

	mutex_spin_enter(&sc->sc_intr_lock);
	if (!sc->sc_irq_live) {
		mutex_spin_exit(&sc->sc_intr_lock);
		return 0;
	}
	events = ivpu_hw_irq(sc);
	if (events == 0) {
		/* Do not let an unknown cause take the processor. */
		if (++sc->sc_spurious < IVPU_SPURIOUS_MAX) {
			mutex_spin_exit(&sc->sc_intr_lock);
			return 0;
		}
		ivpu_hw_irq_disable(sc);
		sc->sc_irq_live = false;
		events = IVPU_EV_FATAL;
	}
	sc->sc_spurious = 0;
	if (events & IVPU_EV_IPC)
		ivpu_ipc_intr(sc);
	events &= IVPU_EV_MMU_FAULT | IVPU_EV_MMU_ERROR | IVPU_EV_WATCHDOG |
	    IVPU_EV_FATAL;
	if (events != 0) {
		sc->sc_events |= events;
		sc->sc_work_pending = true;
		cv_signal(&sc->sc_work_cv);
	}
	mutex_spin_exit(&sc->sc_intr_lock);
	return 1;
}

static int
ivpu_intr_attach(struct ivpu_softc *sc)
{
	int counts[PCI_INTR_TYPE_SIZE] = {
		[PCI_INTR_TYPE_INTX] = 0,
		[PCI_INTR_TYPE_MSI] = 1,
		[PCI_INTR_TYPE_MSIX] = 0,
	};
	char buf[PCI_INTRSTR_LEN];
	const char *str;

	if (sc->sc_ih != NULL)
		return 0;
	if (pci_intr_alloc(&sc->sc_pa, &sc->sc_ih_array, counts,
	    PCI_INTR_TYPE_MSI) != 0) {
		IVPU_ERR(sc, "no MSI interrupt");
		return ENXIO;
	}
	str = pci_intr_string(sc->sc_pc, sc->sc_ih_array[0], buf, sizeof(buf));
	pci_intr_setattr(sc->sc_pc, &sc->sc_ih_array[0], PCI_INTR_MPSAFE, true);
	sc->sc_ih = pci_intr_establish_xname(sc->sc_pc, sc->sc_ih_array[0],
	    IPL_VM, ivpu_intr, sc, device_xname(sc->sc_dev));
	if (sc->sc_ih == NULL) {
		pci_intr_release(sc->sc_pc, sc->sc_ih_array, 1);
		IVPU_ERR(sc, "cannot establish interrupt");
		return ENXIO;
	}
	aprint_normal_dev(sc->sc_dev, "interrupting at %s\n", str);
	return 0;
}

static void
ivpu_irq_on(struct ivpu_softc *sc)
{

	mutex_spin_enter(&sc->sc_intr_lock);
	sc->sc_spurious = 0;
	sc->sc_irq_live = true;
	ivpu_hw_irq_enable(sc);
	mutex_spin_exit(&sc->sc_intr_lock);
}

static void
ivpu_irq_off(struct ivpu_softc *sc)
{

	mutex_spin_enter(&sc->sc_intr_lock);
	ivpu_hw_irq_disable(sc);
	sc->sc_irq_live = false;
	mutex_spin_exit(&sc->sc_intr_lock);
}

/* Activation stages. */

/* Stop the device.  All jobs end.  User memory and page tables stay. */
static void
ivpu_power_off(struct ivpu_softc *sc)
{
	bool global;

	if (sc->sc_stage >= IVPU_STAGE_POWER)
		ivpu_irq_off(sc);
	if (sc->sc_stage >= IVPU_STAGE_MMU)
		(void)ivpu_mmu_event(sc, &global);
	if (sc->sc_stage >= IVPU_STAGE_POWER && ivpu_hw_power_down(sc) != 0)
		sc->sc_dead = true;
	ivpu_mmu_disable(sc);
	if (sc->sc_stage >= IVPU_STAGE_MMU)
		ivpu_bus_master(sc, false);
	sc->sc_stage = IVPU_STAGE_OFF;
	ivpu_job_abort_all(sc);
	ivpu_job_reset_queues(sc);
}

static int
ivpu_stage_probe(struct ivpu_softc *sc)
{
	pcireg_t csr;
	int error;

	error = pci_set_powerstate(sc->sc_pc, sc->sc_tag, PCI_PMCSR_STATE_D0);
	if (error != 0 && error != EOPNOTSUPP) {
		IVPU_ERR(sc, "cannot enter D0: %d", error);
		return error;
	}
	csr = pci_conf_read(sc->sc_pc, sc->sc_tag, PCI_COMMAND_STATUS_REG);
	pci_conf_write(sc->sc_pc, sc->sc_tag, PCI_COMMAND_STATUS_REG,
	    csr | PCI_COMMAND_MEM_ENABLE);
	return ivpu_hw_probe(sc);
}

static int
ivpu_stage_mmu(struct ivpu_softc *sc)
{
	int error;

	error = ivpu_intr_attach(sc);
	if (error)
		return error;
	ivpu_bus_master(sc, true);
	error = ivpu_mmu_enable(sc);
	if (error)
		ivpu_bus_master(sc, false);
	return error;
}

/* Memory that needs the firmware file. */
static int
ivpu_load(struct ivpu_softc *sc)
{
	int error;

	if (sc->sc_va_global != NULL)
		return 0;
	error = ivpu_fw_open(sc);
	if (error)
		return error;
	error = ivpu_fw_init(sc);
	if (error)
		return error;
	error = ivpu_ipc_init(sc);
	if (error)
		ivpu_fw_fini(sc);
	return error;
}

static int
ivpu_stage_run(struct ivpu_softc *sc)
{
	bool global;
	int error;

	error = ivpu_load(sc);
	if (error)
		return error;
	ivpu_ipc_reset(sc);
	ivpu_fw_prepare_boot(sc);
	ivpu_hw_boot_fw(sc, sc->sc_fw.entry_point);
	error = ivpu_ipc_wait_boot(sc);
	if (error) {
		(void)ivpu_mmu_event(sc, &global);
		IVPU_ERR(sc, "firmware did not start: status %#x, vector %#x, "
		    "loading %#x, MMU error %#x",
		    IVPU_RDB(sc, BTRS_STATUS),
		    IVPU_RDV(sc, V_CPU_LEON_RT_VEC),
		    IVPU_RDV(sc, V_LOADING_ADDRESS_LO),
		    IVPU_RDV(sc, V_MMU_GERROR));
		return error;
	}
	ivpu_irq_on(sc);
	error = ivpu_job_setup_firmware(sc);
	if (error)
		ivpu_irq_off(sc);
	return error;
}

/* Bring the device to a stage.  A failure leaves it off. */
int
ivpu_set_stage(struct ivpu_softc *sc, int target)
{
	int error = 0;

	KASSERT(mutex_owned(&sc->sc_lock));

	/* The caller says which state it wants: forget a pending restart. */
	sc->sc_restart = false;
	if (target < IVPU_STAGE_OFF || target > IVPU_STAGE_RUN)
		return EINVAL;
	if (sc->sc_dead)
		return EIO;
	if (target < sc->sc_stage) {
		ivpu_power_off(sc);
		if (sc->sc_dead)
			return EIO;
	}
	while (sc->sc_stage < target) {
		const int next = sc->sc_stage + 1;

		switch (next) {
		case IVPU_STAGE_PROBE:
			error = ivpu_stage_probe(sc);
			break;
		case IVPU_STAGE_POWER:
			error = ivpu_hw_power_up(sc);
			if (error == 0)
				ivpu_irq_off(sc);
			break;
		case IVPU_STAGE_MMU:
			error = ivpu_stage_mmu(sc);
			break;
		case IVPU_STAGE_RUN:
			error = ivpu_stage_run(sc);
			break;
		}
		/* ivpu_mmu_broken() has stopped the device meanwhile. */
		if (sc->sc_stage == IVPU_STAGE_OFF && next > IVPU_STAGE_MMU)
			return error ? error : EIO;
		/* A failed stage is torn down like a complete one. */
		sc->sc_stage = next;
		if (error) {
			ivpu_power_off(sc);
			return error;
		}
		aprint_normal_dev(sc->sc_dev, "stage %d\n", next);
	}
	return 0;
}

/*
 * Automatic mode: the first open starts the device.  A failed start counts
 * like a failed restart, so a program that opens the device in a loop cannot
 * switch the NPU on and off without end.
 */
static int
ivpu_auto_start(struct ivpu_softc *sc)
{
	int error;

	KASSERT(mutex_owned(&sc->sc_lock));

	if (sc->sc_stage == IVPU_STAGE_RUN)
		return 0;
	if (sc->sc_dead || sc->sc_failures > IVPU_RECOVERY_MAX)
		return EIO;
	error = ivpu_set_stage(sc, IVPU_STAGE_RUN);
	if (error)
		sc->sc_failures++;
	return error;
}

/* Automatic mode: stop a device that nobody has used for a while. */
static void
ivpu_auto_idle(struct ivpu_softc *sc)
{

	KASSERT(mutex_owned(&sc->sc_lock));

	if (!sc->sc_auto || sc->sc_nopen != 0 || sc->sc_stage == IVPU_STAGE_OFF)
		return;
	if (sc->sc_idle_ms < 0 ||
	    ivpu_uptime_ms() - sc->sc_idle_since_ms < sc->sc_idle_ms)
		return;
	aprint_normal_dev(sc->sc_dev, "idle, stopped\n");
	(void)ivpu_set_stage(sc, IVPU_STAGE_OFF);
}

/* Start again after a stop for a fault, a few times in a row at most. */
static void
ivpu_restart(struct ivpu_softc *sc)
{

	KASSERT(mutex_owned(&sc->sc_lock));

	sc->sc_recoveries++;
	if (++sc->sc_failures > IVPU_RECOVERY_MAX) {
		IVPU_ERR(sc, "too many restarts, the device stays off");
		return;
	}
	(void)ivpu_set_stage(sc, IVPU_STAGE_RUN);
}

/*
 * The NPU MMU did not confirm a command.  A stale translation can still reach
 * pages that the caller is about to release, so reset the device now.  The
 * jobs end as aborted and the work thread starts the device again.  If the
 * reset fails, sc_dead is set and the caller must keep the memory.
 */
void
ivpu_mmu_broken(struct ivpu_softc *sc)
{
	const bool running = sc->sc_stage == IVPU_STAGE_RUN;

	KASSERT(mutex_owned(&sc->sc_lock));

	IVPU_ERR(sc, "the NPU MMU does not respond, stop");
	ivpu_power_off(sc);
	if (running && !sc->sc_dead) {
		sc->sc_restart = true;
		mutex_spin_enter(&sc->sc_intr_lock);
		sc->sc_work_pending = true;
		cv_signal(&sc->sc_work_cv);
		mutex_spin_exit(&sc->sc_intr_lock);
	}
}

/* Restart the device after a fault or a timeout. */
void
ivpu_recover(struct ivpu_softc *sc, const char *reason)
{

	KASSERT(mutex_owned(&sc->sc_lock));

	if (sc->sc_stage != IVPU_STAGE_RUN)
		return;
	IVPU_ERR(sc, "restart: %s", reason);
	ivpu_power_off(sc);
	ivpu_restart(sc);
}

/* Completions, faults and timeouts. */
__dead static void
ivpu_work(void *arg)
{
	struct ivpu_softc *sc = arg;
	struct ivpu_completion *done;
	const size_t donesz = IVPU_COMPLETIONS * sizeof(*done);
	const char *reason;
	uint32_t events;
	unsigned i, n;
	bool global, lost;

	done = kmem_alloc(donesz, KM_SLEEP);
	for (;;) {
		mutex_spin_enter(&sc->sc_intr_lock);
		if (!sc->sc_work_exit && !sc->sc_work_pending) {
			(void)cv_timedwait(&sc->sc_work_cv, &sc->sc_intr_lock,
			    mstohz(IVPU_WORK_PERIOD_MS));
		}
		sc->sc_work_pending = false;
		mutex_spin_exit(&sc->sc_intr_lock);
		if (atomic_load_relaxed(&sc->sc_work_exit))
			break;

		mutex_enter(&sc->sc_lock);
		mutex_spin_enter(&sc->sc_intr_lock);
		n = sc->sc_ncompletions;
		memcpy(done, sc->sc_completions, n * sizeof(*done));
		sc->sc_ncompletions = 0;
		events = sc->sc_events;
		sc->sc_events = 0;
		lost = sc->sc_completion_lost;
		sc->sc_completion_lost = false;
		mutex_spin_exit(&sc->sc_intr_lock);

		reason = NULL;
		if (events & IVPU_EV_MMU_FAULT) {
			if (ivpu_mmu_event(sc, &global) != 0)
				reason = "MMU fault";
		}
		for (i = 0; i < n; i++) {
			if (done[i].status ==
			    VPU_JSM_STATUS_MVNCI_CONTEXT_VIOLATION_HW)
				reason = "context violation";
			else if (done[i].status == VPU_JSM_STATUS_SUCCESS)
				sc->sc_failures = 0;
			ivpu_job_complete(sc, done[i].job_id, done[i].status);
		}
		if (events & IVPU_EV_MMU_ERROR)
			reason = "MMU error";
		if (events & IVPU_EV_WATCHDOG)
			reason = "firmware watchdog";
		if (events & IVPU_EV_FATAL)
			reason = "bus error";
		if (lost)
			reason = "lost completion";
		if (reason == NULL && ivpu_job_timed_out(sc))
			reason = "job timeout";
		if (reason != NULL)
			ivpu_recover(sc, reason);
		if (sc->sc_restart) {
			sc->sc_restart = false;
			if (sc->sc_stage == IVPU_STAGE_OFF)
				ivpu_restart(sc);
		}
		ivpu_auto_idle(sc);
		mutex_exit(&sc->sc_lock);
	}
	kmem_free(done, donesz);
	kthread_exit(0);
}

/* The file interface. */

static int
ivpu_get_param(struct ivpu_softc *sc, struct ivpu_ctx *ctx,
    struct ivpu_param *p)
{

	KASSERT(mutex_owned(&sc->sc_lock));

	switch (p->param) {
	case IVPU_PARAM_DEVICE_ID:
		p->value = PCI_PRODUCT(sc->sc_id);
		return 0;
	case IVPU_PARAM_DEVICE_REVISION:
		p->value = sc->sc_revision;
		return 0;
	case IVPU_PARAM_PLATFORM_TYPE:
		p->value = 0;
		return 0;
	case IVPU_PARAM_CORE_CLOCK_RATE:
		/* Known after the first probe of the device. */
		p->value = ivpu_hw_clock_hz(sc);
		return 0;
	case IVPU_PARAM_NUM_CONTEXTS:
		p->value = IVPU_NUM_CONTEXTS;
		return 0;
	case IVPU_PARAM_CONTEXT_BASE_ADDRESS:
		p->value = IVPU_VA_USER_START;
		return 0;
	case IVPU_PARAM_CONTEXT_ID:
		p->value = ctx->ssid;
		return 0;
	case IVPU_PARAM_FW_API_VERSION:
		if (sc->sc_fwfile == NULL)
			return ENXIO;
		if (p->index >= VPU_FW_API_VER_NUM)
			return EINVAL;
		p->value = ((const struct vpu_firmware_header *)
		    sc->sc_fwfile)->api_version[p->index];
		return 0;
	case IVPU_PARAM_ENGINE_HEARTBEAT:
		if (p->index != IVPU_ENGINE_COMPUTE)
			return EINVAL;
		if (sc->sc_stage != IVPU_STAGE_RUN)
			return ENODEV;
		return ivpu_ipc_heartbeat(sc, &p->value);
	case IVPU_PARAM_UNIQUE_INFERENCE_ID:
		p->value = ++sc->sc_inference_id;
		return 0;
	case IVPU_PARAM_TILE_CONFIG:
		p->value = 0;
		return 0;
	case IVPU_PARAM_SKU:
		p->value = IVPU_SKU;
		return 0;
	case IVPU_PARAM_CAPABILITIES:
		p->value = p->index == IVPU_CAP_DMA_MEMORY_RANGE;
		return 0;
	default:
		return EINVAL;
	}
}

static int
ivpu_copy_string(char *to, size_t *len, const char *from)
{
	const size_t full = strlen(from);
	int error = 0;

	if (to != NULL && *len != 0)
		error = copyout(from, to, MIN(*len, full));
	*len = full;
	return error;
}

static int
ivpu_version(struct ivpu_drm_version *v)
{
	int error;

	v->version_major = IVPU_DRIVER_MAJOR;
	v->version_minor = IVPU_DRIVER_MINOR;
	v->version_patchlevel = 0;
	error = ivpu_copy_string(v->name, &v->name_len, IVPU_DRIVER_NAME);
	if (error == 0)
		error = ivpu_copy_string(v->date, &v->date_len, "");
	if (error == 0)
		error = ivpu_copy_string(v->desc, &v->desc_len,
		    IVPU_DRIVER_DESC);
	return error;
}

static int
ivpu_submit_ioctl(struct ivpu_softc *sc, struct ivpu_ctx *ctx,
    const struct ivpu_submit *args)
{
	uint32_t *handles;
	size_t size;
	int error;

	if (args->buffer_count == 0 ||
	    args->buffer_count > IVPU_JOB_BUFFERS_MAX)
		return EINVAL;
	size = args->buffer_count * sizeof(*handles);
	handles = kmem_alloc(size, KM_SLEEP);
	error = copyin((const void *)(uintptr_t)args->buffers_ptr, handles,
	    size);
	if (error == 0) {
		mutex_enter(&sc->sc_lock);
		error = ivpu_job_submit(sc, ctx, args, handles);
		/* The work thread starts to watch the job. */
		mutex_exit(&sc->sc_lock);
	}
	kmem_free(handles, size);
	return error;
}

static int
ivpu_bo_wait_ioctl(struct ivpu_softc *sc, struct ivpu_ctx *ctx,
    struct ivpu_bo_wait_args *args)
{
	struct ivpu_bo *bo;
	struct timespec ts;
	int64_t now;
	int error = 0;

	if (args->flags != 0)
		return EINVAL;

	mutex_enter(&sc->sc_lock);
	bo = ivpu_bo_lookup(ctx, args->handle);
	if (bo == NULL) {
		mutex_exit(&sc->sc_lock);
		return ENOENT;
	}
	bo->refs++;
	while (bo->busy != 0) {
		nanouptime(&ts);
		now = (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
		if (now >= args->timeout_ns) {
			error = ETIMEDOUT;
			break;
		}
		error = cv_timedwait_sig(&sc->sc_job_cv, &sc->sc_lock,
		    MAX(1, mstohz(MIN((args->timeout_ns - now) / 1000000,
		    1000))));
		if (error != 0 && error != EWOULDBLOCK)
			break;
		error = 0;
	}
	args->job_status = bo->job_status;
	ivpu_bo_rele(sc, ctx, bo);
	mutex_exit(&sc->sc_lock);
	return error;
}

static int
ivpu_ioctl(struct file *fp, u_long cmd, void *data)
{
	struct ivpu_ctx *ctx = fp->f_data;
	struct ivpu_softc *sc = ctx->sc;
	struct ivpu_bo *bo;
	int error = 0;

	switch (cmd) {
	case IVPU_IOCTL_VERSION:
		return ivpu_version(data);
	case IVPU_IOCTL_SUBMIT:
		return ivpu_submit_ioctl(sc, ctx, data);
	case IVPU_IOCTL_BO_WAIT:
		return ivpu_bo_wait_ioctl(sc, ctx, data);
	}

	mutex_enter(&sc->sc_lock);
	switch (cmd) {
	case IVPU_IOCTL_GET_PARAM:
		error = ivpu_get_param(sc, ctx, data);
		break;
	case IVPU_IOCTL_BO_CREATE: {
		struct ivpu_bo_create_args *a = data;

		if (a->size > IVPU_BO_SIZE_MAX) {
			error = EINVAL;
			break;
		}
		error = ivpu_bo_create(sc, ctx, a->size, a->flags, true, &bo);
		if (error == 0) {
			a->handle = bo->handle;
			a->vpu_addr = bo->vaddr;
		}
		break;
	}
	case IVPU_IOCTL_BO_INFO: {
		struct ivpu_bo_info_args *a = data;

		bo = ivpu_bo_lookup(ctx, a->handle);
		if (bo == NULL) {
			error = ENOENT;
			break;
		}
		a->flags = bo->flags;
		a->vpu_addr = bo->vaddr;
		a->mmap_offset = (uint64_t)bo->handle << 32;
		a->size = bo->size;
		break;
	}
	case IVPU_IOCTL_GEM_CLOSE: {
		const struct ivpu_gem_close *a = data;

		bo = ivpu_bo_lookup(ctx, a->handle);
		if (bo == NULL)
			error = ENOENT;
		else
			ivpu_bo_close(sc, ctx, bo);
		break;
	}
	default:
		error = ENOTTY;
		break;
	}
	mutex_exit(&sc->sc_lock);
	return error;
}

static int
ivpu_mmap(struct file *fp, off_t *offp, size_t size, int prot, int *flagsp,
    int *advicep, struct uvm_object **uobjp, int *maxprotp)
{
	struct ivpu_ctx *ctx = fp->f_data;
	struct ivpu_softc *sc = ctx->sc;
	struct ivpu_bo *bo;
	const uint64_t off = *offp & 0xffffffffULL;
	int error = 0;

	if (prot & PROT_EXEC)
		return EACCES;
	if ((*flagsp & MAP_SHARED) == 0 || *offp < 0)
		return EINVAL;

	mutex_enter(&sc->sc_lock);
	bo = ivpu_bo_lookup(ctx, (uint64_t)*offp >> 32);
	if (bo == NULL || size > bo->size || off > bo->size - size) {
		error = EINVAL;
	} else {
		uao_reference(bo->uobj);
		*uobjp = bo->uobj;
		*offp = off;
		*maxprotp = VM_PROT_READ | VM_PROT_WRITE;
		*advicep = UVM_ADV_RANDOM;
	}
	mutex_exit(&sc->sc_lock);
	return error;
}

static int
ivpu_close(struct file *fp)
{
	struct ivpu_ctx *ctx = fp->f_data;
	struct ivpu_softc *sc = ctx->sc;

	mutex_enter(&sc->sc_lock);
	ivpu_job_ctx_release(sc, ctx);
	if (!sc->sc_dead)
		ivpu_ctx_destroy(sc, ctx);
	sc->sc_nopen--;
	sc->sc_idle_since_ms = ivpu_uptime_ms();
	mutex_exit(&sc->sc_lock);
	fp->f_data = NULL;
	return 0;
}

static const struct fileops ivpu_fileops = {
	.fo_name = "ivpu",
	.fo_read = fbadop_read,
	.fo_write = fbadop_write,
	.fo_ioctl = ivpu_ioctl,
	.fo_fcntl = fnullop_fcntl,
	.fo_poll = fnullop_poll,
	.fo_stat = fbadop_stat,
	.fo_close = ivpu_close,
	.fo_kqfilter = fnullop_kqfilter,
	.fo_restart = fnullop_restart,
	.fo_mmap = ivpu_mmap,
};

static int
ivpu_open(dev_t dev, int flags, int type, struct lwp *l)
{
	struct ivpu_softc *sc;
	struct ivpu_ctx *ctx;
	struct file *fp;
	device_t self;
	int error, fd;

	self = device_lookup_acquire(&ivpu_cd, minor(dev));
	if (self == NULL)
		return ENXIO;
	sc = device_private(self);

	error = fd_allocfile(&fp, &fd);
	if (error)
		goto out;
	mutex_enter(&sc->sc_lock);
	if (!sc->sc_config_done || sc->sc_detaching) {
		error = ENXIO;
	} else {
		error = sc->sc_auto ? ivpu_auto_start(sc) : 0;
		if (error == 0)
			error = ivpu_ctx_create(sc, &ctx);
		if (error == 0)
			sc->sc_nopen++;
	}
	mutex_exit(&sc->sc_lock);
	if (error) {
		fd_abort(curproc, fp, fd);
		goto out;
	}
	error = fd_clone(fp, fd, flags, &ivpu_fileops, ctx);
out:
	device_release(self);
	return error;
}

const struct cdevsw ivpu_cdevsw = {
	.d_open = ivpu_open,
	.d_close = noclose,
	.d_read = noread,
	.d_write = nowrite,
	.d_ioctl = noioctl,
	.d_stop = nostop,
	.d_tty = notty,
	.d_poll = nopoll,
	.d_mmap = nommap,
	.d_kqfilter = nokqfilter,
	.d_discard = nodiscard,
	.d_flag = D_OTHER | D_MPSAFE,
};

/* sysctl hw.ivpuN */

static int
ivpu_sysctl_stage(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct ivpu_softc *sc = node.sysctl_data;
	int error, stage;

	stage = atomic_load_relaxed(&sc->sc_stage);
	node.sysctl_data = &stage;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error != 0 || newp == NULL)
		return error;

	mutex_enter(&sc->sc_lock);
	if (sc->sc_detaching) {
		error = ENXIO;
	} else {
		/* An explicit request starts a new restart budget. */
		sc->sc_failures = 0;
		error = ivpu_set_stage(sc, stage);
		sc->sc_idle_since_ms = ivpu_uptime_ms();
	}
	mutex_exit(&sc->sc_lock);
	return error;
}

static int
ivpu_sysctl_auto(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct ivpu_softc *sc = node.sysctl_data;
	int error, val;

	val = atomic_load_relaxed(&sc->sc_auto);
	node.sysctl_data = &val;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error != 0 || newp == NULL)
		return error;
	if (val != 0 && val != 1)
		return EINVAL;

	mutex_enter(&sc->sc_lock);
	sc->sc_auto = val;
	/* The idle time counts from now. */
	sc->sc_idle_since_ms = ivpu_uptime_ms();
	mutex_exit(&sc->sc_lock);
	return 0;
}

static int
ivpu_sysctl_heartbeat(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct ivpu_softc *sc = node.sysctl_data;
	uint64_t heartbeat = 0;
	int error;

	if (newp != NULL)
		return EPERM;
	mutex_enter(&sc->sc_lock);
	error = sc->sc_stage == IVPU_STAGE_RUN ?
	    ivpu_ipc_heartbeat(sc, &heartbeat) : ENODEV;
	mutex_exit(&sc->sc_lock);
	if (error)
		return error;
	node.sysctl_data = &heartbeat;
	return sysctl_lookup(SYSCTLFN_CALL(&node));
}

/* The raw firmware log, for diagnosis of a firmware failure. */
static int
ivpu_sysctl_fwlog(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct ivpu_softc *sc = node.sysctl_data;
	const struct ivpu_gbuf *log;

	if (newp != NULL)
		return EPERM;
	log = strcmp(node.sysctl_name, "fwlog") == 0 ?
	    &sc->sc_log_verb : &sc->sc_log_crit;
	if (log->mem.size == 0)
		return ENODEV;
	node.sysctl_data = log->mem.kva;
	node.sysctl_size = log->mem.size;
	return sysctl_lookup(SYSCTLFN_CALL(&node));
}

static void
ivpu_sysctl_attach(struct ivpu_softc *sc)
{
	const struct sysctlnode *node;

	if (sysctl_createv(&sc->sc_sysctllog, 0, NULL, &node, 0, CTLTYPE_NODE,
	    device_xname(sc->sc_dev), SYSCTL_DESCR("Intel NPU"),
	    NULL, 0, NULL, 0, CTL_HW, CTL_CREATE, CTL_EOL) != 0)
		return;
	(void)sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
	    CTLFLAG_READWRITE, CTLTYPE_INT, "stage",
	    SYSCTL_DESCR("0 off, 1 probe, 2 power, 3 MMU, 4 firmware"),
	    ivpu_sysctl_stage, 0, (void *)sc, 0, CTL_CREATE, CTL_EOL);
	(void)sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
	    CTLFLAG_READWRITE, CTLTYPE_INT, "auto",
	    SYSCTL_DESCR("1: start at open, stop after the idle time"),
	    ivpu_sysctl_auto, 0, (void *)sc, 0, CTL_CREATE, CTL_EOL);
	(void)sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
	    CTLFLAG_READWRITE, CTLTYPE_INT, "idle",
	    SYSCTL_DESCR("Idle time in ms before an automatic stop, -1: never"),
	    NULL, 0, &sc->sc_idle_ms, 0, CTL_CREATE, CTL_EOL);
	(void)sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL, 0,
	    CTLTYPE_QUAD, "heartbeat",
	    SYSCTL_DESCR("Ask the firmware for the engine heartbeat"),
	    ivpu_sysctl_heartbeat, 0, (void *)sc, 0, CTL_CREATE, CTL_EOL);
	(void)sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL, 0,
	    CTLTYPE_STRING, "firmware", SYSCTL_DESCR("Firmware version"),
	    NULL, 0, sc->sc_fw.version, sizeof(sc->sc_fw.version),
	    CTL_CREATE, CTL_EOL);
	(void)sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL, 0,
	    CTLTYPE_STRING, "last_error", SYSCTL_DESCR("Last driver error"),
	    NULL, 0, sc->sc_error, sizeof(sc->sc_error), CTL_CREATE, CTL_EOL);
	(void)sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL, 0,
	    CTLTYPE_QUAD, "jobs", SYSCTL_DESCR("Finished jobs"),
	    NULL, 0, &sc->sc_jobs_done, 0, CTL_CREATE, CTL_EOL);
	(void)sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL, 0,
	    CTLTYPE_INT, "restarts", SYSCTL_DESCR("Restarts after failures"),
	    NULL, 0, &sc->sc_recoveries, 0, CTL_CREATE, CTL_EOL);
	(void)sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
	    CTLFLAG_PRIVATE, CTLTYPE_STRUCT, "fwlog",
	    SYSCTL_DESCR("Firmware log buffer"),
	    ivpu_sysctl_fwlog, 0, (void *)sc, 0, CTL_CREATE, CTL_EOL);
	(void)sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
	    CTLFLAG_PRIVATE, CTLTYPE_STRUCT, "fwlog_crit",
	    SYSCTL_DESCR("Firmware critical log buffer"),
	    ivpu_sysctl_fwlog, 0, (void *)sc, 0, CTL_CREATE, CTL_EOL);
}

/* Autoconfiguration. */

static int
ivpu_match(device_t parent, cfdata_t cf, void *aux)
{
	const struct pci_attach_args *pa = aux;

	return PCI_VENDOR(pa->pa_id) == PCI_VENDOR_INTEL &&
	    PCI_PRODUCT(pa->pa_id) == IVPU_PRODUCT_ARL;
}

static bool
ivpu_suspend(device_t self, const pmf_qual_t *qual)
{
	struct ivpu_softc *sc = device_private(self);
	bool ok;

	mutex_enter(&sc->sc_lock);
	/* An automatic device that is not in use stays off after the sleep. */
	sc->sc_resume_stage = sc->sc_auto && sc->sc_nopen == 0 ?
	    IVPU_STAGE_OFF : sc->sc_stage;
	ivpu_power_off(sc);
	ok = !sc->sc_dead;
	mutex_exit(&sc->sc_lock);
	return ok;
}

static bool
ivpu_resume(device_t self, const pmf_qual_t *qual)
{
	struct ivpu_softc *sc = device_private(self);

	mutex_enter(&sc->sc_lock);
	(void)ivpu_set_stage(sc, sc->sc_resume_stage);
	mutex_exit(&sc->sc_lock);
	return true;
}

static int
ivpu_map_bar(struct ivpu_softc *sc, int reg, bus_size_t min,
    bus_space_tag_t *tag, bus_space_handle_t *handle, bus_size_t *size)
{
	const pcireg_t type = pci_mapreg_type(sc->sc_pc, sc->sc_tag, reg);

	if (PCI_MAPREG_TYPE(type) != PCI_MAPREG_TYPE_MEM ||
	    pci_mapreg_map(&sc->sc_pa, reg, type, BUS_SPACE_MAP_LINEAR, tag,
	    handle, NULL, size) != 0) {
		*size = 0;
		return ENXIO;
	}
	return *size >= min ? 0 : ENXIO;
}

static void
ivpu_attach(device_t parent, device_t self, void *aux)
{
	struct ivpu_softc *sc = device_private(self);
	const struct pci_attach_args *pa = aux;

	sc->sc_dev = self;
	sc->sc_pa = *pa;
	sc->sc_pc = pa->pa_pc;
	sc->sc_tag = pa->pa_tag;
	sc->sc_id = pa->pa_id;
	sc->sc_revision = PCI_REVISION(pa->pa_class);
	pci_aprint_devinfo(pa, NULL);

	mutex_init(&sc->sc_lock, MUTEX_DEFAULT, IPL_NONE);
	mutex_init(&sc->sc_intr_lock, MUTEX_DEFAULT, IPL_VM);
	cv_init(&sc->sc_job_cv, "ivpujob");
	cv_init(&sc->sc_ipc_cv, "ivpuipc");
	cv_init(&sc->sc_work_cv, "ivpuwork");
	LIST_INIT(&sc->sc_ctxs);
	LIST_INIT(&sc->sc_retained_bos);
	sc->sc_idle_ms = IVPU_IDLE_MS;
	TAILQ_INIT(&sc->sc_jobs);

	if (ivpu_map_bar(sc, IVPU_BAR_V, IVPU_BARV_MIN_SIZE, &sc->sc_vt,
	    &sc->sc_vh, &sc->sc_vsize) != 0 ||
	    ivpu_map_bar(sc, IVPU_BAR_B, IVPU_BARB_MIN_SIZE, &sc->sc_bt,
	    &sc->sc_bh, &sc->sc_bsize) != 0) {
		aprint_error_dev(self, "cannot map registers\n");
		return;
	}

	sc->sc_dmat = pa->pa_dmat;
	if (pci_dma64_available(pa)) {
		if (bus_dmatag_subregion(pa->pa_dmat64, 0,
		    __MASK(IVPU_DMA_BITS), &sc->sc_dmat,
		    BUS_DMA_WAITOK) == 0)
			sc->sc_dmat_sub = true;
		else
			sc->sc_dmat = pa->pa_dmat;
	}

	if (ivpu_mmu_init(sc) != 0) {
		aprint_error_dev(self, "cannot allocate page tables\n");
		return;
	}
	/* Only report a missing file here; stage 4 tries again. */
	(void)ivpu_fw_open(sc);

	if (kthread_create(PRI_NONE, KTHREAD_MPSAFE | KTHREAD_MUSTJOIN, NULL,
	    ivpu_work, sc, &sc->sc_work_lwp, "%s", device_xname(self)) != 0) {
		aprint_error_dev(self, "cannot create thread\n");
		return;
	}
	ivpu_sysctl_attach(sc);
	if (!pmf_device_register(self, ivpu_suspend, ivpu_resume))
		aprint_error_dev(self, "cannot register power handler\n");
	sc->sc_config_done = true;
	aprint_normal_dev(self, "passive, raise hw.%s.stage to start\n",
	    device_xname(self));
}

static int
ivpu_detach(device_t self, int flags)
{
	struct ivpu_softc *sc = device_private(self);

	mutex_enter(&sc->sc_lock);
	if (sc->sc_nopen != 0 || sc->sc_dead) {
		mutex_exit(&sc->sc_lock);
		return EBUSY;
	}
	sc->sc_detaching = true;
	mutex_exit(&sc->sc_lock);

	/* This removes the nodes and waits for running handlers. */
	sysctl_teardown(&sc->sc_sysctllog);

	if (sc->sc_work_lwp != NULL) {
		mutex_spin_enter(&sc->sc_intr_lock);
		atomic_store_relaxed(&sc->sc_work_exit, true);
		cv_signal(&sc->sc_work_cv);
		mutex_spin_exit(&sc->sc_intr_lock);
		(void)kthread_join(sc->sc_work_lwp);
		sc->sc_work_lwp = NULL;
	}

	mutex_enter(&sc->sc_lock);
	ivpu_power_off(sc);
	if (sc->sc_dead) {
		/* The device can still reach the buffers: keep all. */
		mutex_exit(&sc->sc_lock);
		return EBUSY;
	}
	if (sc->sc_config_done)
		pmf_device_deregister(self);
	if (sc->sc_va_global != NULL) {
		ivpu_ipc_fini(sc);
		ivpu_fw_fini(sc);
	}
	if (sc->sc_mmu.global_pgd != NULL)
		ivpu_mmu_fini(sc);
	mutex_exit(&sc->sc_lock);

	if (sc->sc_ih != NULL) {
		pci_intr_disestablish(sc->sc_pc, sc->sc_ih);
		pci_intr_release(sc->sc_pc, sc->sc_ih_array, 1);
	}
	if (sc->sc_fwfile != NULL)
		kmem_free(sc->sc_fwfile, sc->sc_fwfile_size);
	if (sc->sc_dmat_sub)
		bus_dmatag_destroy(sc->sc_dmat);
	if (sc->sc_bsize != 0)
		bus_space_unmap(sc->sc_bt, sc->sc_bh, sc->sc_bsize);
	if (sc->sc_vsize != 0)
		bus_space_unmap(sc->sc_vt, sc->sc_vh, sc->sc_vsize);
	cv_destroy(&sc->sc_work_cv);
	cv_destroy(&sc->sc_ipc_cv);
	cv_destroy(&sc->sc_job_cv);
	mutex_destroy(&sc->sc_intr_lock);
	mutex_destroy(&sc->sc_lock);
	return 0;
}

/* The module.  It is never loaded automatically. */

MODULE(MODULE_CLASS_DRIVER, ivpu, "pci");

#ifdef _MODULE
/* Provided by the module's ioconf.c. */
extern struct cfdriver * const cfdriver_ioconf_ivpu[];
extern const struct cfattachinit cfattach_ioconf_ivpu[];
extern struct cfdata cfdata_ioconf_ivpu[];
#endif

static int
ivpu_modcmd(modcmd_t cmd, void *opaque)
{
#ifdef _MODULE
	static devmajor_t bmajor = NODEVMAJOR, cmajor = NODEVMAJOR;
	int error;
#endif

	switch (cmd) {
	case MODULE_CMD_INIT:
#ifdef _MODULE
		error = devsw_attach("ivpu", NULL, &bmajor, &ivpu_cdevsw,
		    &cmajor);
		if (error)
			return error;
		error = config_init_component(cfdriver_ioconf_ivpu,
		    cfattach_ioconf_ivpu, cfdata_ioconf_ivpu);
		if (error)
			devsw_detach(NULL, &ivpu_cdevsw);
		return error;
#else
		return 0;
#endif
	case MODULE_CMD_FINI:
#ifdef _MODULE
		devsw_detach(NULL, &ivpu_cdevsw);
		error = config_fini_component(cfdriver_ioconf_ivpu,
		    cfattach_ioconf_ivpu, cfdata_ioconf_ivpu);
		if (error) {
			(void)devsw_attach("ivpu", NULL, &bmajor,
			    &ivpu_cdevsw, &cmajor);
		}
		return error;
#else
		return 0;
#endif
	case MODULE_CMD_AUTOUNLOAD:
		return EBUSY;
	default:
		return ENOTTY;
	}
}
