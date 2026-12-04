/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: original bounded manual firmware boot experiment, AI-assisted. */
#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/bus.h>
#include <sys/cpu.h>
#include <sys/device.h>
#include <sys/errno.h>
#include <sys/kmem.h>
#include <sys/proc.h>
#include <sys/systm.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/xcall.h>
#include <arm/pic/picvar.h>
#include <dev/acpi/acpivar.h>
#include <dev/acpi/acpi_power.h>
#include <dev/acpi/cixvpu_acpi_boot.h>
#include <dev/acpi/cixvpu_acpi_engine.h>
#include <dev/acpi/cixvpu_acpi_control_private.h>
#include <dev/ic/cixvpu_prepare.h>
#include <dev/ic/cixvpu_retire_private.h>
#include <dev/ic/cixvpu_resources.h>

struct cixvpu_engine {
	device_t dev;
	struct acpi_attach_args aa;
	struct cixvpu_resources resources;
	struct cixvpu_lease *slots[CIXVPU_ENGINE_SESSIONS];
	struct cixvpu_acpi_boot *power_owner;
	struct cixvpu_acpi_runtime_irq *irq;
	uint64_t serial;
};

struct cixvpu_lease {
	struct cixvpu_engine *engine;
	struct cixvpu_acpi_boot *boot;
	struct cixvpu_acpi_runtime_irq *irq;
	cixvpu_runtime_wake wake;
	void *wake_arg;
	unsigned int slot;
	uint64_t generation, irq_generation;
	volatile unsigned int irq_fault;
	int io_error;
	bool quiet, joined, live, stopping, returned, dispatch_pending, switch_requested;
	unsigned int idle_round;
	uint64_t idle_acks, switch_requests, switch_outs, redispatches, refills;
	bool slot_retired, job_published, one_frame_jobs, yield_pending;
};

struct cixvpu_retire_key {
	struct cixvpu_acpi_boot *first, *second;
	bool consumed;
};
static bool cixvpu_boot_authorize_retirement(struct cixvpu_retire_key *,
    const struct cixvpu_prepared *, const struct cixvpu_prepared *, bool);

struct cixvpu_acpi_boot {
	struct cixvpu_retire_key retire_key;
	struct cixvpu_lease *runtime;
	device_t dev;
	struct acpi_attach_args aa;
	struct cixvpu_resources resources;
	struct cixvpu_acpi_control control;
	const struct cixvpu_acpi_boot *first;
	bool next_attempted, reopen_attempted, reopened;
	const struct cixvpu_acpi_boot *previous_generation;
	struct cixvpu_prepared *prepared;
	ACPI_HANDLE cores[4], powers[4];
	void *irq_cookie;
	uint32_t root_control, previous_root, initial_root[2], initial_sched, start_enable;
	volatile unsigned int irq_ready, irq_masked, irq_seen, irq_unexpected;
	bool rpc_enabled, frame_enabled;
	uint8_t *frame_result;
	struct sysctllog *frame_log;
	uint8_t frame_status[96];
	volatile unsigned int frame_frozen;
	struct cixvpu_boot_report report;
};

static volatile unsigned int cixvpu_frame_claimed;

static int
cixvpu_frame_parent(SYSCTLFN_ARGS)
{
	struct sysctlnode request, children[2];
	int error;

	if (name == NULL || namelen != 1 || rnode == NULL)
		return EINVAL;
	if (name[0] == CTL_QUERY) {
		unsigned int i;

		/* Copy one request; a second user read could change its version. */
		if (newp == NULL || newlen != sizeof(request))
			return EINVAL;
		error = sysctl_copyin(l, newp, &request, sizeof(request));
		if (error != 0)
			return error;
		if (SYSCTL_VERS(request.sysctl_flags) != SYSCTL_VERSION)
			return EINVAL;
		/* libc discovery uses zero. Do not enter native versioned-query. */
		if (request.sysctl_ver != 0)
			return ENOTSUP;

		if (rnode->sysctl_clen > __arraycount(children) ||
		    (rnode->sysctl_clen != 0 && rnode->sysctl_child == NULL))
			return EIO;
		/* An overlay could replace this sanitized list with foreign nodes. */
		if (l != NULL && l->l_proc->p_emul->e_sysctlovly != NULL)
			return ENOTSUP;
		memset(children, 0, sizeof(children));
		for (i = 0; i < rnode->sysctl_clen; i++) {
			const struct sysctlnode *source = &rnode->sysctl_child[i];

			children[i].sysctl_flags = source->sysctl_flags;
			children[i].sysctl_num = source->sysctl_num;
			memcpy(children[i].sysctl_name, source->sysctl_name,
			    sizeof(children[i].sysctl_name));
			children[i].sysctl_ver = source->sysctl_ver;
			children[i].sysctl_size = source->sysctl_size;
		}
		/* Match the native full-record short-buffer rule, never a prefix. */
		for (i = 0; i < rnode->sysctl_clen; i++) {
			if (oldp != NULL && *oldlenp >= (i + 1) * sizeof(children[0])) {
				error = sysctl_copyout(l, &children[i],
				    (uint8_t *)oldp + i * sizeof(children[0]),
				    sizeof(children[0]));
				if (error != 0)
					return error;
			}
		}
		*oldlenp = rnode->sysctl_clen * sizeof(children[0]);
		return 0;

	}
	if (newp != NULL)
		return EPERM;
	if (name[0] == CTL_DESCRIBE)
		return sysctl_describe(SYSCTLFN_CALL(rnode));
	return EINVAL;

}

static int
cixvpu_frame_lookup(bool status, SYSCTLFN_ARGS)
{
	struct sysctlnode node;
	const struct cixvpu_acpi_boot *b;

	if (newp != NULL)
		return EPERM;
	if (namelen != 0 || rnode == NULL || rnode->sysctl_data == NULL)
		return EINVAL;
	b = rnode->sysctl_data;
	if (atomic_load_acquire(&b->frame_frozen) == 0)
		return EAGAIN;
	if (!status && b->report.frame_output_bytes == 0)
		return ENODATA;
	node = *rnode;
	node.sysctl_data = status ? __UNCONST(b->frame_status) : b->frame_result;
	node.sysctl_size = status ? sizeof(b->frame_status) :
	    b->report.frame_output_bytes;
	return sysctl_lookup(SYSCTLFN_CALL(&node));
}

static int
cixvpu_frame_bytes(SYSCTLFN_ARGS)
{

	return cixvpu_frame_lookup(false, SYSCTLFN_CALL(rnode));
}

static int
cixvpu_frame_status(SYSCTLFN_ARGS)
{

	return cixvpu_frame_lookup(true, SYSCTLFN_CALL(rnode));
}

static int
cixvpu_frame_register(struct cixvpu_acpi_boot *b, const char *name)
{
	const struct sysctlnode *parent = NULL;
	int error;

	error = sysctl_createv(&b->frame_log, 0, NULL, &parent,
	    CTLFLAG_READONLY | CTLFLAG_PRIVATE, CTLTYPE_NODE, name,
	    SYSCTL_DESCR("Closed CIX VPU frame trial"), cixvpu_frame_parent,
	    0, NULL, 0, CTL_HW, CTL_CREATE, CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&b->frame_log, 0, &parent, NULL,
		    CTLFLAG_READONLY, CTLTYPE_STRUCT, "hevc_frame",
		    SYSCTL_DESCR("Immutable host copy; inspect frame_status first"),
		    cixvpu_frame_bytes, 0, b, CIXVPU_BOOT_FRAME_BYTES,
		    CTL_CREATE, CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&b->frame_log, 0, &parent, NULL,
		    CTLFLAG_READONLY, CTLTYPE_STRUCT, "frame_status",
		    SYSCTL_DESCR("Version1, twenty-four LE32 numeric words"),
		    cixvpu_frame_status, 0, b, sizeof(b->frame_status),
		    CTL_CREATE, CTL_EOL);
	return error;
}

static void
cixvpu_frame_freeze(struct cixvpu_acpi_boot *b)
{
	const struct cixvpu_boot_report *r = &b->report;
	const uint32_t words[24] = {
		1, 96, (uint32_t)r->error, (uint32_t)r->cleanup_error,
		(uint32_t)r->last_stage, r->frame_action, r->frame_option,
		r->frame_complete ? 1 : 0, r->frame_output_bytes, r->frame_output_returns,
		r->frame_input_flags, r->frame_output_flags,
		r->frame_visits, r->frame_messages, r->frame_received_bytes,
		r->frame_publications, r->frame_notifications,
		r->rpc_commits, r->rpc_notifications,
		atomic_load_acquire(&b->irq_seen), atomic_load_acquire(&b->irq_unexpected),
		r->rpc_state, r->rpc_callid, r->rpc_size
	};
	unsigned int i;

	if (!b->frame_enabled)
		return;
	for (i = 0; i < __arraycount(words); i++) {
		b->frame_status[4 * i] = (uint8_t)words[i];
		b->frame_status[4 * i + 1] = (uint8_t)(words[i] >> 8);
		b->frame_status[4 * i + 2] = (uint8_t)(words[i] >> 16);
		b->frame_status[4 * i + 3] = (uint8_t)(words[i] >> 24);
	}
	atomic_store_release(&b->frame_frozen, 1);
}

static uint64_t
cixvpu_boot_now(void)
{
	struct timeval now;

	getmicrouptime(&now);
	return (uint64_t)now.tv_sec * 1000000 + (uint64_t)now.tv_usec;
}

static void
cixvpu_boot_mask(struct cixvpu_acpi_boot *b)
{

	if (b->irq_cookie != NULL && atomic_cas_uint(&b->irq_masked, 0, 1) == 0)
		intr_mask(b->irq_cookie);
}

static unsigned int
cixvpu_boot_slot(const struct cixvpu_acpi_boot *b)
{
	return b->runtime != NULL ? b->runtime->slot : 0;
}

static bool
cixvpu_boot_core_valid(const struct cixvpu_acpi_boot *b, unsigned int core)
{
	/* Each active runtime lease runs on its own physical core. */
	return core == cixvpu_boot_slot(b);
}

static uint32_t
cixvpu_slot_irq(const struct cixvpu_acpi_boot *b, uint32_t pending)
{
	return b->runtime != NULL ? pending & (1U << cixvpu_boot_slot(b)) : pending;
}

static const struct cixvpu_acpi_control *
cixvpu_boot_hardware(const struct cixvpu_acpi_boot *b)
{
	if (b->runtime != NULL && b->runtime->engine->power_owner != NULL)
		return &b->runtime->engine->power_owner->control;
	return b->first != NULL ? &b->first->control : &b->control;
}

static int
cixvpu_boot_interrupt(void *arg)
{
	struct cixvpu_acpi_boot *b = arg;
	const struct cixvpu_acpi_control *c = cixvpu_boot_hardware(b);
	uint32_t pending;

	if (atomic_load_acquire(&b->irq_ready) == 0)
		return 0;
	pending = bus_space_read_4(c->bst, c->bsh, 0x18);
	if (pending == 0)
		return 0;
	if ((pending & 1) != 0) {
		bus_space_write_4(c->bst, c->bsh, 0x21c, 0);
		bus_space_barrier(c->bst, c->bsh, 0x21c, 4,
		    BUS_SPACE_BARRIER_READ | BUS_SPACE_BARRIER_WRITE);
		atomic_or_uint(&b->irq_seen, 1);
	}
	if ((pending & ~1U) != 0) {
		atomic_or_uint(&b->irq_unexpected, pending & ~1U);
		cixvpu_boot_mask(b);
	}
	return 1;
}

static uint32_t
cixvpu_boot_read(struct cixvpu_acpi_boot *b, bool rcsu, bus_size_t offset)
{
	const struct cixvpu_acpi_control *c = cixvpu_boot_hardware(b);

	return bus_space_read_4(c->bst, rcsu ? c->profile_bsh : c->bsh, offset);
}

static void
cixvpu_boot_write(struct cixvpu_acpi_boot *b, bool rcsu, bus_size_t offset,
    uint32_t value)
{
	const struct cixvpu_acpi_control *c = cixvpu_boot_hardware(b);

	b->report.last_offset = offset;
	b->report.last_value = value;
	bus_space_write_4(c->bst, rcsu ? c->profile_bsh : c->bsh, offset, value);
	bus_space_barrier(c->bst, rcsu ? c->profile_bsh : c->bsh, offset, 4,
	    BUS_SPACE_BARRIER_READ | BUS_SPACE_BARRIER_WRITE);
}

/* Global idle checks enumerate all banks explicitly. Ordinary register
 * operations always address the bank assigned to the firmware session. */
static uint32_t
cixvpu_slot_read(struct cixvpu_acpi_boot *b, bus_size_t reg)
{
	return cixvpu_boot_read(b, false, 0x200 + 0x40 * cixvpu_boot_slot(b) + reg);
}

static void
cixvpu_slot_write(struct cixvpu_acpi_boot *b, bus_size_t reg, uint32_t value)
{
	cixvpu_boot_write(b, false, 0x200 + 0x40 * cixvpu_boot_slot(b) + reg, value);
}

/* This is an owned literal profile, not global firmware exclusion. */
static int
cixvpu_boot_idle(struct cixvpu_acpi_boot *b)
{
	const struct cixvpu_acpi_control *c = cixvpu_boot_hardware(b);
	uint32_t queue;
	unsigned int i;

	if (!c->mapped || !c->profile_mapped || c->span < 0x240 ||
	    c->profile_span < 0x30c || c->profile.usable_core_mask != 0xf)
		return ENOTSUP;
	if ((cixvpu_boot_read(b, false, 4) & ~1U) != 0 ||
	    (cixvpu_boot_read(b, false, 0x10) & 0xffff) != 0xffff ||
	    cixvpu_boot_read(b, false, 0x18) != 0 ||
	    cixvpu_boot_read(b, false, 0x20c) != 0 ||
	    cixvpu_boot_read(b, false, 0x214) != 0 ||
	    cixvpu_boot_read(b, false, 0x218) != 0)
		return EBUSY;
	queue = cixvpu_boot_read(b, false, 0x14);
	for (i = 0; i < 4; i++)
		if (((queue >> (i * 8)) & 0xf) != 0xf)
			return EBUSY;
	return 0;
}

static int
cixvpu_boot_terminate(struct cixvpu_acpi_boot *b)
{
	uint64_t start = cixvpu_boot_now();
	unsigned int i;

	for (i = 0; i < 10001; i++) {
		uint64_t now;

		b->report.terminate_reads++;
		if (cixvpu_slot_read(b, 0x18) == 0)
			return 0;
		now = cixvpu_boot_now();
		if (now < start)
			return EIO;
		if (now - start >= 100000)
			return ETIMEDOUT;
		if (i != 10000)
			delay(10);
	}
	return ETIMEDOUT;
}

static void
cixvpu_engine_wake(void *arg, uint64_t irq_generation, int error)
{
	struct cixvpu_lease *lease = arg;
	if (irq_generation != lease->irq_generation || error != 0)
		atomic_store_release(&lease->irq_fault, 1);
	lease->wake(lease->wake_arg, lease->generation,
	    atomic_load_acquire(&lease->irq_fault) != 0 ? EIO : 0);
}

static int
cixvpu_boot_doorbell(struct cixvpu_acpi_boot *b)
{
	struct cixvpu_lease *lease = b->runtime;
	if (lease != NULL)
		return cixvpu_runtime_irq_notify(lease->irq, lease->slot, lease->irq_generation);
	cixvpu_slot_write(b, 0x20, 1);
	return 0;
}

/* Observe this device's unprogrammed slot before and after the startup reset.
 * Keep the MMU word private; UART exposes only equality results. */
static uint32_t
cixvpu_boot_record_start(struct cixvpu_acpi_boot *b, unsigned int index)
{
	struct cixvpu_start_sample *s = &b->report.restart_samples[index];
	uint32_t root = cixvpu_slot_read(b, 0x04);
	const struct cixvpu_acpi_boot *reference = b->reopened ? b->previous_generation : b->first;

	s->enable = cixvpu_boot_read(b, false, 4);
	s->alloc = cixvpu_slot_read(b, 0x0c);
	s->nprot = cixvpu_slot_read(b, 0x08);
	s->sched = cixvpu_slot_read(b, 0x14);
	s->term = cixvpu_slot_read(b, 0x18);
	s->cores = cixvpu_boot_read(b, false, 0x10);
	s->jobs = cixvpu_boot_read(b, false, 0x14);
	s->irq = cixvpu_boot_read(b, false, 0x18);
	s->root_zero = root == 0;
	if (reference != NULL) {
		s->root_prior = b->first != NULL && root == reference->root_control;
		s->root_initial = root == reference->initial_root[index];
	} else {
		b->initial_root[index] = root;
		if (index == 0)
			b->initial_sched = s->sched;
	}
	b->report.restart_samples_valid |= 1U << index;
	return root;
}

static int
cixvpu_boot_other_slots_free(struct cixvpu_acpi_boot *b)
{
	const struct cixvpu_acpi_control *c = cixvpu_boot_hardware(b);

	if (c->report.nlsid != 4 || c->span < 0x2dc)
		return ENOTSUP;
	for (unsigned int slot = 1; slot < 4; slot++) {
		bus_size_t offset = 0x200 + 0x40 * slot;
		if (cixvpu_boot_read(b, false, offset + 0xc) != 0 ||
		    cixvpu_boot_read(b, false, offset + 0x14) != 0 ||
		    cixvpu_boot_read(b, false, offset + 0x18) != 0)
			return EBUSY;
	}
	return 0;
}

static bool
cixvpu_boot_fresh(const struct cixvpu_acpi_boot *b)
{
	return b->reopened || b->runtime != NULL;
}

static int cixvpu_boot_all_slots_free(struct cixvpu_acpi_boot *);
static bool cixvpu_boot_new_allocation(struct cixvpu_acpi_boot *, unsigned int);
static int
cixvpu_boot_setup(struct cixvpu_acpi_boot *b)
{
	unsigned int i;
	uint32_t value;
	int error;

	error = cixvpu_boot_fresh(b) ? cixvpu_boot_all_slots_free(b) : cixvpu_boot_idle(b);
	if (error != 0)
		return error;
	value = cixvpu_boot_read(b, true, 0x21c);
	cixvpu_boot_write(b, true, 0x21c, value | 1);
	b->report.stage = CIXVPU_BOOT_REPAIR;
	for (i = 0; i < 4; i++) {
		ACPI_STATUS rv;

		b->report.core_attempted |= 1U << i;
		rv = acpi_power_res(b->powers[i], b->cores[i], true);
		b->report.core_status[i] = rv;
		if (ACPI_FAILURE(rv))
			return EIO;
	}
	/* Advisory: cached ON can skip _ON and AML can return after timeout. */
	b->report.repair_pass = cixvpu_boot_read(b, true, 0x10);
	b->report.repair_enable = cixvpu_boot_read(b, true, 0x14);
	b->report.repair_busy = cixvpu_boot_read(b, true, 0x18);
	value = cixvpu_boot_read(b, true, 0x300);
	value = (value & 0x0fffffffU) |
	    ((~b->control.profile.usable_core_mask & 0xfU) << 28);
	cixvpu_boot_write(b, true, 0x300, value);
	cixvpu_boot_write(b, false, 0x50, 1);
	cixvpu_boot_write(b, false, 0x24, 0);
	cixvpu_boot_write(b, false, 0x44, 2);
	b->report.stage = CIXVPU_BOOT_SETUP;
	if (cixvpu_boot_fresh(b)) {
		if ((error = cixvpu_boot_all_slots_free(b)) != 0)
			return error;
		b->start_enable = cixvpu_boot_read(b, false, 4);
		if (b->start_enable > 1)
			return EBUSY;
	}
	cixvpu_slot_write(b, 0x0c, 1);
	if (cixvpu_boot_fresh(b)) {
		if (!cixvpu_boot_new_allocation(b, 0))
			return EBUSY;
	} else if (device_cfdata(b->dev)->cf_flags >= CIXVPU_BOOT_FRAME_PAIR_FLAGS)
		(void)cixvpu_boot_record_start(b, 0);
	if (!cixvpu_boot_fresh(b) || b->report.restart_samples[0].term == 0)
		cixvpu_slot_write(b, 0x18, 1);
	if ((error = cixvpu_boot_terminate(b)) != 0)
		return error;
	if (cixvpu_boot_fresh(b)) {
		if (!cixvpu_boot_new_allocation(b, 1))
			return EBUSY;
	} else if (device_cfdata(b->dev)->cf_flags >= CIXVPU_BOOT_FRAME_PAIR_FLAGS)
		(void)cixvpu_boot_record_start(b, 1);
	cixvpu_slot_write(b, 0x00, 0x1fe);
	return 0;
}

static bool cixvpu_frame_slots_idle(uint32_t, uint32_t, uint32_t);

/* In an experiment without a runtime lease the whole block is exclusive.
 * With two clients only lease-owned one-core jobs may appear. Check each
 * nibble before modifying the shared queue with scheduling paused. */
static bool
cixvpu_shared_session(const struct cixvpu_acpi_boot *b)
{
	if (b->runtime == NULL)
		return false;
	return b->runtime->slot != 0 || b->runtime->engine->slots[1] != NULL;
}

static unsigned int
cixvpu_session_mask(const struct cixvpu_acpi_boot *b)
{
	const struct cixvpu_engine *engine = b->runtime->engine;
	unsigned int mask = 0;
	for (unsigned int i = 0; i < CIXVPU_ENGINE_SESSIONS; i++) {
		const struct cixvpu_lease *lease = engine->slots[i];
		if (lease != NULL && !lease->joined)
			mask |= 1U << i;
	}
	return mask;
}

struct cixvpu_slot_activity {
	uint32_t jobs, cores;
};

static bool
cixvpu_session_activity(const struct cixvpu_acpi_boot *b, uint32_t cores,
    uint32_t queue, struct cixvpu_slot_activity *activity)
{
	const unsigned int mask = cixvpu_session_mask(b);
	uint32_t jobs_seen = 0, cores_seen = 0;
	for (unsigned int i = 0; i < 4; i++) {
		unsigned int job = (queue >> (8 * i)) & 0xff;
		unsigned int slot = job & 0xf;
		if (slot != 0xf) {
			if (job != slot || ((mask & ~jobs_seen) & (1U << slot)) == 0)
				return false;
			jobs_seen |= 1U << slot;
		}
		slot = (cores >> (4 * i)) & 0xf;
		if (slot != 0xf) {
			if (((mask & ~cores_seen) & (1U << slot)) == 0)
				return false;
			cores_seen |= 1U << slot;
		}
	}
	activity->jobs = jobs_seen;
	activity->cores = cores_seen;
	return true;
}

static bool
cixvpu_runtime_slot_idle(const struct cixvpu_acpi_boot *b, uint32_t cores,
    uint32_t jobs, uint32_t pending)
{
	if (!cixvpu_shared_session(b))
		return cixvpu_frame_slots_idle(cores, jobs, pending);
	struct cixvpu_slot_activity activity;
	const uint32_t bit = 1U << cixvpu_boot_slot(b);
	return (pending & ~cixvpu_session_mask(b)) == 0 &&
	    cixvpu_session_activity(b, cores, jobs, &activity) &&
	    ((activity.jobs | activity.cores | pending) & bit) == 0;
}

/* The hardware lock serializes software callers. Pause the scheduler across
 * the register RMW so that a peer's job cannot be dequeued in between. */
static int
cixvpu_shared_queue(struct cixvpu_acpi_boot *b, bool remove)
{
	const unsigned int slot = cixvpu_boot_slot(b);
	const uint32_t bit = 1U << slot;
	struct cixvpu_slot_activity activity;
	uint32_t queue, changed;
	int error = EBUSY;

	if (cixvpu_boot_read(b, false, 4) != 1)
		return EBUSY;
	cixvpu_boot_write(b, false, 4, 0);
	if (cixvpu_boot_read(b, false, 4) != 0 ||
	    cixvpu_slot_read(b, 0x0c) != 1 || cixvpu_slot_read(b, 0x08) != 1 ||
	    cixvpu_slot_read(b, 0x14) != 1 ||
	    cixvpu_slot_read(b, 0x04) != b->root_control)
		goto out;
	queue = cixvpu_boot_read(b, false, 0x14);
	if (!cixvpu_session_activity(b, cixvpu_boot_read(b, false, 0x10),
	    queue, &activity))
		goto out;
	changed = queue;
	if (remove && (activity.jobs & bit) != 0) {
		/* Pack the remaining jobs in the same order. Hardware expects
		 * invalid entries after, never between, runnable entries. */
		changed = 0x0f0f0f0f;
		unsigned int shift = 0;
		for (unsigned int i = 0; i < 4; i++) {
			unsigned int job = (queue >> (8 * i)) & 0xff;
			if ((job & 0xf) == 0xf || (job & 0xf) == slot)
				continue;
			changed = (changed & ~(0xffU << shift)) | (job << shift);
			shift += 8;
		}
	} else if (!remove && (activity.jobs & bit) == 0) {
		for (unsigned int i = 0; i < 4; i++) {
			unsigned int shift = 8 * i;
			if (((queue >> shift) & 0xf) == 0xf) {
				changed = (queue & ~(0xffU << shift)) | (slot << shift);
				break;
			}
		}
		if (changed == queue)
			goto out;
	}
	if (changed != queue) {
		cixvpu_boot_write(b, false, 0x14, changed);
		if (cixvpu_boot_read(b, false, 0x14) != changed)
			goto out;
	}
	error = 0;
out:
	cixvpu_boot_write(b, false, 4, 1);
	if (cixvpu_boot_read(b, false, 4) != 1)
		return EBUSY;
	return error;
}

static bool
cixvpu_slot_idle_now(struct cixvpu_acpi_boot *b)
{
	return cixvpu_runtime_slot_idle(b, cixvpu_boot_read(b, false, 0x10),
	    cixvpu_boot_read(b, false, 0x14), cixvpu_boot_read(b, false, 0x18));
}

/* Additional leases share power, reset and IRQ. Only their own unused bank
 * is allocated and terminated before installing the new MMU root. */
static int
cixvpu_boot_setup_peer(struct cixvpu_acpi_boot *b)
{
	const struct cixvpu_acpi_control *c = cixvpu_boot_hardware(b);
	b->report.stage = CIXVPU_BOOT_SETUP;
	if (b->runtime == NULL || b->runtime->slot >= CIXVPU_ENGINE_SESSIONS ||
	    c->report.nlsid != 4 || c->span < 0x300 ||
	    cixvpu_boot_read(b, false, 4) != 1 || !cixvpu_slot_idle_now(b) ||
	    cixvpu_slot_read(b, 0x0c) != 0 || cixvpu_slot_read(b, 0x14) != 0 ||
	    cixvpu_slot_read(b, 0x18) != 0)
		return EBUSY;
	b->start_enable = 1;
	cixvpu_slot_write(b, 0x0c, 1);
	if (cixvpu_slot_read(b, 0x0c) != 1 || cixvpu_slot_read(b, 0x08) != 1 ||
	    !cixvpu_slot_idle_now(b))
		return EBUSY;
	cixvpu_slot_write(b, 0x18, 1);
	int error = cixvpu_boot_terminate(b);
	if (error != 0)
		return error;
	if (cixvpu_slot_read(b, 0x0c) != 1 || cixvpu_slot_read(b, 0x08) != 1 ||
	    cixvpu_slot_read(b, 0x14) != 0 || !cixvpu_slot_idle_now(b))
		return EBUSY;
	b->previous_root = cixvpu_slot_read(b, 0x04);
	/* One physical core per stream. The low byte excludes all other cores. */
	cixvpu_slot_write(b, 0, 0x100 | (0xffU & ~(1U << b->runtime->slot)));
	return 0;
}

/* Inspect the entire slot without changing global scheduling or its root. */
static bool
cixvpu_boot_next_slot(struct cixvpu_acpi_boot *b, uint32_t root,
    uint32_t sched, uint32_t enable)
{
	return (cixvpu_shared_session(b) || !cixvpu_boot_fresh(b) ||
	    cixvpu_boot_other_slots_free(b) == 0) &&
	    cixvpu_boot_read(b, false, 4) == enable &&
	    cixvpu_slot_read(b, 0x0c) == 1 &&
	    cixvpu_slot_read(b, 0x08) == 1 &&
	    cixvpu_slot_read(b, 0x14) == sched &&
	    cixvpu_slot_read(b, 0x18) == 0 &&
	    cixvpu_slot_read(b, 0x04) == root &&
	    cixvpu_slot_idle_now(b);
}

static bool
cixvpu_boot_new_allocation(struct cixvpu_acpi_boot *b, unsigned int index)
{
	const struct cixvpu_start_sample *s = &b->report.restart_samples[index];
	const struct cixvpu_acpi_boot *first = cixvpu_boot_fresh(b) ? b->previous_generation : b->first;
	uint32_t root = cixvpu_boot_record_start(b, index);
	bool cold = first != NULL && (first->report.restart_samples_valid & (1U << index)) != 0;
	/* An unprogrammed reset MMU word may contain attributes/permissions
	 * without a physical address or access permission. */
	bool empty = s->root_zero || (cold && s->root_initial && (root & 0x3fffffffU) == 0);

	if ((cixvpu_boot_fresh(b) && cixvpu_boot_other_slots_free(b) != 0) ||
	    s->enable != (cixvpu_boot_fresh(b) ? b->start_enable : 1) || s->alloc != 1 || s->nprot != 1 || s->term > 1 ||
	    (index != 0 && s->term != 0) || !cixvpu_frame_slots_idle(s->cores, s->jobs, s->irq))
		return false;
	if (index == 0) {
		/* A new slot may inherit the hardware's initial SCHED bit.
		 * TERMINATE is safe here only with no queued or running work. */
		if ((!empty && !s->root_prior) || (s->sched != 0 &&
		    !(cold && first->initial_sched == 1 && s->sched == 1)))
			return false;
	} else if (s->sched != 0 || (!empty && (cixvpu_boot_fresh(b) || root != b->previous_root))) {
		return false;
	}
	b->previous_root = root;
	return true;
}

static int
cixvpu_boot_queue_next(struct cixvpu_acpi_boot *b)
{
	uint32_t queue, enable = cixvpu_boot_fresh(b) ? b->start_enable : 1;
	int error = EBUSY;

	if (cixvpu_shared_session(b))
		return cixvpu_shared_queue(b, false);
	if (!cixvpu_boot_next_slot(b, b->root_control, 1, enable))
		return EBUSY;
	if (enable != 0)
		cixvpu_boot_write(b, false, 4, 0);
	if (cixvpu_boot_next_slot(b, b->root_control, 1, 0)) {
		queue = cixvpu_boot_read(b, false, 0x14);
		if ((queue & 0x0f0f0f0f) == 0x0f0f0f0f) {
			queue &= ~0xffU;
			cixvpu_boot_write(b, false, 0x14, queue);
			if (cixvpu_boot_read(b, false, 0x14) == queue)
				error = 0;
		}
	}
	/* A stopped scheduler stays stopped if C could not admit its own job. */
	if (error != 0 && enable == 0)
		return error;
	cixvpu_boot_write(b, false, 4, 1);
	if (cixvpu_boot_read(b, false, 4) != 1)
		return EBUSY;
	return error;
}

static int
cixvpu_boot_start(struct cixvpu_acpi_boot *b, uint32_t root)
{
	uint32_t queue, enable = cixvpu_boot_fresh(b) ? b->start_enable : 1;
	bool checked = b->first != NULL || cixvpu_boot_fresh(b);
	unsigned int i;

	if (checked && !cixvpu_boot_next_slot(b, b->previous_root, 0, enable))
		return EBUSY;
	b->root_control = root;
	cixvpu_slot_write(b, 0x04, root);
	if (checked && !cixvpu_boot_next_slot(b, root, 0, enable))
		return EBUSY;
	cixvpu_slot_write(b, 0x10, 0);
	cixvpu_slot_write(b, 0x30, 0x33);
	cixvpu_slot_write(b, 0x34, 0x22);
	cixvpu_slot_write(b, 0x38, 0x33);
	cixvpu_slot_write(b, 0x3c, 0x33);
	cixvpu_slot_write(b, 0x1c, 0);
	if (b->runtime != NULL) {
		struct cixvpu_lease *lease = b->runtime;
		int error = cixvpu_runtime_irq_bind(lease->irq, lease->slot, root,
		    cixvpu_engine_wake, lease, &lease->irq_generation);
		if (error != 0)
			return error;
	}
	int error = cixvpu_boot_doorbell(b);
	if (error != 0)
		return error;
	cixvpu_slot_write(b, 0x14, 1);
	if (checked)
		return cixvpu_boot_queue_next(b);
	cixvpu_boot_write(b, false, 4, 0);
	queue = cixvpu_boot_read(b, false, 0x14);
	for (i = 0; i < 4; i++) {
		if (((queue >> (i * 8)) & 0xf) == 0xf) {
			queue &= ~(0xffU << (i * 8)); /* LSID0, one core. */
			cixvpu_boot_write(b, false, 0x14, queue);
			cixvpu_boot_write(b, false, 4, 1);
			return 0;
		}
	}
	return EBUSY;
}

static void
cixvpu_boot_observe_rpc(struct cixvpu_acpi_boot *b)
{
	struct cixvpu_boot_rpc_header header = { 0 };

	b->report.rpc_header_error = cixvpu_prepared_boot_rpc_header(b->prepared,
	    &header);
	b->report.rpc_header_valid = header.valid;
	b->report.rpc_state = header.state;
	b->report.rpc_callid = header.callid;
	b->report.rpc_size = header.size;
	b->report.rpc_alloc_valid = header.alloc_valid;
	b->report.rpc_alloc_size = header.alloc_size;
	b->report.rpc_alloc_max_size = header.alloc_max_size;
	b->report.rpc_alloc_region = header.alloc_region;
	b->report.rpc_alloc_log2_alignment = header.alloc_log2_alignment;
	b->report.rpc_resize_valid = header.resize_valid;
	b->report.rpc_resize_address = header.resize_address;
	b->report.rpc_resize_new_size = header.resize_new_size;
}

static bool
cixvpu_boot_bootstrap_complete(const struct cixvpu_acpi_boot *b)
{
	const struct cixvpu_boot_report *r = &b->report;

	return r->switched_in && r->pong && (!b->frame_enabled ||
	    (r->rpc_alloc_replied && r->rpc_resize_replied &&
	    r->rpc_second_alloc_replied));
}

static int
cixvpu_boot_receive(struct cixvpu_acpi_boot *b)
{
	struct cixvpu_boot_reply reply;
	uint64_t start = cixvpu_boot_now();
	unsigned int visit, i;

	b->report.stage = CIXVPU_BOOT_RECEIVE;
	for (visit = 0; visit < 1001; visit++) {
		unsigned int bytes = 0;
		uint64_t now;

		b->report.visits++;
		if (b->first != NULL)
			(void)cixvpu_boot_interrupt(b);
		if (atomic_load_acquire(&b->irq_unexpected) != 0 ||
		    (b->runtime != NULL && atomic_load_acquire(&b->runtime->irq_fault) != 0))
			return EIO;
		for (i = 0; i < 16 && bytes < 4096; i++) {
			int error;

			if (b->rpc_enabled) {
				enum cixvpu_boot_rpc_result result;

				error = cixvpu_prepared_boot_rpc_step(b->prepared,
				    &result);
				cixvpu_boot_observe_rpc(b);
				if (error == EAGAIN)
					break;
				if (error != 0)
					return error;
				if (result == CIXVPU_BOOT_RPC_ALLOC_REPLIED ||
				    result == CIXVPU_BOOT_RPC_DEBUG_REPLIED ||
				    result == CIXVPU_BOOT_RPC_RESIZE_REPLIED ||
				    result == CIXVPU_BOOT_RPC_SECOND_ALLOC_REPLIED) {
					/* The closed step has already committed RETURN. */
					b->report.rpc_commits++;
					if (result == CIXVPU_BOOT_RPC_ALLOC_REPLIED)
						b->report.rpc_alloc_replied = true;
					if (result == CIXVPU_BOOT_RPC_RESIZE_REPLIED)
						b->report.rpc_resize_replied = true;
					if (result == CIXVPU_BOOT_RPC_SECOND_ALLOC_REPLIED)
						b->report.rpc_second_alloc_replied = true;
					if (b->report.rpc_commits > 19)
						return EPROTO;
					if (atomic_load_acquire(&b->irq_unexpected) != 0)
						return EIO;
					if ((error = cixvpu_boot_doorbell(b)) != 0)
						return error;
					b->report.rpc_notifications++;
					if (atomic_load_acquire(&b->irq_unexpected) != 0)
						return EIO;
					if (cixvpu_boot_bootstrap_complete(b))
						return 0;
					continue;
				}
				if (result != CIXVPU_BOOT_RPC_IDLE &&
				    result != CIXVPU_BOOT_RPC_PENDING)
					return EPROTO;
				error = cixvpu_prepared_boot_receive_rpc(b->prepared,
				    &reply);
			} else {
				error = cixvpu_prepared_boot_receive(b->prepared, &reply);
			}

			cixvpu_boot_observe_rpc(b);
			if (error == EAGAIN)
				break;
			if (error != 0)
				return error;
			b->report.messages++;
			if (reply.code == 2001 && cixvpu_boot_core_valid(b, reply.core)) {
				b->report.switched_in = true;
				bytes += 8;
			} else if (reply.code == 2009) {
				b->report.pong = true;
				bytes += 4;
			} else {
				return EPROTO;
			}
			if (cixvpu_boot_bootstrap_complete(b))
				return 0;
		}
		now = cixvpu_boot_now();
		if (now < start)
			return EIO;
		if (now - start >= 1000000)
			return ETIMEDOUT;
		if (visit != 1000)
			delay(1000);
	}
	return ETIMEDOUT;
}

/* Call only before exposure, or after verified normal shutdown of both owners. */
static int
cixvpu_boot_release_controls(struct cixvpu_acpi_boot *b)
{
	ACPI_STATUS rv;
	int error, i;

	/* A failed reset must still leave our terminal IRQ disabled. */
	cixvpu_boot_mask(b);
	atomic_store_release(&b->irq_ready, 0);
	if (b->control.started) {
		if ((error = cixvpu_control_assert_stop(&b->control)) != 0)
			return error;
	}
	if (b->irq_cookie != NULL) {
		intr_disestablish(b->irq_cookie);
		b->irq_cookie = NULL;
	}
	if (b->control.started) {
		if ((error = cixvpu_control_clock_stop(&b->control)) != 0)
			return error;
	}
	for (i = 3; i >= 0; i--) {
		if ((b->report.core_attempted & (1U << i)) == 0 ||
		    (b->report.core_released & (1U << i)) != 0)
			continue;
		rv = acpi_power_res(b->powers[i], b->cores[i], false);
		b->report.core_cleanup[i] = rv;
		if (ACPI_FAILURE(rv))
			return EIO;
		b->report.core_released |= 1U << i;
	}
	if (b->control.started) {
		error = cixvpu_acpi_control_cleanup(&b->control);
		if (error != 0)
			return error;
	}
	return 0;
}

static int
cixvpu_boot_unwind(struct cixvpu_acpi_boot *b)
{
	int error;

	if (b->report.exposed)
		return EBUSY;
	error = cixvpu_boot_release_controls(b);
	if (error == 0 && b->prepared != NULL)
		error = cixvpu_prepared_free(&b->prepared);
	return error;
}

static bool
cixvpu_boot_overlap(const struct cixvpu_acpi_boot *b, const void *p,
    size_t size)
{
	uintptr_t base = (uintptr_t)b, address = (uintptr_t)p;

	return address >= base ? address - base < sizeof(*b) :
	    base - address < size;
}

static int
cixvpu_boot_create(device_t dev, const struct acpi_attach_args *aa,
    const struct cixvpu_resources *resources, struct cixvpu_acpi_boot **out,
    bool rpc_enabled)
{
	struct cixvpu_acpi_boot *b;

	if (dev == NULL || aa == NULL || aa->aa_node == NULL ||
	    aa->aa_node->ad_handle == NULL || resources == NULL || out == NULL)
		return EINVAL;
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (*out != NULL)
		return EBUSY;
	b = kmem_zalloc(sizeof(*b), KM_NOSLEEP);
	if (b == NULL)
		return ENOMEM;
	b->dev = dev;
	b->aa = *aa;
	b->resources = *resources;
	b->rpc_enabled = rpc_enabled;
	*out = b;
	return 0;
}

int
cixvpu_acpi_boot_create(device_t dev, const struct acpi_attach_args *aa,
    const struct cixvpu_resources *resources, struct cixvpu_acpi_boot **out)
{

	return cixvpu_boot_create(dev, aa, resources, out, false);
}

int
cixvpu_acpi_boot_create_rpc(device_t dev, const struct acpi_attach_args *aa,
    const struct cixvpu_resources *resources, struct cixvpu_acpi_boot **out)
{

	return cixvpu_boot_create(dev, aa, resources, out, true);
}

int
cixvpu_acpi_boot_create_frame(device_t dev, const struct acpi_attach_args *aa,
    const struct cixvpu_resources *resources, struct cixvpu_acpi_boot **out)
{
	int error;

	error = cixvpu_boot_create(dev, aa, resources, out, true);
	if (error != 0)
		return error;
	if (atomic_cas_uint(&cixvpu_frame_claimed, 0, 1) != 0) {
		kmem_free(*out, sizeof(**out));
		*out = NULL;
		return EBUSY;
	}
	(*out)->frame_result = kmem_zalloc(CIXVPU_BOOT_FRAME_BYTES, KM_NOSLEEP);
	if ((*out)->frame_result == NULL) {
		kmem_free(*out, sizeof(**out));
		*out = NULL;
		atomic_store_release(&cixvpu_frame_claimed, 0);
		return ENOMEM;
	}
	(*out)->frame_enabled = true;
	error = cixvpu_frame_register(*out, device_xname(dev));
	if (error != 0) {
		sysctl_teardown(&(*out)->frame_log);
		kmem_free((*out)->frame_result, CIXVPU_BOOT_FRAME_BYTES);
		kmem_free(*out, sizeof(**out));
		*out = NULL;
		atomic_store_release(&cixvpu_frame_claimed, 0);
	}
	return error;
}

/* Separate fixed one-frame policy. No caller can restart a held attempt. */
static int
cixvpu_frame_guard(struct cixvpu_acpi_boot *b, uint64_t start)
{
	uint64_t now;

	if (b->first != NULL)
		(void)cixvpu_boot_interrupt(b);
	if (atomic_load_acquire(&b->irq_unexpected) != 0 ||
	    (b->runtime != NULL && atomic_load_acquire(&b->runtime->irq_fault) != 0))
		return EIO;
	now = cixvpu_boot_now();
	if (now < start)
		return EIO;
	return now - start >= 5000000 ? ETIMEDOUT : 0;
}

/*
 * The trial exclusively submitted a single one-core job to LSID0. Reject
 * any foreign queue entry or core before touching the global scheduler.
 * An idle scheduler does not establish whether system-bus writes drained.
 */
static bool
cixvpu_frame_local_jobs(uint32_t queue, uint32_t cores)
{
	unsigned int njobs = 0, ncores = 0;

	for (unsigned int i = 0; i < 4; i++) {
		uint32_t job = (queue >> (8 * i)) & 0xff;
		uint32_t core = (cores >> (4 * i)) & 0xf;

		if (job == 0)
			njobs++;
		if (core == 0)
			ncores++;
		if ((job != 0 && (job & 0xf) != 0xf) || (core != 0 && core != 0xf))
			return false;
	}
	return njobs <= 1 && ncores <= 1;
}

static bool
cixvpu_frame_slots_idle(uint32_t cores, uint32_t jobs, uint32_t irq)
{

	return (cores & 0xffff) == 0xffff &&
	    (jobs & 0x0f0f0f0f) == 0x0f0f0f0f && irq == 0;
}

static void
cixvpu_frame_read_gate(struct cixvpu_acpi_boot *b)
{
	struct cixvpu_boot_report *r = &b->report;

	r->gate_alloc = cixvpu_slot_read(b, 0x0c);
	r->gate_nprot = cixvpu_slot_read(b, 0x08);
	r->gate_sched = cixvpu_slot_read(b, 0x14);
	r->gate_root_matches = cixvpu_slot_read(b, 0x04) == b->root_control;
}

static bool
cixvpu_frame_owns_lsid(struct cixvpu_acpi_boot *b)
{
	cixvpu_frame_read_gate(b);
	return b->report.gate_alloc == 1 && b->report.gate_nprot == 1 &&
	    b->report.gate_sched == 1 && b->report.gate_root_matches;
}

/* Wake an already switched-out session for the pending STOP only. */
static int
cixvpu_frame_resume_stop(struct cixvpu_acpi_boot *b, uint64_t start)
{
	struct cixvpu_boot_report *r = &b->report;
	uint32_t queue, cores;
	int error;

	if ((error = cixvpu_frame_guard(b, start)) != 0)
		return error;
	r->resume_attempted = true;
	if (!cixvpu_frame_owns_lsid(b) || cixvpu_boot_read(b, false, 4) != 1)
		return EBUSY;
	if (cixvpu_shared_session(b)) {
		error = cixvpu_shared_queue(b, false);
		if (error == 0)
			r->resume_checked = true;
		return error;
	}
	r->wake_corelsid = cores = cixvpu_boot_read(b, false, 0x10);
	r->wake_jobqueue = queue = cixvpu_boot_read(b, false, 0x14);
	if (!cixvpu_frame_local_jobs(queue, cores))
		return EBUSY;
	if ((cores & 0xffff) != 0xffff)
		return EAGAIN;
	cixvpu_boot_write(b, false, 4, 0);
	r->wake_corelsid = cores = cixvpu_boot_read(b, false, 0x10);
	r->wake_jobqueue = queue = cixvpu_boot_read(b, false, 0x14);
	if (cixvpu_boot_read(b, false, 4) != 0 || !cixvpu_frame_owns_lsid(b) ||
	    !cixvpu_frame_local_jobs(queue, cores)) {
		error = EBUSY;
	} else if ((cores & 0xffff) != 0xffff) {
		error = EBUSY;
	} else if ((queue & 0x0f0f0f0f) == 0x0f0f0f0f) {
		/* All four slots are empty. Slot zero holds our one-core job. */
		queue &= ~0xffU;
		cixvpu_boot_write(b, false, 0x14, queue);
		r->resume_written = true;
		r->wake_jobqueue = cixvpu_boot_read(b, false, 0x14);
		if (r->wake_jobqueue != queue)
			error = EBUSY;
	}
	cixvpu_boot_write(b, false, 4, 1);
	if (cixvpu_boot_read(b, false, 4) != 1)
		return EBUSY;
	if (error != 0)
		return error;
	r->resume_checked = true;
	return cixvpu_frame_guard(b, start);
}

static bool
cixvpu_frame_sample_gate(struct cixvpu_acpi_boot *b)
{
	struct cixvpu_boot_report *r = &b->report;

	cixvpu_frame_read_gate(b);
	r->gate_corelsid = cixvpu_boot_read(b, false, 0x10);
	r->gate_jobqueue = cixvpu_boot_read(b, false, 0x14);
	r->gate_irq = cixvpu_boot_read(b, false, 0x18);
	return r->gate_root_matches && r->gate_alloc == 1 && r->gate_nprot == 1 &&
	    cixvpu_runtime_slot_idle(b, r->gate_corelsid, r->gate_jobqueue, r->gate_irq);
}

/* Close only this LSID. Its allocation and all DMA pages remain held. */
static int
cixvpu_frame_gate(struct cixvpu_acpi_boot *b, uint64_t start)
{
	struct cixvpu_boot_report *r = &b->report;
	int error;

	r->stage = CIXVPU_BOOT_FRAME_GATE;
	if (!cixvpu_frame_sample_gate(b) || r->gate_sched > 1)
		return EBUSY;
	if ((error = cixvpu_frame_guard(b, start)) != 0)
		return error;
	/* TERMINATE can already have disabled scheduling for this LSID. */
	if (r->gate_sched == 1) {
		r->gate_requested = true;
		cixvpu_slot_write(b, 0x14, 0);
	}
	if (!cixvpu_frame_sample_gate(b) || r->gate_sched != 0)
		return EBUSY;
	if ((error = cixvpu_frame_guard(b, start)) != 0)
		return error;
	r->stage = CIXVPU_BOOT_FRAME_GATED;
	return 0;
}

/* Return only the scheduler slot. The old address space stays pinned. */
static int
cixvpu_frame_unmap_lsid(struct cixvpu_acpi_boot *b)
{
	struct cixvpu_boot_report *r = &b->report;

	if (r->stage != CIXVPU_BOOT_FRAME_GATED || !r->term_cleared ||
	    !r->stopped_observed || !r->input_flushed || !r->output_flushed)
		return EPROTO;
	r->stage = CIXVPU_BOOT_FRAME_UNMAP_LSID;
	if (r->final_cursor_error != 0)
		return r->final_cursor_error;
	if (r->final_cursor_read != r->final_cursor_write || r->final_irq != 0 ||
	    !cixvpu_frame_sample_gate(b) || r->gate_sched != 0 ||
	    cixvpu_slot_read(b, 0x18) != 0)
		return EBUSY;
	r->lsid_free_written = true;
	cixvpu_slot_write(b, 0x0c, 0);
	r->free_alloc = cixvpu_slot_read(b, 0x0c);
	r->free_sched = cixvpu_slot_read(b, 0x14);
	r->free_term = cixvpu_slot_read(b, 0x18);
	r->free_cores = cixvpu_boot_read(b, false, 0x10);
	r->free_jobs = cixvpu_boot_read(b, false, 0x14);
	r->free_irq = cixvpu_boot_read(b, false, 0x18);
	if (r->free_alloc != 0 || r->free_sched != 0 || r->free_term != 0 ||
	    !cixvpu_runtime_slot_idle(b, r->free_cores, r->free_jobs, r->free_irq))
		return EBUSY;
	r->stage = CIXVPU_BOOT_FRAME_LSID_FREE;
	return 0;
}

static int
cixvpu_frame_terminate(struct cixvpu_acpi_boot *b, uint64_t start)
{
	struct cixvpu_boot_report *r = &b->report;
	uint32_t queue, cores, enabled;
	int error;

	r->stage = CIXVPU_BOOT_FRAME_TERMINATE;
	if (!cixvpu_frame_owns_lsid(b) ||
	    (!cixvpu_shared_session(b) && !cixvpu_frame_local_jobs(r->stop_jobqueue, r->stop_corelsid)) ||
	    cixvpu_boot_read(b, false, 4) != 1)
		return EBUSY;
	if ((error = cixvpu_frame_guard(b, start)) != 0)
		return error;
	if (cixvpu_shared_session(b)) {
		error = cixvpu_shared_queue(b, true);
	} else {
		cixvpu_boot_write(b, false, 4, 0);
		enabled = cixvpu_boot_read(b, false, 4);
		queue = cixvpu_boot_read(b, false, 0x14);
		cores = cixvpu_boot_read(b, false, 0x10);
		if (enabled != 0 || !cixvpu_frame_owns_lsid(b) ||
		    !cixvpu_frame_local_jobs(queue, cores))
			error = EBUSY;
		else if ((queue & 0x0f0f0f0f) != 0x0f0f0f0f) {
			/* Four invalid job slots, with a zero core-count field. */
			cixvpu_boot_write(b, false, 0x14, 0x0f0f0f0f);
			queue = cixvpu_boot_read(b, false, 0x14);
			if ((queue & 0x0f0f0f0f) != 0x0f0f0f0f)
				error = EBUSY;
		}
		cixvpu_boot_write(b, false, 4, 1);
		if (cixvpu_boot_read(b, false, 4) != 1)
			return EBUSY;
	}
	if (error != 0 || (error = cixvpu_frame_guard(b, start)) != 0)
		return error;
	if (!cixvpu_frame_owns_lsid(b))
		return EBUSY;
	r->term_requested = true;
	cixvpu_slot_write(b, 0x18, 1);
	if ((error = cixvpu_boot_terminate(b)) != 0)
		return error;
	r->term_cleared = true;
	r->term_corelsid = cixvpu_boot_read(b, false, 0x10);
	r->term_jobqueue = cixvpu_boot_read(b, false, 0x14);
	r->term_irq = cixvpu_boot_read(b, false, 0x18);
	if ((error = cixvpu_frame_guard(b, start)) != 0)
		return error;
	if (!cixvpu_runtime_slot_idle(b, r->term_corelsid, r->term_jobqueue, r->term_irq))
		return EBUSY;
	r->stage = CIXVPU_BOOT_FRAME_LSID_IDLE;
	if (device_cfdata(b->dev)->cf_flags >= CIXVPU_BOOT_FRAME_GATE_FLAGS)
		return cixvpu_frame_gate(b, start);
	return 0;
}

/* Called only after a successful commit. No retry of a partial notification. */
static int
cixvpu_frame_notify(struct cixvpu_acpi_boot *b, uint64_t start, bool rpc)
{
	int error;

	error = cixvpu_frame_guard(b, start);
	if (error != 0)
		return error;
	if ((error = cixvpu_boot_doorbell(b)) != 0)
		return error;
	b->report.frame_notifications++;
	if (rpc)
		b->report.rpc_notifications++;
	return cixvpu_frame_guard(b, start);
}

static void
cixvpu_frame_charge(struct cixvpu_acpi_boot *b, unsigned int *visit_bytes,
    unsigned int bytes)
{

	/* The maximum next shape was reserved before its consuming operation. */
	*visit_bytes += bytes;
	b->report.frame_received_bytes += bytes;
}

static int
cixvpu_frame_rpc(struct cixvpu_acpi_boot *b, uint64_t start,
    unsigned int *bytes, bool *progress)
{
	enum cixvpu_boot_rpc_result result;
	bool pending;
	int error;

	/* At a global limit, acquire a fresh read-only gate, never stale cache. */
	if (b->report.frame_publications == 32 ||
	    b->report.frame_received_bytes > 65536 - 1024 || *bytes > 4096 - 1024) {
		error = cixvpu_prepared_queue_rpc_pending(b->prepared, &pending);
		cixvpu_boot_observe_rpc(b);
		if (error != 0 || !pending)
			return error;
		return *bytes > 4096 - 1024 ? EWOULDBLOCK : E2BIG;
	}
	error = cixvpu_prepared_boot_rpc_step(b->prepared, &result);
	cixvpu_boot_observe_rpc(b);
	if (error != 0)
		return error;
	if (result == CIXVPU_BOOT_RPC_IDLE || result == CIXVPU_BOOT_RPC_PENDING)
		return 0;
	if (result != CIXVPU_BOOT_RPC_DEBUG_REPLIED &&
	    result != CIXVPU_BOOT_RPC_ALLOC_REPLIED &&
	    result != CIXVPU_BOOT_RPC_RESIZE_REPLIED &&
	    result != CIXVPU_BOOT_RPC_SECOND_ALLOC_REPLIED &&
	    result != CIXVPU_BOOT_RPC_FRAME_ALLOC_REPLIED &&
	    result != CIXVPU_BOOT_RPC_FRAME_FREE_REPLIED)
		return EPROTO;
	b->report.rpc_commits++;
	b->report.frame_publications++;
	cixvpu_frame_charge(b, bytes, 12 + b->report.rpc_size);
	*progress = true;
	return cixvpu_frame_notify(b, start, true);
}

static int
cixvpu_frame_publish(struct cixvpu_acpi_boot *b, unsigned int action,
    bool idle_ack, bool refill)
{
	struct cixvpu_queue_command command = { CIXVPU_Q_JOB_ONE, 0 };
	struct cixvpu_queue_input_param param;
	static const enum cixvpu_queue_command_kind options[] = {
		CIXVPU_Q_NALU_START_CODES, CIXVPU_Q_HEVC_MAIN,
		CIXVPU_Q_PFRAMES_ZERO, CIXVPU_Q_BFRAMES_ZERO, CIXVPU_Q_FIXED_QP
	};

	if (idle_ack) {
		command.kind = CIXVPU_Q_IDLE_ACK;
	} else if (refill || action == 11) {
		return cixvpu_prepared_queue_submit(b->prepared, CIXVPU_Q_OUTPUT_EMPTY);
	} else if (action == 10) {
		return cixvpu_prepared_queue_submit(b->prepared, CIXVPU_Q_INPUT_ONCE);
	} else if (action == 8 || action == 9) {
		param.kind = action == 8 ? CIXVPU_Q_FRAME_RATE : CIXVPU_Q_RC_OFF;
		param.value = action == 8 ? 30U << 16 : 0;
		return cixvpu_prepared_queue_input_param(b->prepared, &param);
	} else if (action >= 1 && action <= 5) {
		command.kind = options[action - 1];
		command.value = action == 2 ? 13 : action == 5 ? 26 : 0;
	} else if (action == 6 || action == 7) {
		command.kind = action == 6 ? CIXVPU_Q_GO : CIXVPU_Q_PING;
	} else if (action == 12) {
		command.kind = CIXVPU_Q_STOP;
	} else if (action == 13 || action == 14) {
		command.kind = action == 13 ? CIXVPU_Q_INPUT_FLUSH : CIXVPU_Q_OUTPUT_FLUSH;
	} else if (action != 0) {
		return EINVAL;
	}
	return cixvpu_prepared_queue_command(b->prepared, &command);
}

static void
cixvpu_frame_rejection(struct cixvpu_boot_report *r,
    const struct cixvpu_queue_rejection *wire, int error)
{
	r->frame_receive_error = error;
	r->rejected_code = wire->code;
	r->rejected_length = wire->length;
	r->rejected_event = wire->event_code;
	_Static_assert(sizeof(r->rejected_prefix) == sizeof(wire->prefix),
	    "rejection prefix size");
	memcpy(r->rejected_prefix, wire->prefix, sizeof(wire->prefix));
}

static int
cixvpu_frame_event(struct cixvpu_acpi_boot *b,
    const struct cixvpu_queue_event *event, bool *waiting,
    unsigned int *pending,
    bool *idle_ack, unsigned int *size)
{
	const struct cixvpu_command_response *r = &event->response;

	*size = 4;
	switch (event->kind) {
	case CIXVPU_Q_INPUT_AVAILABLE:
		*pending = 1;
		return 0;
	case CIXVPU_Q_OUTPUT_AVAILABLE:
		*pending = 2;
		return 0;
	case CIXVPU_Q_INPUT_FLUSHED:
		if (!b->report.input_flush_sent || b->report.input_flushed)
			return EPROTO;
		b->report.input_flushed = true;
		return 0;
	case CIXVPU_Q_OUTPUT_FLUSHED:
		if (!b->report.output_flush_sent || b->report.output_flushed)
			return EPROTO;
		b->report.output_flushed = true;
		return 0;
	case CIXVPU_Q_PONG:
		return 0;
	case CIXVPU_Q_IDLE:
		/* IDLE can repeat while its acknowledgement waits. */
		b->report.idle_seen++;
		*idle_ack = true;
		return 0;
	case CIXVPU_Q_RESPONSE:
		break;
	default:
		return EPROTO;
	}
	switch (r->kind) {
	case CIXVPU_COMMAND_CONFIRMED:
		*size += r->index_valid ? 4 : 0;
		if (!*waiting || (r->index_valid && r->index != b->report.frame_option))
			return EPROTO;
		*waiting = false;
		return 0;
	case CIXVPU_COMMAND_SWITCH_OUT:
		*size += 12;
		if (!b->report.frame_complete || !cixvpu_boot_core_valid(b, r->switch_core) || b->report.switched_away ||
		    b->report.switchouts >= (device_cfdata(b->dev)->cf_flags >=
		    CIXVPU_BOOT_FRAME_FLUSH_FLAGS ? 3U : 1U))
			return EPROTO;
		b->report.switch_core = r->switch_core;
		b->report.switch_reason = r->switch_reason;
		b->report.switch_subreason = r->switch_subreason;
		b->report.switch_out_seen = true;
		b->report.switched_away = true;
		b->report.resume_checked = false;
		b->report.switchouts++;
		return 0;
	case CIXVPU_COMMAND_SWITCH_IN:
		*size += 4;
		if (!b->report.switched_away || !cixvpu_boot_core_valid(b, r->switch_core))
			return EPROTO;
		b->report.switch_in_seen = true;
		b->report.switched_away = false;
		return 0;
	case CIXVPU_COMMAND_TRACE:
		*size += 12;
		return 0;
	case CIXVPU_COMMAND_FRAME_PROCESSED:
		*size += r->processed_bytes;
		return 0;
	case CIXVPU_COMMAND_JOB_DEQUEUED:
		b->report.dequeued++;
		b->report.last_valid_job = r->valid_job;
		*size += 4;
		return 0;
	case CIXVPU_COMMAND_STATE:
		*size += 4;
		return 0;
	case CIXVPU_COMMAND_FATAL:
	case CIXVPU_COMMAND_OPTION_FAILED:
		*size += 132;
		return EIO;
	default:
		return EPROTO;
	}
}

static int
cixvpu_frame_run(struct cixvpu_acpi_boot *b)
{
	const struct cixvpu_queue_identity primary = { 1, 2, 3 };
	const struct cixvpu_queue_identity secondary = { 4, 5, 6 };
	const struct cixvpu_queue_identity third = { 7, 8, 9 };
	const struct cixvpu_queue_identity *identity = b->reopened ? &third : b->first == NULL ? &primary : &secondary;
	static const uint32_t indices[] = { 1, 3, 16, 17, 56 };
	uint64_t start = cixvpu_boot_now();
	unsigned int action = b->runtime == NULL ? 0 : 12, pending = 0, visit;
	const bool flush_ports = device_cfdata(b->dev)->cf_flags >= CIXVPU_BOOT_FRAME_FLUSH_FLAGS;
	const bool observe_stop = device_cfdata(b->dev)->cf_flags >=
	    CIXVPU_BOOT_FRAME_STOP_FLAGS;
	bool waiting = false, idle_ack = false, ack_spent = false;
	bool refill = false;
	int error;

	b->report.stage = CIXVPU_BOOT_FRAME_OPEN;
	error = cixvpu_frame_guard(b, start);
	if (error == 0 && b->runtime == NULL)
		error = cixvpu_prepared_queue_open(b->prepared, identity);
	if (error != 0)
		return error;
	for (visit = 0; visit < 5001; visit++) {
		unsigned int calls = 0, bytes = 0;
		bool progress = false, command, ack;

		b->report.frame_visits++;
		while (calls < 16) {
			bool rpc_progress = false;

			error = cixvpu_frame_guard(b, start);
			if (error != 0)
				return error;
			calls++;
			error = cixvpu_frame_rpc(b, start, &bytes, &rpc_progress);
			if (error == EAGAIN || error == EWOULDBLOCK)
				break;
			if (error != 0) {
				b->report.frame_rpc_error = error;
				return error;
			}
			if (rpc_progress) {
				progress = true;
				continue;
			}
			/* A read-only RPC observation can race a clock/IRQ fault too. */
			error = cixvpu_frame_guard(b, start);
			if (error != 0)
				return error;
			if (calls == 16)
				break;
			if (pending != 0) {
				unsigned int maximum = pending == 1 ? 76 : 44;

				if (bytes > 4096 - maximum)
					break;
				if (b->report.frame_received_bytes > 65536 - maximum)
					return E2BIG;
				calls++;
				b->report.stage = CIXVPU_BOOT_FRAME_COPY;
				if (pending == 1) {
					struct cixvpu_buffer_frame_result result;

					error = cixvpu_prepared_queue_input_return(b->prepared, &result);
					if (error == 0) {
						b->report.frame_input_flags = result.flags;
						if (result.rejected || result.corrupt)
							return EIO;
						b->report.frame_input_accepted = true;
					}
				} else {
					struct cixvpu_buffer_bitstream_result result;

					if (b->report.frame_output_returns == 4)
						return E2BIG;
					error = cixvpu_prepared_queue_output_copy(b->prepared,
					    b->frame_result + b->report.frame_output_bytes,
					    CIXVPU_BOOT_FRAME_BYTES - b->report.frame_output_bytes, &result);
					if (error == 0) {
						b->report.frame_output_returns++;
						b->report.frame_output_bytes += result.filled;
						b->report.frame_output_flags = result.flags;
						/* ENDOFSUBFRAME (bit 10) can also accompany either EOF bit. */
						if ((result.flags & ~UINT32_C(0x1004b1)) != 0)
							return ENOTSUP;
						b->report.frame_output_eof = (result.flags & UINT32_C(0x100010)) != 0;
						refill = !b->report.frame_output_eof;
						if (refill && b->report.frame_output_returns == 4)
							return E2BIG;
					}
				}
				if (error == EAGAIN)
					break;
				if (error != 0)
					return error;
				cixvpu_frame_charge(b, &bytes, maximum);
				pending = 0;
				progress = true;
				if (b->report.frame_input_accepted && b->report.frame_output_eof) {
					if (b->report.frame_output_bytes == 0)
						return EPROTO;
					error = cixvpu_frame_guard(b, start);
					if (error != 0)
						return error;
					b->report.frame_complete = true;
					b->report.stage = CIXVPU_BOOT_FRAME_COMPLETE;
					if (!observe_stop)
						return 0;
				}
				continue;
			}
			if (bytes > 4096 - 136)
				break;
			if (b->report.frame_received_bytes > 65536 - 136)
				return E2BIG;
			if (b->report.frame_messages == 128)
				return E2BIG;
			{
				struct cixvpu_queue_event event;
				unsigned int size;

				calls++;
				error = cixvpu_prepared_queue_receive(b->prepared, &event);
				if (error == 0) {
					b->report.frame_messages++;
					error = cixvpu_frame_event(b, &event, &waiting,
					    &pending, &idle_ack, &size);
					cixvpu_frame_charge(b, &bytes, size);
					if (error == 0 && b->report.frame_complete && pending != 0)
						error = EPROTO;
					if (error != 0) {
						cixvpu_frame_rejection(&b->report, &event.wire, error);
						return error;
					}
					/* A firmware state report does not drain device DMA. */
					if (b->report.stop_published && !b->report.stopped_observed &&
					    event.kind == CIXVPU_Q_RESPONSE &&
					    event.response.kind == CIXVPU_COMMAND_STATE &&
					    event.response.state == 0) {
						error = cixvpu_frame_guard(b, start);
						if (error != 0)
							return error;
						b->report.stopped_observed = true;
						b->report.stop_corelsid = cixvpu_boot_read(b, false, 0x10);
						b->report.stop_jobqueue = cixvpu_boot_read(b, false, 0x14);
						b->report.stage = CIXVPU_BOOT_FRAME_STOPPED;
						if (!flush_ports) {
							if (device_cfdata(b->dev)->cf_flags >= CIXVPU_BOOT_FRAME_TERMINATE_FLAGS)
								return cixvpu_frame_terminate(b, start);
							return 0;
						}
					}
					if (b->report.output_flushed)
						return cixvpu_frame_terminate(b, start);
					/* No answer to an IDLE_ACK reply. */
					if (ack_spent)
						idle_ack = false;
					progress = true;
					continue;
				}
			}
			if (error != EAGAIN) {
				struct cixvpu_queue_rejection rejection =
				    cixvpu_prepared_queue_rejection(b->prepared);

				cixvpu_frame_rejection(&b->report, &rejection, error);
				return error;
			}
			/*
			 * The firmware answers each IDLE_ACK with a new IDLE
			 * while it has no work. Only one host message is in
			 * flight. A command therefore goes before the
			 * acknowledgement. Each command permits one
			 * acknowledgement at most.
			 */
			unsigned int wake_phase = 0;
			if (b->report.stop_published && !b->report.stopped_observed)
				wake_phase = 1;
			if (b->report.input_flush_sent && !b->report.input_flushed)
				wake_phase = 2;
			if (b->report.output_flush_sent && !b->report.output_flushed)
				wake_phase = 4;
			if (wake_phase != 0 && b->report.switched_away && !b->report.resume_checked) {
				if ((b->report.wake_mask & wake_phase) != 0)
					return EBUSY;
				error = cixvpu_frame_resume_stop(b, start);
				if (error == EAGAIN)
					break;
				if (error != 0)
					return error;
				b->report.wake_mask |= wake_phase;
				progress = true;
				continue;
			}
			bool service = flush_ports && b->report.frame_complete && action == 12 &&
			    b->report.switched_away && !b->report.service_job;
			command = !waiting && (refill || action < 12 ||
			    (action == 12 && b->report.frame_complete && observe_stop) ||
			    (action == 13 && flush_ports && b->report.stopped_observed) ||
			    (action == 14 && flush_ports && b->report.input_flushed));
			ack = idle_ack && !command;
			if (calls == 16 || (!command && !ack))
				break;
			if (b->report.frame_publications == 32)
				return E2BIG;
			error = cixvpu_frame_guard(b, start);
			if (error != 0)
				return error;
			calls++;
			if (!ack && action == 13)
				b->report.stage = CIXVPU_BOOT_FRAME_FLUSH_INPUT;
			else if (!ack && action == 14)
				b->report.stage = CIXVPU_BOOT_FRAME_FLUSH_OUTPUT;
			else if (b->report.frame_complete && !b->report.stopped_observed)
				b->report.stage = CIXVPU_BOOT_FRAME_STOP;
			else if (!b->report.frame_complete)
				b->report.stage = action <= 5 ? CIXVPU_BOOT_FRAME_SETUP :
				    CIXVPU_BOOT_FRAME_RUN;
			b->report.frame_action = action;
			error = cixvpu_frame_publish(b, service ? 0 : action, ack, refill);
			if (error == EAGAIN)
				break;
			if (error != 0)
				return error;
			b->report.frame_publications++;
			if (ack) {
				b->report.idle_replied++;
				idle_ack = false;
				ack_spent = true;
			} else if (service) {
				b->report.service_job = true;
				ack_spent = false;
			} else if (refill) {
				ack_spent = false;
				refill = false;
			} else {
				ack_spent = false;
				if (action == 12) {
					struct cixvpu_queue_positions pos;
					b->report.stop_published = true;
					if (flush_ports) {
						b->report.stop_cursor_error = cixvpu_prepared_message_positions(b->prepared, &pos);
						if (b->report.stop_cursor_error == 0)
							b->report.stop_cursor_write = pos.write;
					}
				}
				if (action == 13)
					b->report.input_flush_sent = true;
				if (action == 14)
					b->report.output_flush_sent = true;
				if (action >= 1 && action <= 5) {
					b->report.frame_option = indices[action - 1];
					waiting = true;
				}
				action++;
			}
			error = cixvpu_frame_notify(b, start, false);
			if (error != 0)
				return error;
			progress = true;
		}
		if (!progress && visit != 5000)
			delay(1000);
	}
	return ETIMEDOUT;
}

static int
cixvpu_boot_hold(struct cixvpu_acpi_boot *b, int error)
{
	atomic_store_release(&b->irq_ready, 0);
	cixvpu_boot_mask(b);
	/* A handler that passed irq_ready may still be updating the report. */
	xc_barrier(0);
	if (b->frame_enabled && device_cfdata(b->dev)->cf_flags >= CIXVPU_BOOT_FRAME_STOP_FLAGS) {
		b->report.final_irq = cixvpu_boot_read(b, false, 0x18);
		atomic_or_uint(&b->irq_unexpected, b->report.final_irq & ~1U);
	}
	if (b->frame_enabled && b->report.stop_published &&
	    device_cfdata(b->dev)->cf_flags >= CIXVPU_BOOT_FRAME_FLUSH_FLAGS) {
		struct cixvpu_queue_positions pos;
		b->report.final_cursor_error = cixvpu_prepared_message_positions(b->prepared, &pos);
		if (b->report.final_cursor_error == 0) {
			b->report.final_cursor_read = pos.read;
			b->report.final_cursor_write = pos.write;
		}
	}
	if (error == 0 && atomic_load_acquire(&b->irq_unexpected) != 0)
		error = EIO;
	if (error == 0 && b->frame_enabled &&
	    device_cfdata(b->dev)->cf_flags >= CIXVPU_BOOT_FRAME_UNMAP_FLAGS)
		error = cixvpu_frame_unmap_lsid(b);
	if (b->frame_enabled) {
		int held = cixvpu_prepared_queue_hold(b->prepared, error);

		if (error == 0 && held != 0)
			error = held;
	}
	b->report.held = true;
	b->report.last_stage = b->report.stage;
	b->report.stage = CIXVPU_BOOT_HELD;
	b->report.error = error;
	cixvpu_frame_freeze(b);
	return error;
}

int
cixvpu_acpi_boot_once(struct cixvpu_acpi_boot *b,
    struct cixvpu_prepared **owned)
{
	uint32_t root;
	int error;

	if (b == NULL)
		return EINVAL;
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (b->report.started)
		return EALREADY;
	if (owned == NULL || *owned == NULL ||
	    cixvpu_boot_overlap(b, owned, sizeof(*owned)))
		return EINVAL;
	b->report.started = true;
	b->report.stage = CIXVPU_BOOT_SYNC;
	error = cixvpu_prepared_sync_initial(*owned);
	if (error == 0 && device_cfdata(b->dev)->cf_flags >= CIXVPU_BOOT_FRAME_RECLAIM_FLAGS) {
		b->retire_key.first = b;
		error = cixvpu_prepared_bind_retirement(*owned, &b->retire_key, cixvpu_boot_authorize_retirement);
	}
	if (error != 0) {
		b->report.error = error;
		b->report.last_stage = b->report.stage;
		cixvpu_frame_freeze(b);
		return error;
	}
	b->prepared = *owned;
	*owned = NULL;
	b->report.moved = true;
	b->report.stage = CIXVPU_BOOT_CLAIM;
	error = cixvpu_control_claim_native(&b->control, b->dev,
	    &b->aa, &b->resources);
	b->control.report.error = error;
	if (error != 0)
		goto failed;
	error = cixvpu_control_core_resources(&b->control, b->cores, b->powers);
	if (error != 0)
		goto failed;
	b->report.stage = CIXVPU_BOOT_IRQ;
	b->irq_cookie = intr_establish_xname_masked(358, IPL_VM,
	    IST_LEVEL | IST_MPSAFE, cixvpu_boot_interrupt, b, device_xname(b->dev));
	if (b->irq_cookie == NULL) {
		error = EBUSY;
		goto failed;
	}
	atomic_store_release(&b->irq_masked, 1);
	b->report.stage = CIXVPU_BOOT_IDENTITY;
	error = cixvpu_control_activate(&b->control, &b->resources);
	b->control.report.error = error;
	if (error != 0)
		goto failed;
	error = cixvpu_control_boot_profile(&b->control, &b->resources);
	b->control.report.error = error;
	if (error != 0)
		goto failed;
	if ((error = cixvpu_boot_setup(b)) != 0)
		goto failed;
	atomic_store_release(&b->irq_ready, 1);
	atomic_store_release(&b->irq_masked, 0);
	intr_unmask(b->irq_cookie);
	if (atomic_load_acquire(&b->irq_unexpected) != 0) {
		error = EIO;
		goto failed;
	}
	b->report.stage = CIXVPU_BOOT_EXPOSE;
	error = cixvpu_prepared_publish_root(b->prepared, &root);
	if (error != 0)
		goto failed;
	b->report.exposed = true;
	if (atomic_load_acquire(&b->irq_unexpected) != 0) {
		error = EIO;
		goto held;
	}
	b->report.stage = CIXVPU_BOOT_START;
	if ((error = cixvpu_boot_start(b, root)) == 0)
		error = cixvpu_boot_receive(b);
	if (error == 0 && b->frame_enabled)
		error = cixvpu_frame_run(b);
held:
	return cixvpu_boot_hold(b, error);
failed:
	b->report.error = error;
	b->report.last_stage = b->report.stage;
	if (b->reopened && b->control.profile_mapped) {
		/* Unknown slot ownership at a live block precludes a global reset,
		 * even if our new root has never been published. */
		atomic_store_release(&b->irq_ready, 0);
		cixvpu_boot_mask(b);
		xc_barrier(0);
		b->report.held = true;
	} else {
		b->report.cleanup_error = cixvpu_boot_unwind(b);
		b->report.held = b->report.cleanup_error != 0;
	}
	cixvpu_frame_freeze(b);
	return error;
}

/* Keep the firmware replies, scheduler slot and CPU interrupt lifetime
 * bound to the boot object that actually observed the normal completion. */
static bool
cixvpu_boot_normal_stop(const struct cixvpu_acpi_boot *b)
{
	const struct cixvpu_boot_report *r = &b->report;

	return b->prepared != NULL && atomic_load_acquire(&b->frame_frozen) != 0 &&
	    r->exposed && r->held && r->error == 0 && r->cleanup_error == 0 &&
	    r->last_stage == CIXVPU_BOOT_FRAME_LSID_FREE && r->frame_complete &&
	    r->frame_input_accepted && r->frame_output_eof &&
	    (b->runtime != NULL ? b->runtime->returned : r->frame_output_returns != 0) &&
	    r->stop_published && r->stopped_observed && r->input_flush_sent && r->input_flushed &&
	    r->output_flush_sent && r->output_flushed && r->term_requested && r->term_cleared &&
	    r->lsid_free_written && r->free_alloc == 0 && r->free_sched == 0 && r->free_term == 0 &&
	    (b->runtime != NULL ? b->runtime->slot_retired :
	    cixvpu_frame_slots_idle(r->free_cores, r->free_jobs, r->free_irq)) &&
	    r->stop_cursor_error == 0 && r->final_cursor_error == 0 &&
	    r->final_cursor_read == r->final_cursor_write && r->final_irq == 0 &&
	    atomic_load_acquire(&b->irq_ready) == 0 && atomic_load_acquire(&b->irq_unexpected) == 0;
}

static bool
cixvpu_boot_pair_released(const struct cixvpu_acpi_boot *a)
{
	const struct cixvpu_acpi_boot *b = a->retire_key.second;
	return a->retire_key.first == a && a->retire_key.consumed && b != NULL &&
	    b->first == a && a->prepared == NULL && b->prepared == NULL &&
	    a->report.resources_released && a->report.stage == CIXVPU_BOOT_FRAME_RELEASED &&
	    b->report.stage == CIXVPU_BOOT_FRAME_RELEASED &&
	    a->report.released_owner_pages != 0 && b->report.released_owner_pages != 0;
}

/* Both boot objects persist across sysctl reads. Their one-shot generation
 * is fixed before publishing either root; no later caller can rebind it. */
static bool
cixvpu_boot_authorize_retirement(struct cixvpu_retire_key *key,
    const struct cixvpu_prepared *a, const struct cixvpu_prepared *b, bool consume)
{
	struct cixvpu_acpi_boot *first = key->first, *next = key->second;
	if (first == NULL)
		return false;
	const struct cixvpu_acpi_boot *power = first->runtime != NULL ?
	    first->runtime->engine->power_owner : first;
	if (power == NULL || first->prepared != a || key != &first->retire_key || key->consumed ||
	    !cixvpu_boot_normal_stop(first) ||
	    !first->report.canary_verified || !power->report.resources_released ||
	    power->irq_cookie != NULL || power->report.core_released != 0xf ||
	    power->control.power_attempted || power->control.clock_attempted ||
	    !power->control.report.released || power->control.power_released_fault)
		return false;
	if (next != NULL) {
		if (b == NULL || next->first != first || next->prepared != b || !cixvpu_boot_normal_stop(next))
			return false;
	} else if (first->runtime != NULL) {
		const struct cixvpu_lease *lease = first->runtime;
		if (b != NULL || lease->boot != first || lease->engine->slots[lease->slot] != lease ||
		    !lease->stopping || !lease->quiet || !lease->joined || lease->engine->irq != NULL ||
		    atomic_load_acquire(&lease->irq_fault) != 0)
			return false;
	} else if (b != NULL || !first->reopened || first->previous_generation == NULL ||
	    !cixvpu_boot_pair_released(first->previous_generation)) {
		return false;
	}
	if (consume)
		key->consumed = true;
	return true;
}

/* A global block reset also affects dormant slots absent from the job queue. */
static int
cixvpu_boot_all_slots_free(struct cixvpu_acpi_boot *b)
{
	int error = cixvpu_boot_idle(b);
	return error != 0 ? error : cixvpu_boot_other_slots_free(b);
}

static bool
cixvpu_boot_owns_device(const struct cixvpu_acpi_boot *first)
{
	return first->control.started && first->control.power_attempted &&
	    first->control.clock_attempted && first->control.clock != NULL &&
	    first->control.reset != NULL && first->control.rcsu != NULL &&
	    !first->control.power_released_fault && first->report.core_attempted == 0xf &&
	    first->report.core_released == 0 && first->irq_cookie != NULL &&
	    atomic_load_acquire(&first->irq_masked) != 0;
}

static int
cixvpu_boot_power_off(struct cixvpu_acpi_boot *b)
{
	int error = cixvpu_boot_all_slots_free(b);
	if (error == 0)
		error = cixvpu_boot_release_controls(b);
	if (error == 0)
		b->report.resources_released = true;
	return error;
}

static int
cixvpu_boot_retire_pair(struct cixvpu_acpi_boot *first, struct cixvpu_acpi_boot *next)
{
	struct cixvpu_stopped_pair pair;
	int error;

	if (!cixvpu_boot_owns_device(first) || next->first != first || !next->report.distinct_root ||
	    first->root_control == next->root_control || !first->report.canary_armed ||
	    !cixvpu_boot_normal_stop(first) || !cixvpu_boot_normal_stop(next))
		return EBUSY;
	if ((error = cixvpu_boot_idle(first)) != 0)
		return error;
	error = cixvpu_prepared_stopped_canary(first->prepared, true);
	if (error != 0)
		return error;
	first->report.canary_verified = true;
	pair = cixvpu_prepared_stopped_pair_check(first->prepared, next->prepared);
	if (pair.error != 0)
		return pair.error;
	/* A successful hardware session is a prerequisite for the orderly
	 * reset and release. Never use a failed reset as a completion proof. */
	error = cixvpu_boot_power_off(first);
	if (error != 0)
		return error;
	error = cixvpu_prepared_stopped_release_pair(&first->prepared, &next->prepared, &first->retire_key);
	if (error != 0)
		return error;
	first->report.released_owner_pages = pair.pages[0];
	next->report.released_owner_pages = pair.pages[1];
	first->report.held = next->report.held = false;
	first->report.stage = next->report.stage = CIXVPU_BOOT_FRAME_RELEASED;
	return 0;
}

/*
 * A remains frozen, including its masked PIC handler and device-visible
 * pages. B uses separate queue storage, handles, MMU root and host export.
 * Poll LSID0 with the original masks and clock/power ownership unchanged.
 */
int
cixvpu_acpi_boot_next(struct cixvpu_acpi_boot *first, struct cixvpu_prepared **owned,
    struct cixvpu_acpi_boot **out)
{
	struct cixvpu_acpi_boot *b = NULL;
	char name[SYSCTL_NAMELEN];
	uint32_t root;
	int error, length;

	if (first == NULL || owned == NULL || out == NULL || *owned == NULL ||
	    *out != NULL || first->first != NULL || first->prepared == *owned ||
	    (void *)owned == (void *)out || cixvpu_boot_overlap(first, owned, sizeof(*owned)) ||
	    cixvpu_boot_overlap(first, out, sizeof(*out)))
		return EINVAL;
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (first->next_attempted ||
	    (device_cfdata(first->dev)->cf_flags != CIXVPU_BOOT_FRAME_PAIR_FLAGS &&
	    device_cfdata(first->dev)->cf_flags != CIXVPU_BOOT_FRAME_RECLAIM_FLAGS &&
	    device_cfdata(first->dev)->cf_flags != CIXVPU_BOOT_FRAME_REOPEN_FLAGS) ||
	    first->prepared == NULL || !first->report.held || !first->report.exposed || first->report.error != 0 ||
	    first->report.last_stage != CIXVPU_BOOT_FRAME_LSID_FREE || first->irq_cookie == NULL ||
	    atomic_load_acquire(&first->irq_masked) == 0 || atomic_load_acquire(&first->irq_ready) != 0 ||
	    atomic_load_acquire(&first->irq_unexpected) != 0 || atomic_load_acquire(&first->frame_frozen) == 0)
		return EBUSY;
	first->next_attempted = true;
	if (device_cfdata(first->dev)->cf_flags >= CIXVPU_BOOT_FRAME_RECLAIM_FLAGS) {
		if (!cixvpu_boot_normal_stop(first) || cixvpu_boot_idle(first) != 0)
			return EBUSY;
		error = cixvpu_prepared_stopped_canary(first->prepared, false);
		if (error != 0)
			return error;
		first->report.canary_armed = true;
	}
	length = snprintf(name, sizeof(name), "%s_b", device_xname(first->dev));
	if (length < 0 || (size_t)length >= sizeof(name))
		return EINVAL;
	error = cixvpu_boot_create(first->dev, &first->aa, &first->resources, &b, true);
	if (error != 0)
		return error;
	b->first = first;
	b->frame_enabled = true;
	b->frame_result = kmem_zalloc(CIXVPU_BOOT_FRAME_BYTES, KM_NOSLEEP);
	if (b->frame_result == NULL) {
		kmem_free(b, sizeof(*b));
		return ENOMEM;
	}
	error = cixvpu_frame_register(b, name);
	if (error != 0) {
		sysctl_teardown(&b->frame_log);
		kmem_free(b->frame_result, CIXVPU_BOOT_FRAME_BYTES);
		kmem_free(b, sizeof(*b));
		return error;
	}
	*out = b;
	b->report.started = true;
	b->report.stage = CIXVPU_BOOT_SYNC;
	error = cixvpu_prepared_sync_initial(*owned);
	if (error == 0 && device_cfdata(first->dev)->cf_flags >= CIXVPU_BOOT_FRAME_RECLAIM_FLAGS) {
		first->retire_key.second = b;
		error = cixvpu_prepared_bind_retirement(*owned, &first->retire_key, cixvpu_boot_authorize_retirement);
	}
	if (error == 0)
		error = cixvpu_boot_idle(b);
	if (error != 0) {
		b->report.error = error;
		b->report.last_stage = b->report.stage;
		cixvpu_frame_freeze(b);
		return error;
	}
	b->prepared = *owned;
	*owned = NULL;
	b->report.moved = true;
	b->report.stage = CIXVPU_BOOT_EXPOSE;
	error = cixvpu_prepared_publish_root(b->prepared, &root);
	if (error != 0) {
		b->report.last_stage = b->report.stage;
		b->report.error = error;
		b->report.held = true;
		cixvpu_frame_freeze(b);
		return error;
	}
	b->report.exposed = true;
	b->report.distinct_root = root != first->root_control;
	if (!b->report.distinct_root || cixvpu_boot_idle(b) != 0 ||
	    cixvpu_boot_read(b, false, 4) != 1)
		return cixvpu_boot_hold(b, EBUSY);
	b->report.stage = CIXVPU_BOOT_SETUP;
	cixvpu_boot_write(b, false, 0x20c, 1);
	if (!cixvpu_boot_new_allocation(b, 0))
		return cixvpu_boot_hold(b, EBUSY);
	/* Allocation can already have a termination in progress. Wait for
	 * the same hardware acknowledgement before continuing. */
	if (b->report.restart_samples[0].term == 0)
		cixvpu_boot_write(b, false, 0x218, 1);
	if ((error = cixvpu_boot_terminate(b)) != 0)
		return cixvpu_boot_hold(b, error);
	if (!cixvpu_boot_new_allocation(b, 1))
		return cixvpu_boot_hold(b, EBUSY);
	cixvpu_boot_write(b, false, 0x200, 0x1fe);
	b->report.stage = CIXVPU_BOOT_START;
	atomic_store_release(&b->irq_ready, 1);
	if ((error = cixvpu_boot_start(b, root)) == 0 &&
	    (error = cixvpu_boot_receive(b)) == 0)
		error = cixvpu_frame_run(b);
	error = cixvpu_boot_hold(b, error);
	if (error == 0 && device_cfdata(first->dev)->cf_flags >= CIXVPU_BOOT_FRAME_RECLAIM_FLAGS)
		error = cixvpu_boot_retire_pair(first, b);
	return error;
}

/* Acquire fresh device controls only after both earlier owners really returned. */
int
cixvpu_acpi_boot_reopen(struct cixvpu_acpi_boot *first, struct cixvpu_prepared **owner,
    struct cixvpu_acpi_boot **out)
{
	struct cixvpu_stopped_owner retired;
	struct cixvpu_acpi_boot *b;
	char name[SYSCTL_NAMELEN];
	int error, length;

	if (first == NULL || owner == NULL || *owner == NULL || out == NULL || *out != NULL ||
	    (void *)owner == (void *)out || cixvpu_boot_overlap(first, owner, sizeof(*owner)) ||
	    cixvpu_boot_overlap(first, out, sizeof(*out)))
		return EINVAL;
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (device_cfdata(first->dev)->cf_flags != CIXVPU_BOOT_FRAME_REOPEN_FLAGS ||
	    first->reopen_attempted || !cixvpu_boot_pair_released(first))
		return EBUSY;
	if (cixvpu_boot_overlap(first->retire_key.second, owner, sizeof(*owner)) ||
	    cixvpu_boot_overlap(first->retire_key.second, out, sizeof(*out)))
		return EINVAL;
	first->reopen_attempted = true;
	length = snprintf(name, sizeof(name), "%s_c", device_xname(first->dev));
	if (length < 0 || (size_t)length >= sizeof(name))
		return EINVAL;
	error = cixvpu_boot_create(first->dev, &first->aa, &first->resources, out, true);
	if (error != 0)
		return error;
	b = *out;
	b->frame_enabled = b->reopened = true;
	b->previous_generation = first;
	b->frame_result = kmem_zalloc(CIXVPU_BOOT_FRAME_BYTES, KM_NOSLEEP);
	error = b->frame_result == NULL ? ENOMEM : cixvpu_frame_register(b, name);
	if (error != 0) {
		sysctl_teardown(&b->frame_log);
		if (b->frame_result != NULL)
			kmem_free(b->frame_result, CIXVPU_BOOT_FRAME_BYTES);
		kmem_free(b, sizeof(*b));
		*out = NULL;
		return error;
	}
	error = cixvpu_acpi_boot_once(b, owner);
	if (error != 0)
		return error;
	if (!cixvpu_boot_normal_stop(b) || !cixvpu_boot_owns_device(b))
		return EBUSY;
	if ((error = cixvpu_boot_all_slots_free(b)) != 0)
		return error;
	if ((error = cixvpu_prepared_stopped_canary(b->prepared, false)) != 0)
		return error;
	b->report.canary_armed = true;
	if ((error = cixvpu_prepared_stopped_canary(b->prepared, true)) != 0)
		return error;
	b->report.canary_verified = true;
	if ((error = cixvpu_boot_power_off(b)) != 0)
		return error;
	retired = cixvpu_prepared_stopped_release_one(&b->prepared, &b->retire_key);
	if (retired.error == 0) {
		b->report.released_owner_pages = retired.pages;
		b->report.held = false;
		b->report.stage = CIXVPU_BOOT_FRAME_RELEASED;
	}
	return retired.error;
}

int
cixvpu_engine_create(device_t dev, const struct acpi_attach_args *aa,
    const struct cixvpu_resources *resources, struct cixvpu_engine **out)
{
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (dev == NULL || aa == NULL || aa->aa_node == NULL ||
	    aa->aa_node->ad_handle == NULL || resources == NULL || out == NULL || *out != NULL)
		return EINVAL;
	if (device_cfdata(dev)->cf_flags != CIXVPU_ENGINE_FLAGS ||
	    cixvpu_resources_validate(resources) != CIXVPU_RESOURCE_OK)
		return ENOTSUP;
	struct cixvpu_engine *engine = kmem_zalloc(sizeof(*engine), KM_NOSLEEP);
	if (engine == NULL)
		return ENOMEM;
	if (atomic_cas_uint(&cixvpu_frame_claimed, 0, 1) != 0) {
		kmem_free(engine, sizeof(*engine));
		return EBUSY;
	}
	engine->dev = dev;
	engine->aa = *aa;
	engine->resources = *resources;
	*out = engine;
	return 0;
}

int
cixvpu_engine_destroy(struct cixvpu_engine **owned)
{
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (owned == NULL || *owned == NULL)
		return EINVAL;
	if ((*owned)->power_owner != NULL)
		return EBUSY;
	kmem_free(*owned, sizeof(**owned));
	*owned = NULL;
	atomic_store_release(&cixvpu_frame_claimed, 0);
	return 0;
}

static void
cixvpu_engine_drop(struct cixvpu_lease **owned)
{
	struct cixvpu_lease *lease = *owned;
	lease->engine->slots[lease->slot] = NULL;
	if (lease->engine->power_owner == lease->boot)
		lease->engine->power_owner = NULL;
	kmem_free(lease->boot, sizeof(*lease->boot));
	kmem_free(lease, sizeof(*lease));
	*owned = NULL;
}

/* Joining callback delivery retains the slot, its pages and all provider references. */
static int
cixvpu_engine_quiet(struct cixvpu_lease *lease)
{
	if (!lease->quiet && lease->irq_generation != 0) {
		int error = cixvpu_runtime_irq_quiet(lease->irq, lease->slot, lease->irq_generation);
		if (error != 0)
			return error;
	}
	lease->quiet = true;
	return 0;
}

/* The caller serializes admission and stop with the device hardware lock.
 * A faulted or retired generation stays pinned until a proven global drain. */
bool
cixvpu_engine_available(const struct cixvpu_engine *engine)
{
	bool free_slot = false;
	for (unsigned int i = 0; i < CIXVPU_ENGINE_SESSIONS; i++) {
		const struct cixvpu_lease *lease = engine->slots[i];
		if (lease == NULL)
			free_slot = true;
		else if (!lease->live || lease->stopping || lease->io_error != 0 ||
		    atomic_load_acquire(&lease->irq_fault) != 0)
			return false;
	}
	return free_slot;
}

int
cixvpu_engine_begin(struct cixvpu_engine *engine, struct cixvpu_prepared **owned,
    cixvpu_runtime_wake wake, void *cookie, struct cixvpu_lease **out, uint64_t *generation)
{
	struct cixvpu_acpi_boot *b = NULL;
	struct cixvpu_lease *lease;
	uint32_t root;
	int error;

	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (engine == NULL || owned == NULL || *owned == NULL || wake == NULL ||
	    out == NULL || *out != NULL || generation == NULL || (void *)out == (void *)owned ||
	    (void *)generation == (void *)owned || (void *)generation == (void *)out)
		return EINVAL;
	if (!cixvpu_engine_available(engine))
		return EBUSY;
	if (engine->serial == UINT64_MAX)
		return EOVERFLOW;
	error = cixvpu_boot_create(engine->dev, &engine->aa, &engine->resources, &b, true);
	if (error != 0)
		return error;
	lease = kmem_zalloc(sizeof(*lease), KM_NOSLEEP);
	if (lease == NULL) {
		kmem_free(b, sizeof(*b));
		return ENOMEM;
	}
	unsigned int slot = 0;
	while (engine->slots[slot] != NULL)
		slot++;
	engine->slots[slot] = *out = lease;
	lease->slot = slot;
	if (slot == 0)
		engine->power_owner = b;
	lease->engine = engine;
	lease->boot = b;
	lease->wake = wake;
	lease->wake_arg = cookie;
	lease->generation = *generation = ++engine->serial;
	b->frame_enabled = true;
	b->runtime = lease;
	b->retire_key.first = b;
	error = cixvpu_prepared_bind_retirement(*owned, &b->retire_key, cixvpu_boot_authorize_retirement);
	if (error != 0) {
		cixvpu_engine_drop(out);
		return error;
	}
	b->prepared = *owned;
	*owned = NULL;
	b->report.started = b->report.moved = true;
	b->report.stage = CIXVPU_BOOT_CLAIM;
	if (slot == 0) {
		error = cixvpu_control_claim_native(&b->control, b->dev, &b->aa, &b->resources);
		if (error == 0)
			error = cixvpu_control_core_resources(&b->control, b->cores, b->powers);
		if (error == 0)
			error = cixvpu_control_activate(&b->control, &b->resources);
		if (error == 0)
			error = cixvpu_control_boot_profile(&b->control, &b->resources);
		if (error == 0)
			error = cixvpu_runtime_irq_create(&b->control, &b->resources, &engine->irq);
		lease->irq = engine->irq;
		if (error == 0)
			error = cixvpu_boot_setup(b);
	} else {
		lease->irq = engine->irq;
		error = cixvpu_boot_setup_peer(b);
	}
	if (error == 0) {
		b->report.stage = CIXVPU_BOOT_EXPOSE;
		error = cixvpu_prepared_publish_root(b->prepared, &root);
	}
	if (error == 0) {
		b->report.exposed = true;
		b->report.stage = CIXVPU_BOOT_START;
		error = cixvpu_boot_start(b, root);
	}
	if (error == 0)
		error = cixvpu_boot_receive(b);
	if (error == 0) {
		lease->live = true;
		if (slot != 0) {
			/* The incumbent can be between frames with no worker due.
			 * End its unlimited firmware JOB when the peer joins. */
			bool limited;
			error = cixvpu_engine_job_limit(engine->slots[0], &limited);
			if (error != 0)
				lease->live = false;
		}
	}
	if (error == 0) {
		aprint_normal_dev(b->dev, "encoder generation %llu opened on LSID %u core %u\n",
		    (unsigned long long)lease->generation, slot, slot);
		return 0;
	}
	b->report.error = error;
	b->report.held = true;
	b->report.last_stage = b->report.stage;
	aprint_error_dev(b->dev, "encoder open stage %u error %d, exposed %u\n",
	    (unsigned int)b->report.stage, error, (unsigned int)b->report.exposed);
	/* A failure with a live functional mapping can reflect foreign ownership.
	 * Do not reset, release power, or return the DMA owner in that case. */
	if (slot == 0 && !b->control.profile_mapped && !b->report.exposed &&
	    (b->report.cleanup_error = cixvpu_boot_unwind(b)) == 0) {
		cixvpu_engine_drop(out);
	} else {
		int quiet_error = cixvpu_engine_quiet(lease);
		if (quiet_error != 0)
			b->report.cleanup_error = quiet_error;
	}
	return error;
}

/* The FW command ring and hardware JOBQUEUE are independent queues.
 * A firmware JOB is replenished on JOB_DEQUEUED. A hardware entry is
 * needed after SWITCH_OUT even if both buffer doorbells ran before that
 * response was consumed. There may never be another userspace buffer. */
static int
cixvpu_engine_dispatch(struct cixvpu_lease *lease)
{
	if (!lease->boot->report.switched_away || lease->dispatch_pending)
		return 0;
	int error = cixvpu_shared_queue(lease->boot, false);
	if (error == 0) {
		lease->dispatch_pending = true;
		lease->redispatches++;
	}
	return error;
}

static int
cixvpu_engine_control(struct cixvpu_lease *lease, enum cixvpu_queue_command_kind kind)
{
	const struct cixvpu_queue_command command = { kind, 0 };
	int error = cixvpu_prepared_queue_command(lease->boot->prepared, &command);
	if (error != 0)
		return error;
	error = cixvpu_boot_doorbell(lease->boot);
	return error == EAGAIN ? EIO : error; /* already published */
}

/* The reference scheduler grants one picture per JOB when a peer joins.
 * End the incumbent's unlimited grant and use the same quantum for later
 * JOB_DEQUEUED refills until the other lease has retired. */
int
cixvpu_engine_job_limit(struct cixvpu_lease *lease, bool *one_frame)
{
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (lease == NULL || one_frame == NULL || !lease->live || lease->stopping ||
	    lease->engine->slots[lease->slot] != lease)
		return EINVAL;
	if (lease->io_error != 0)
		return lease->io_error;
	if (atomic_load_acquire(&lease->irq_fault) != 0)
		return EIO;
	const struct cixvpu_lease *peer = lease->engine->slots[1U - lease->slot];
	bool shared = peer != NULL && peer->live && !peer->joined;
	if (shared != lease->one_frame_jobs) {
		lease->yield_pending = shared && lease->job_published &&
		    !lease->switch_requested && !lease->boot->report.switched_away;
		lease->one_frame_jobs = shared;
	}
	*one_frame = shared;
	if (!lease->yield_pending)
		return 0;
	int error = cixvpu_engine_control(lease, CIXVPU_Q_SWITCH_OUT);
	if (error == EAGAIN)
		return 0; /* ring full, retry on the next pump visit */
	if (error != 0) {
		lease->io_error = error;
		return error;
	}
	lease->switch_requested = true;
	lease->switch_requests++;
	lease->yield_pending = false;
	return 0;
}

static int
cixvpu_engine_publish(struct cixvpu_lease *lease)
{
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (!lease->live || lease->stopping ||
	    lease->engine->slots[lease->slot] != lease || atomic_load_acquire(&lease->irq_fault) != 0)
		return EIO;
	lease->idle_round = 0;
	lease->job_published = true; /* the first pump publication is its JOB */
	int error = cixvpu_boot_doorbell(lease->boot);
	return error != 0 ? error : cixvpu_engine_dispatch(lease);
}

int
cixvpu_engine_notify(void *arg)
{
	struct cixvpu_lease *lease = arg;
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (lease == NULL)
		return EINVAL;
	if (lease->io_error == 0) {
		int error = cixvpu_engine_publish(lease);
		/* A failed post-publication notification cannot be retried. */
		lease->io_error = error == EAGAIN ? EIO : error;
	}
	return lease->io_error;
}

static int
cixvpu_engine_message(struct cixvpu_lease *lease, const struct cixvpu_queue_event *event)
{
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (lease == NULL || event == NULL || !lease->live || lease->stopping ||
	    lease->engine->slots[lease->slot] != lease || atomic_load_acquire(&lease->irq_fault) != 0)
		return EIO;
	struct cixvpu_acpi_boot *b = lease->boot;
	if (event->kind == CIXVPU_Q_PONG)
		return 0;
	if (event->kind == CIXVPU_Q_IDLE) {
		/* Each consumed IDLE needs its own reply. On the second idle
		 * indication the v3 protocol asks the firmware to switch out
		 * before acknowledging; the next SWITCH_OUT will redispatch
		 * the active picture. Plain doorbells do not replenish JOBs. */
		int error = 0;
		if (lease->idle_round < 2)
			lease->idle_round++;
		if (lease->idle_round == 2 && !lease->switch_requested && !b->report.switched_away) {
			error = cixvpu_engine_control(lease, CIXVPU_Q_SWITCH_OUT);
			if (error == 0) {
				lease->yield_pending = false;
				lease->switch_requested = true;
				lease->switch_requests++;
			}
		}
		if (error == 0)
			error = cixvpu_engine_control(lease, CIXVPU_Q_IDLE_ACK);
		if (error == 0) {
			lease->idle_acks++;
			error = cixvpu_engine_dispatch(lease);
		}
		return error;
	}
	if (event->kind != CIXVPU_Q_RESPONSE)
		return EPROTO;
	const struct cixvpu_command_response *r = &event->response;
	switch (r->kind) {
	case CIXVPU_COMMAND_SWITCH_OUT:
		if (!cixvpu_boot_core_valid(b, r->switch_core) || b->report.switched_away)
			return EPROTO;
		b->report.switched_away = true;
		b->report.resume_checked = false;
		lease->yield_pending = false;
		lease->switch_outs++;
		lease->switch_requested = false;
		b->report.switch_reason = r->switch_reason;
		b->report.switch_subreason = r->switch_subreason;
		return cixvpu_engine_dispatch(lease);
	case CIXVPU_COMMAND_SWITCH_IN:
		if (!cixvpu_boot_core_valid(b, r->switch_core) || !b->report.switched_away)
			return EPROTO;
		b->report.switched_away = false;
		lease->dispatch_pending = false;
		lease->idle_round = 0;
		return 0;
	case CIXVPU_COMMAND_JOB_DEQUEUED: {
		/* Replace exactly the command dequeued, regardless of whether
		 * more frame data or a later switch notification arrives. */
		int error = cixvpu_engine_control(lease, lease->one_frame_jobs ?
		    CIXVPU_Q_JOB_ONE : CIXVPU_Q_JOB_STREAM);
		if (error == 0) {
			lease->refills++;
			lease->idle_round = 0;
			error = cixvpu_engine_dispatch(lease);
		}
		return error;
	}
	case CIXVPU_COMMAND_TRACE:
	case CIXVPU_COMMAND_FRAME_PROCESSED:
		return 0;
	case CIXVPU_COMMAND_FATAL:
	case CIXVPU_COMMAND_OPTION_FAILED:
		return EIO;
	default:
		return EPROTO;
	}
}

int
cixvpu_engine_event(struct cixvpu_lease *lease, const struct cixvpu_queue_event *event)
{
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (lease == NULL || event == NULL)
		return EINVAL;
	if (lease->io_error == 0)
		lease->io_error = cixvpu_engine_message(lease, event);
	return lease->io_error;
}

void
cixvpu_engine_report_stall(struct cixvpu_lease *lease)
{
	if (lease == NULL || !lease->live || lease->joined ||
	    lease->engine->slots[lease->slot] != lease)
		return;
	struct cixvpu_acpi_boot *b = lease->boot;
	struct cixvpu_queue_observation queues;
	int error = cixvpu_prepared_queue_observe(b->prepared, &queues);
	if (error != 0) {
		aprint_error_dev(b->dev, "encoder generation %llu queue observation error %d\n",
		    (unsigned long long)lease->generation, error);
	} else {
		static const char *const names[] = { "command", "input", "output" };
		for (unsigned int i = 0; i < __arraycount(names); i++) {
			const struct cixvpu_channel_observation *q = &queues.channels[i];
			aprint_error_dev(b->dev, "encoder generation %llu %s queue "
			    "host TX/MVE read %u/%u MVE TX/host read %u/%u\n",
			    (unsigned long long)lease->generation, names[i],
			    q->host_written, q->mve_read, q->mve_written, q->host_read);
		}
	}
	aprint_error_dev(b->dev, "encoder scheduler generation %llu LSID %u "
	    "enable %u cores %#x jobs %#x IRQ %#x alloc %u sched %u term %u "
	    "away %u pending %u idle %u ACK %llu switch req/out %llu/%llu "
	    "reason %u/%u requeues %llu JOB refills %llu irq fault %u error %d\n",
	    (unsigned long long)lease->generation, lease->slot, cixvpu_boot_read(b, false, 4),
	    cixvpu_boot_read(b, false, 0x10), cixvpu_boot_read(b, false, 0x14),
	    cixvpu_boot_read(b, false, 0x18), cixvpu_slot_read(b, 0x0c),
	    cixvpu_slot_read(b, 0x14), cixvpu_slot_read(b, 0x18),
	    (unsigned)b->report.switched_away, (unsigned)lease->dispatch_pending, lease->idle_round,
	    (unsigned long long)lease->idle_acks, (unsigned long long)lease->switch_requests,
	    (unsigned long long)lease->switch_outs, b->report.switch_reason, b->report.switch_subreason,
	    (unsigned long long)lease->redispatches, (unsigned long long)lease->refills,
	    atomic_load_acquire(&lease->irq_fault), lease->io_error);
	for (unsigned int i = 0; i < CIXVPU_ENGINE_SESSIONS; i++) {
		const struct cixvpu_lease *l = lease->engine->slots[i];
		if (l == NULL || !l->live || l->joined)
			continue;
		aprint_error_dev(b->dev, "encoder LSID %u JOB frames %u yield pending %u "
		    "switch req/out %llu/%llu refills %llu LIRQVE/IRQHOST %u/%u\n",
		    i, (unsigned)l->one_frame_jobs, (unsigned)l->yield_pending,
		    (unsigned long long)l->switch_requests, (unsigned long long)l->switch_outs,
		    (unsigned long long)l->refills, cixvpu_slot_read(l->boot, 0x1c),
		    cixvpu_slot_read(l->boot, 0x20));
	}
}

/* No session DMA is freed until all slot-local STOPs have completed and the
 * shared block has been powered down. Keep the power owner until last. */
static int
cixvpu_engine_retire(struct cixvpu_engine *engine)
{
	struct cixvpu_acpi_boot *power = engine->power_owner;
	if (power == NULL || !power->control.started || !power->control.power_attempted ||
	    !power->control.clock_attempted || power->control.reset == NULL ||
	    power->control.rcsu == NULL || power->control.clock == NULL ||
	    power->control.power_released_fault || power->report.core_attempted != 0xf ||
	    power->report.core_released != 0)
		return EBUSY;
	int error = cixvpu_boot_all_slots_free(power);
	for (unsigned int i = 0; error == 0 && i < CIXVPU_ENGINE_SESSIONS; i++) {
		struct cixvpu_lease *lease = engine->slots[i];
		if (lease == NULL)
			continue;
		struct cixvpu_acpi_boot *b = lease->boot;
		if (!lease->joined || !lease->quiet || !cixvpu_boot_normal_stop(b))
			return EBUSY;
		error = cixvpu_prepared_stopped_canary(b->prepared, true);
		b->report.canary_verified = error == 0;
	}
	if (error == 0)
		error = cixvpu_runtime_irq_destroy(&engine->irq);
	if (error == 0)
		error = cixvpu_boot_power_off(power);
	if (error != 0)
		return error;
	for (unsigned int i = CIXVPU_ENGINE_SESSIONS; i-- > 0;) {
		struct cixvpu_lease *lease = engine->slots[i];
		if (lease == NULL)
			continue;
		struct cixvpu_acpi_boot *b = lease->boot;
		struct cixvpu_stopped_owner done =
		    cixvpu_prepared_stopped_release_one(&b->prepared, &b->retire_key);
		if (done.error != 0)
			return done.error;
		b->report.released_owner_pages = done.pages;
		aprint_normal_dev(b->dev, "encoder generation %llu normal close: STOPPED %u "
		    "flush %u/%u IRQ joined %u LSID free %u controls released %u DMA pages %u error %d\n",
		    (unsigned long long)lease->generation, b->report.stopped_observed,
		    b->report.input_flushed, b->report.output_flushed, lease->joined,
		    b->report.lsid_free_written, power->report.resources_released, done.pages, 0);
	}
	for (unsigned int i = CIXVPU_ENGINE_SESSIONS; i-- > 0;)
		if (engine->slots[i] != NULL)
			cixvpu_engine_drop(&engine->slots[i]);
	return 0;
}

int
cixvpu_engine_stop(struct cixvpu_lease **owned)
{
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	if (owned == NULL || *owned == NULL || (*owned)->engine->slots[(*owned)->slot] != *owned)
		return EINVAL;
	struct cixvpu_lease *lease = *owned;
	struct cixvpu_acpi_boot *b = lease->boot;
	struct cixvpu_boot_report *r = &b->report;
	int error = r->error != 0 ? r->error : lease->io_error;
	if (!lease->live || lease->stopping || atomic_load_acquire(&lease->irq_fault) != 0)
		error = error != 0 ? error : EIO;
	lease->stopping = true;
	if (error == 0)
		error = cixvpu_prepared_stream_returned(b->prepared);
	if (error == 0) {
		/* The queue owner itself verified both returns and end-of-frame. */
		r->frame_input_accepted = r->frame_complete = r->frame_output_eof = true;
		lease->returned = true;
		error = cixvpu_frame_run(b);
	}
	int join_error = cixvpu_engine_quiet(lease);
	if (error == 0)
		error = join_error;
	if (error == 0 && atomic_load_acquire(&lease->irq_fault) != 0)
		error = EIO;
	/* quiet can cancel a pending worker before its error reaches wake. */
	if (error == 0)
		error = cixvpu_runtime_irq_status(lease->irq, lease->slot, lease->irq_generation);
	if (error == 0) {
		struct cixvpu_queue_positions pos;
		r->final_irq = cixvpu_slot_irq(b, cixvpu_boot_read(b, false, 0x18));
		error = r->final_cursor_error = cixvpu_prepared_message_positions(b->prepared, &pos);
		if (error == 0) {
			r->final_cursor_read = pos.read;
			r->final_cursor_write = pos.write;
			error = cixvpu_frame_unmap_lsid(b);
			/* The peer may join later. Preserve the slot-local idle proof
			 * at the instant ALLOC_FREE was read back. */
			lease->slot_retired = error == 0;
		}
	}
	if (error == 0)
		error = cixvpu_runtime_irq_unbind(lease->irq, lease->slot, lease->irq_generation);
	if (error == 0) {
		lease->joined = true;
		lease->irq = NULL;
		error = cixvpu_prepared_queue_hold(b->prepared, 0);
	}
	r->held = true;
	r->error = error;
	r->last_stage = r->stage;
	atomic_store_release(&b->frame_frozen, 1);
	if (error == 0 && !cixvpu_boot_normal_stop(b))
		error = EBUSY;
	if (error == 0)
		error = cixvpu_prepared_stopped_canary(b->prepared, false);
	if (error == 0) {
		struct cixvpu_engine *engine = lease->engine;
		struct cixvpu_lease *peer = engine->slots[1U - lease->slot];
		if (peer != NULL && !peer->joined) {
			/* The frontend may release its user buffers. Retain the
			 * firmware DMA and its key until the peer also joins. */
			aprint_normal_dev(b->dev, "encoder generation %llu stopped on LSID %u; peer active, DMA retained\n",
			    (unsigned long long)lease->generation, lease->slot);
			lease->wake = NULL;
			lease->wake_arg = NULL;
			*owned = NULL;
			return 0;
		}
		error = cixvpu_engine_retire(engine);
	}
	if (error != 0) {
		r->error = error;
		aprint_error_dev(b->dev, "encoder stop stage %u error %d, STOPPED %u "
		    "flush %u/%u IRQ quiet %u LSID free %u clock/power released %u\n",
		    (unsigned int)r->last_stage, error, (unsigned int)r->stopped_observed,
		    (unsigned int)r->input_flushed, (unsigned int)r->output_flushed,
		    (unsigned int)lease->quiet, (unsigned int)r->lsid_free_written,
		    (unsigned int)r->resources_released);
		/* Both getters read host snapshots. Never touch a live ring here. */
		if (b->prepared != NULL) {
			const struct cixvpu_queue_rejection last =
			    cixvpu_prepared_queue_rejection(b->prepared);
			cixvpu_boot_observe_rpc(b);
			aprint_error_dev(b->dev, "last message code %u length %u event %u; "
			    "RPC valid %u state %u call %u size %u alloc valid %u "
			    "bytes %u max %u region %u align %u\n",
			    (unsigned)last.code, (unsigned)last.length, last.event_code,
			    (unsigned)r->rpc_header_valid, r->rpc_state, r->rpc_callid,
			    r->rpc_size, (unsigned)r->rpc_alloc_valid, r->rpc_alloc_size,
			    r->rpc_alloc_max_size, r->rpc_alloc_region, r->rpc_alloc_log2_alignment);
			if (r->rpc_resize_valid)
				aprint_error_dev(b->dev, "firmware RESIZE address %#x requested %u bytes\n",
				    r->rpc_resize_address, r->rpc_resize_new_size);
		}
		return error;
	}
	*owned = NULL;
	return 0;
}

int
cixvpu_acpi_boot_report(const struct cixvpu_acpi_boot *b,
    struct cixvpu_boot_report *out)
{
	struct cixvpu_boot_report report;

	if (b == NULL || out == NULL || cixvpu_boot_overlap(b, out, sizeof(*out)))
		return EINVAL;
	if (cpu_intr_p() || cpu_softintr_p())
		return EWOULDBLOCK;
	report = b->report;
	report.control = cixvpu_boot_hardware(b)->report;
	report.profile = cixvpu_boot_hardware(b)->profile;
	report.prepared_retained = b->prepared != NULL;
	report.irq_registered = b->irq_cookie != NULL;
	report.irq_masked = atomic_load_acquire(&b->irq_masked) != 0;
	report.irq_seen = atomic_load_acquire(&b->irq_seen);
	report.irq_unexpected = atomic_load_acquire(&b->irq_unexpected);
	*out = report;
	return 0;
}
