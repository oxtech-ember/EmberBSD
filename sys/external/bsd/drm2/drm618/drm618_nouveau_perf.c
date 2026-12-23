/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Telemetry of a GSP-driven GPU.
 *
 * The firmware writes a page of system memory (RM user shared data) every
 * POLL_MS; the nodes hw.<device>.{clk_*,pstate,...} read it.  The two
 * requests that set this up go to the firmware through the internal client of
 * the driver, as the kernel half of NVIDIA's driver does.
 *
 * hw.<device>.clocks asks the firmware for the graphics and the memory clock
 * of the performance level clock_level.  The values are printed as they come.
 *
 * A write of N to boost_seconds asks the firmware to hold the highest P-state
 * for N seconds, 0 ends the request; a read gives the seconds that are left.
 * The request always has an end, so a forgotten one expires.  It sets no
 * voltage and lifts no power or temperature limit: the firmware keeps them,
 * and clk_limit_reasons shows which one holds the clocks down.
 *
 * Submitted work holds the clocks up.  A submission only notes the time and,
 * if nothing is held yet, queues the work item: it never waits.  The work item
 * asks the firmware for a short timed boost, asks again shortly before its
 * end, and ends it once no work was submitted for hold_ms.  hold_mode chooses
 * the request: 2 the highest P-state, 1 one level up (the softer request of
 * the firmware; its effect on a GB203 is not known), 0 none.  A boost of the
 * user (boost_seconds) takes precedence.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/kmem.h>
#include <sys/mutex.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/timevar.h>

#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/err.h>
#include <linux/jiffies.h>
#include <linux/workqueue.h>

#include <nvkm/subdev/gsp.h>

#include <drm618_nouveau_perf.h>
#include <drm618_nouveau_perf_abi.h>

#include "nouveau_drv.h"

#define	POLL_MS		500

#define	HOLD_SLICE_S	10	/* length of one request for submitted work */
#define	HOLD_MARGIN_S	5	/* ask again when less than this is left */
#define	HOLD_CHECK_MS	500	/* how often to look for the end of the work */
#define	HOLD_MS_DEFAULT	2000
#define	HOLD_MS_MIN	200
#define	HOLD_MS_MAX	60000

#define	PERF_CLOCKS_SIZE	(2 * 96)	/* text of "clocks" */

/*
 * The clock domains of a performance level.  The open headers name none; these
 * two answered on a GB203 and matched its graphics and memory clocks.
 */
static const struct {
	uint32_t	domain;
	const char	*name;
} perf_domains[] = {
	{ 0x00000001, "graphics" },
	{ 0x00000010, "memory" },
};
#define	POLL_MASK	(NV00DE_RUSD_POLL_CLOCK | NV00DE_RUSD_POLL_PERF |   \
			    NV00DE_RUSD_POLL_POWER | NV00DE_RUSD_POLL_THERMAL)

enum perf_value {
	PERF_CLK_GRAPHICS,
	PERF_CLK_MEMORY,
	PERF_CLK_VIDEO,
	PERF_CLK_SM,
	PERF_PSTATE,
	PERF_THROTTLE,
	PERF_GPU_BUSY,
	PERF_MEM_BUSY,
	PERF_TEMP,
	PERF_POWER_AVG,
	PERF_POWER_INST,
	PERF_POWER_LIMIT,
	PERF_NVALUES
};

static const struct {
	const char	*name;
	const char	*descr;
} perf_nodes[PERF_NVALUES] = {
	[PERF_CLK_GRAPHICS] = { "clk_graphics_mhz", "graphics target clock" },
	[PERF_CLK_MEMORY] = { "clk_memory_mhz", "memory target clock" },
	[PERF_CLK_VIDEO] = { "clk_video_mhz", "video target clock" },
	[PERF_CLK_SM] = { "clk_sm_mhz", "SM target clock" },
	[PERF_PSTATE] = { "pstate", "current P-state (0 is the fastest)" },
	[PERF_THROTTLE] = { "clk_limit_reasons",
	    "bit mask: idle 0x1, app clocks 0x2, sw power cap 0x4, "
	    "hw slowdown 0x8, sync boost 0x10, sw thermal 0x20, "
	    "hw thermal 0x40, power brake 0x80, display clocks 0x100" },
	[PERF_GPU_BUSY] = { "gpu_busy_percent", "GPU utilization" },
	[PERF_MEM_BUSY] = { "mem_busy_percent", "memory utilization" },
	[PERF_TEMP] = { "temperature_c", "GPU temperature" },
	[PERF_POWER_AVG] = { "power_average_mw", "average GPU power" },
	[PERF_POWER_INST] = { "power_instant_mw", "instant GPU power" },
	[PERF_POWER_LIMIT] = { "power_limit_mw", "enforced GPU power limit" },
};

struct perf_node {
	struct drm618_nouveau_perf	*pn_perf;
	enum perf_value			pn_value;
};

struct drm618_nouveau_perf {
	struct nvkm_gsp		*gsp;
	struct device		*dev;
	struct nv00de_shared_data *data;
	dma_addr_t		dma;
	struct sysctllog	*log;
	/* orders the requests of sysctl with suspend and resume */
	kmutex_t		lock;
	bool			stopped;	/* suspended */
	bool			shared;		/* the firmware has the page */
	struct drm618_nouveau_perf_keep set;	/* what the user asked for */
	int			level_error;	/* no domain answered */
	/* what the firmware was last asked for */
	int			sent_mode;
	time_t			sent_end;	/* time_uptime */
	int			requests;	/* boost requests sent */
	/* submitted work */
	struct nouveau_drm	*drm;
	struct workqueue_struct	*wq;
	struct delayed_work	hold_work;
	unsigned long		last_submit;	/* jiffies, atomic */
	bool			holding;	/* atomic */
	struct perf_node	nodes[PERF_NVALUES];
};

/*
 * Send a control and see the status of the firmware: nvkm_gsp_rm_ctrl_wr()
 * asks for no reply, and then a refusal reads as success.
 */
static int
perf_ctrl_wr(struct nvkm_gsp_object *subdev, void *params, size_t size)
{
	int ret;

	ret = nvkm_gsp_rm_ctrl_push(subdev, &params, size);
	if (!IS_ERR_OR_NULL(params))
		nvkm_gsp_rm_ctrl_done(subdev, params);
	return -ret;
}

/* Copy a record that the firmware may be writing. */
static int
perf_record(const void *record, void *copy, size_t len)
{
	const volatile uint64_t *stamp = record;
	uint64_t seq;
	int i;

	for (i = 0; i < 10; i++) {
		seq = *stamp;
		if (!RUSD_SEQ_DATA_VALID(seq))
			continue;
		membar_consumer();
		memcpy(copy, record, len);
		membar_consumer();
		if (*stamp == seq)
			return 0;
	}
	return *stamp == 0 ? ENODATA : EAGAIN;
}

#define	PERF_RECORD(field, copy)					\
	perf_record(&perf->data->field, &(copy), sizeof(copy))

static int
perf_value(struct drm618_nouveau_perf *perf, enum perf_value what, int *value)
{
	struct rusd_clk_infos clk;
	struct rusd_pstate pstate;
	struct rusd_throttle throttle;
	struct rusd_utilization util;
	struct rusd_temperature temp;
	struct rusd_power power;
	struct rusd_power_limits limits;
	int error;

	switch (what) {
	case PERF_CLK_GRAPHICS:
	case PERF_CLK_MEMORY:
	case PERF_CLK_VIDEO:
	case PERF_CLK_SM:
		if ((error = PERF_RECORD(clkPublicDomainInfos, clk)) == 0)
			*value = clk.targetClkMHz[what - PERF_CLK_GRAPHICS];
		return error;
	case PERF_PSTATE:
		if ((error = PERF_RECORD(perfCurrentPstate, pstate)) == 0) {
			if (pstate.currentPstate == 0)
				return ENODATA;
			*value = ffs(pstate.currentPstate) - 1;
		}
		return error;
	case PERF_THROTTLE:
		if ((error = PERF_RECORD(clkThrottleReason, throttle)) == 0)
			*value = throttle.reasonMask;
		return error;
	case PERF_GPU_BUSY:
	case PERF_MEM_BUSY:
		if ((error = PERF_RECORD(perfDevUtil, util)) == 0)
			*value = what == PERF_GPU_BUSY ?
			    util.gpuPercentBusy : util.memoryPercentBusy;
		return error;
	case PERF_TEMP:
		if ((error = PERF_RECORD(temperatures[0], temp)) == 0)
			*value = temp.temperature / 256;
		return error;
	case PERF_POWER_AVG:
		if ((error = PERF_RECORD(avgPowerUsage, power)) == 0)
			*value = power.gpuPower;
		return error;
	case PERF_POWER_INST:
		if ((error = PERF_RECORD(instPowerUsage, power)) == 0)
			*value = power.gpuPower;
		return error;
	case PERF_POWER_LIMIT:
		if ((error = PERF_RECORD(powerLimitGpu, limits)) == 0)
			*value = limits.enforcedmW;
		return error;
	default:
		return EINVAL;
	}
}

static int
perf_sysctl(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	const struct perf_node *pn = node.sysctl_data;
	int value = 0, error;

	error = perf_value(pn->pn_perf, pn->pn_value, &value);
	if (error)
		return error;
	node.sysctl_data = &value;
	return sysctl_lookup(SYSCTLFN_CALL(&node));
}

/* One domain a time: a domain the firmware does not know fails the call. */
static int
perf_level_clock(struct drm618_nouveau_perf *perf, uint32_t domain,
    struct nv_perf_clk *clk)
{
	struct nvkm_gsp_object *subdev = &perf->gsp->internal.device.subdevice;
	struct nv_perf_level_params *params;
	int ret;

	params = nvkm_gsp_rm_ctrl_get(subdev,
	    NV2080_CTRL_CMD_PERF_GET_LEVEL_INFO_V2, sizeof(*params));
	if (IS_ERR_OR_NULL(params))
		return params == NULL ? EIO : -PTR_ERR(params);
	memset(params, 0, sizeof(*params));
	params->level = perf->set.level;
	params->perfGetClkInfoList[0].domain = domain;
	params->perfGetClkInfoListSize = 1;
	ret = nvkm_gsp_rm_ctrl_push(subdev, &params, sizeof(*params));
	if (ret == 0)
		*clk = params->perfGetClkInfoList[0];
	if (!IS_ERR_OR_NULL(params))
		nvkm_gsp_rm_ctrl_done(subdev, params);
	return -ret;
}

static int
perf_boost_send(struct drm618_nouveau_perf *perf, int mode, int seconds)
{
	struct nvkm_gsp_object *subdev = &perf->gsp->internal.device.subdevice;
	struct nv_perf_boost_params *params;
	int error;

	params = nvkm_gsp_rm_ctrl_get(subdev,
	    NV2080_CTRL_CMD_INTERNAL_PERF_BOOST_SET_2X, sizeof(*params));
	if (IS_ERR_OR_NULL(params))
		return params == NULL ? EIO : -PTR_ERR(params);
	memset(params, 0, sizeof(*params));
	params->flags = mode;
	params->duration = seconds;
	error = perf_ctrl_wr(subdev, params, sizeof(*params));
	if (error == 0) {
		perf->sent_mode = mode;
		perf->sent_end = mode != 0 ? time_uptime + seconds : 0;
		perf->requests++;
	}
	return error;
}

static int
perf_boost_left(const struct drm618_nouveau_perf *perf)
{
	const time_t now = time_uptime;

	return perf->set.boost_end > now ? perf->set.boost_end - now : 0;
}

/*
 * Bring the request at the firmware in line: the boost of the user comes
 * first, then the hold for submitted work.  Sends only on a change or shortly
 * before the running request ends, unless the caller forces it.
 */
static int
perf_apply(struct drm618_nouveau_perf *perf, bool force)
{
	const time_t now = time_uptime;
	int mode = NV_PERF_BOOST_CLEAR, seconds = 0, left;

	KASSERT(mutex_owned(&perf->lock));
	if (perf->stopped)
		return 0;
	left = perf_boost_left(perf);
	if (left != 0) {
		mode = NV_PERF_BOOST_TO_MAX;
		seconds = left;
	} else if (atomic_load_relaxed(&perf->holding) &&
	    perf->set.hold_mode != NV_PERF_BOOST_CLEAR) {
		mode = perf->set.hold_mode;
		seconds = HOLD_SLICE_S;
	}
	/* A request that ran out needs no end. */
	if (perf->sent_end <= now)
		perf->sent_mode = NV_PERF_BOOST_CLEAR;
	if (!force && mode == perf->sent_mode &&
	    (mode == NV_PERF_BOOST_CLEAR || perf->sent_end >= now + seconds ||
	    perf->sent_end - now > HOLD_MARGIN_S))
		return 0;
	if (mode == NV_PERF_BOOST_CLEAR &&
	    perf->sent_mode == NV_PERF_BOOST_CLEAR)
		return 0;
	return perf_boost_send(perf, mode, seconds);
}

/* The boost of the user; the lock is held. */
static void
perf_apply_or_drop(struct drm618_nouveau_perf *perf)
{
	int error;

	error = perf_apply(perf, false);
	if (error != 0) {
		perf->set.boost_end = 0;
		dev_err(perf->dev, "the boost was not restored: %d\n", error);
	}
}

static void
perf_hold_work(struct work_struct *work)
{
	struct drm618_nouveau_perf *perf = container_of(to_delayed_work(work),
	    struct drm618_nouveau_perf, hold_work);
	unsigned long limit;
	bool holding;
	int error;

	mutex_enter(&perf->lock);
	if (perf->stopped)
		goto out;
	limit = msecs_to_jiffies(perf->set.hold_ms);
	holding = perf->set.hold_mode != NV_PERF_BOOST_CLEAR &&
	    jiffies - atomic_load_relaxed(&perf->last_submit) < limit;
	atomic_store_relaxed(&perf->holding, holding);
	if (!holding) {
		/* A submission from here on queues the item again. */
		membar_sync();
		holding = perf->set.hold_mode != NV_PERF_BOOST_CLEAR &&
		    jiffies - atomic_load_relaxed(&perf->last_submit) < limit;
		atomic_store_relaxed(&perf->holding, holding);
	}
	error = perf_apply(perf, false);
	/* EBUSY is the firmware's "try again". */
	if (error != 0 && error != EBUSY && holding) {
		/* Do not repeat a refused request with each frame. */
		dev_err(perf->dev, "clock hold off: %d\n", error);
		perf->set.hold_mode = NV_PERF_BOOST_CLEAR;
		atomic_store_relaxed(&perf->holding, false);
		holding = false;
	}
	/* Come back while holding, or for a request that did not go. */
	if (holding || error == EBUSY ||
	    (error != 0 && perf->sent_mode != NV_PERF_BOOST_CLEAR)) {
		queue_delayed_work(perf->wq, &perf->hold_work,
		    msecs_to_jiffies(HOLD_CHECK_MS));
	}
out:
	mutex_exit(&perf->lock);
}

/*
 * The device whose submissions hold its clocks.  A submission runs without a
 * lock of this file: the users count lets a detach wait for it.
 */
static struct drm618_nouveau_perf *volatile perf_hooked;
static volatile u_int perf_hook_users;

void
drm618_nouveau_perf_submit(struct nouveau_drm *drm)
{
	struct drm618_nouveau_perf *perf;

	atomic_inc_uint(&perf_hook_users);
	membar_sync();
	perf = atomic_load_acquire(&perf_hooked);
	if (perf != NULL && perf->drm == drm) {
		atomic_store_relaxed(&perf->last_submit, jiffies);
		membar_sync();
		if (!atomic_load_relaxed(&perf->holding) &&
		    perf->set.hold_mode != NV_PERF_BOOST_CLEAR)
			queue_delayed_work(perf->wq, &perf->hold_work, 0);
	}
	membar_release();
	atomic_dec_uint(&perf_hook_users);
}

static void
perf_unhook(struct drm618_nouveau_perf *perf)
{

	(void)atomic_cas_ptr(&perf_hooked, perf, NULL);
	membar_sync();
	while (atomic_load_acquire(&perf_hook_users) != 0)
		kpause("nvperf", false, 1, NULL);
}

static int
perf_sysctl_boost(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct drm618_nouveau_perf *perf = node.sysctl_data;
	int seconds = perf_boost_left(perf), error;
	time_t end;

	node.sysctl_data = &seconds;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	/* With newlen 0 the lookup checked no permission to write. */
	if (error != 0 || newp == NULL || newlen == 0)
		return error;
	if (seconds < 0 || seconds > NV_PERF_BOOST_DURATION_MAX)
		return EINVAL;
	mutex_enter(&perf->lock);
	if (perf->stopped) {
		error = EAGAIN;
	} else {
		end = perf->set.boost_end;
		perf->set.boost_end = seconds ? time_uptime + seconds : 0;
		/* Forced: a shorter time must replace a longer request. */
		error = perf_apply(perf, true);
		if (error != 0)
			perf->set.boost_end = end;
	}
	mutex_exit(&perf->lock);
	return error;
}

static int
perf_sysctl_hold_mode(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct drm618_nouveau_perf *perf = node.sysctl_data;
	int mode = perf->set.hold_mode, error;

	node.sysctl_data = &mode;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error != 0 || newp == NULL || newlen == 0)
		return error;
	if (mode < NV_PERF_BOOST_CLEAR || mode > NV_PERF_BOOST_TO_MAX)
		return EINVAL;
	mutex_enter(&perf->lock);
	perf->set.hold_mode = mode;
	if (mode == NV_PERF_BOOST_CLEAR)
		atomic_store_relaxed(&perf->holding, false);
	error = perf_apply(perf, false);
	mutex_exit(&perf->lock);
	return error;
}

static int
perf_sysctl_hold_ms(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct drm618_nouveau_perf *perf = node.sysctl_data;
	int ms = perf->set.hold_ms, error;

	node.sysctl_data = &ms;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error != 0 || newp == NULL || newlen == 0)
		return error;
	if (ms < HOLD_MS_MIN || ms > HOLD_MS_MAX)
		return EINVAL;
	mutex_enter(&perf->lock);
	perf->set.hold_ms = ms;
	mutex_exit(&perf->lock);
	return 0;
}

/* What the firmware is asked for now: 0 nothing. */
static int
perf_sysctl_requested(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct drm618_nouveau_perf *perf = node.sysctl_data;
	int mode = perf->sent_end > time_uptime ? perf->sent_mode : 0;

	node.sysctl_data = &mode;
	return sysctl_lookup(SYSCTLFN_CALL(&node));
}

static int
perf_sysctl_level(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct drm618_nouveau_perf *perf = node.sysctl_data;
	int level = perf->set.level, error;

	node.sysctl_data = &level;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error != 0 || newp == NULL || newlen == 0)
		return error;
	if (level < 0 || level > 15)
		return EINVAL;
	mutex_enter(&perf->lock);
	perf->set.level = level;
	perf->level_error = 0;
	mutex_exit(&perf->lock);
	return 0;
}

/* The text of "clocks"; the lock is held. */
static int
perf_clocks_text(struct drm618_nouveau_perf *perf, char *text, size_t size)
{
	size_t used = 0;
	int error, first = 0;
	unsigned i;

	KASSERT(mutex_owned(&perf->lock));
	if (perf->stopped)
		return EAGAIN;
	if (perf->level_error != 0)
		return perf->level_error;
	for (i = 0; i < __arraycount(perf_domains) && used < size; i++) {
		struct nv_perf_clk clk;

		error = perf_level_clock(perf, perf_domains[i].domain, &clk);
		/* No answer at all: each further request would time out. */
		if (error == ETIMEDOUT || error == ENOMEM || error == EIO)
			return error;
		if (error != 0) {
			if (first == 0)
				first = error;
			continue;
		}
		used += snprintf(text + used, size - used,
		    "%s current %u default %u min %u max %u\n",
		    perf_domains[i].name, clk.currentFreq, clk.defaultFreq,
		    clk.minFreq, clk.maxFreq);
	}
	if (used == 0) {
		/* Do not ask again until clock_level is written. */
		perf->level_error = first != 0 ? first : EIO;
		return perf->level_error;
	}
	return 0;
}

static int
perf_sysctl_clocks(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct drm618_nouveau_perf *perf = node.sysctl_data;
	const size_t size = PERF_CLOCKS_SIZE;
	char *text;
	int error;

	text = kmem_zalloc(size, KM_SLEEP);
	mutex_enter(&perf->lock);
	error = perf_clocks_text(perf, text, size);
	mutex_exit(&perf->lock);
	if (error == 0) {
		node.sysctl_data = text;
		node.sysctl_size = size;
		error = sysctl_lookup(SYSCTLFN_CALL(&node));
	}
	kmem_free(text, size);
	return error;
}

static int
perf_poll(struct nvkm_gsp *gsp, u64 mask)
{
	struct nvkm_gsp_object *subdev = &gsp->internal.device.subdevice;
	struct nv_rusd_poll_params *params;

	params = nvkm_gsp_rm_ctrl_get(subdev,
	    NV2080_CTRL_CMD_INTERNAL_USER_SHARED_DATA_SET_DATA_POLL,
	    sizeof(*params));
	if (IS_ERR_OR_NULL(params))
		return params == NULL ? EIO : -PTR_ERR(params);
	*params = (struct nv_rusd_poll_params){
		.polledDataMask = mask,
		.pollFrequencyMs = POLL_MS,
	};
	return perf_ctrl_wr(subdev, params, sizeof(*params));
}

static int
perf_page(struct nvkm_gsp *gsp, u64 addr)
{
	struct nvkm_gsp_object *subdev = &gsp->internal.device.subdevice;
	struct nv_rusd_init_params *params;

	params = nvkm_gsp_rm_ctrl_get(subdev,
	    NV2080_CTRL_CMD_INTERNAL_INIT_USER_SHARED_DATA, sizeof(*params));
	if (IS_ERR_OR_NULL(params))
		return params == NULL ? EIO : -PTR_ERR(params);
	params->physAddr = addr;
	return perf_ctrl_wr(subdev, params, sizeof(*params));
}

static int
perf_sysctl_create(struct drm618_nouveau_perf *perf, device_t self)
{
	const struct sysctlnode *root = NULL;
	unsigned i;
	int error;

	error = sysctl_createv(&perf->log, 0, NULL, &root, 0,
	    CTLTYPE_NODE, device_xname(self),
	    SYSCTL_DESCR("NVIDIA GPU telemetry"), NULL, 0, NULL, 0,
	    CTL_HW, CTL_CREATE, CTL_EOL);
	for (i = 0; error == 0 && i < PERF_NVALUES; i++) {
		perf->nodes[i] = (struct perf_node){ perf, i };
		error = sysctl_createv(&perf->log, 0, &root, NULL,
		    CTLFLAG_READONLY, CTLTYPE_INT, perf_nodes[i].name,
		    SYSCTL_DESCR(perf_nodes[i].descr), perf_sysctl, 0,
		    (void *)&perf->nodes[i], 0, CTL_CREATE, CTL_EOL);
	}
	if (error == 0)
		error = sysctl_createv(&perf->log, 0, &root, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "clock_level",
		    SYSCTL_DESCR("performance level that clocks reads"),
		    perf_sysctl_level, 0, (void *)perf, 0, CTL_CREATE,
		    CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&perf->log, 0, &root, NULL,
		    CTLFLAG_READONLY | CTLFLAG_PRIVATE, CTLTYPE_STRING,
		    "clocks",
		    SYSCTL_DESCR("clock domains of clock_level, raw values"),
		    perf_sysctl_clocks, 0, (void *)perf,
		    PERF_CLOCKS_SIZE, CTL_CREATE,
		    CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&perf->log, 0, &root, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "boost_seconds",
		    SYSCTL_DESCR("hold the highest P-state for so long"),
		    perf_sysctl_boost, 0, (void *)perf, 0, CTL_CREATE,
		    CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&perf->log, 0, &root, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "hold_mode",
		    SYSCTL_DESCR("clocks while work runs: 0 free, "
		    "1 one level up, 2 highest"),
		    perf_sysctl_hold_mode, 0, (void *)perf, 0, CTL_CREATE,
		    CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&perf->log, 0, &root, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "hold_ms",
		    SYSCTL_DESCR("idle time that ends the hold"),
		    perf_sysctl_hold_ms, 0, (void *)perf, 0, CTL_CREATE,
		    CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&perf->log, 0, &root, NULL,
		    CTLFLAG_READONLY, CTLTYPE_INT, "boost_requested",
		    SYSCTL_DESCR("boost the firmware is asked for now"),
		    perf_sysctl_requested, 0, (void *)perf, 0, CTL_CREATE,
		    CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&perf->log, 0, &root, NULL,
		    CTLFLAG_READONLY, CTLTYPE_INT, "boost_requests",
		    SYSCTL_DESCR("boost requests sent"), NULL, 0,
		    &perf->requests, 0, CTL_CREATE, CTL_EOL);
	return error;
}

/* Give the page to the firmware and start the polling. */
static int
perf_start(struct drm618_nouveau_perf *perf)
{
	int error;

	memset(perf->data, 0, PAGE_SIZE);
	/*
	 * A request that timed out may still be served: from here on the page
	 * is the firmware's until it gives it back.
	 */
	perf->shared = true;
	error = perf_page(perf->gsp, perf->dma);
	if (error != 0)
		return error;
	return perf_poll(perf->gsp, POLL_MASK);
}

/* End the boost and take the page back; the lock is held. */
static void
perf_stop(struct drm618_nouveau_perf *perf)
{

	KASSERT(mutex_owned(&perf->lock));
	if (perf->stopped)
		return;
	perf->stopped = true;
	atomic_store_relaxed(&perf->holding, false);
	if (perf->sent_mode != NV_PERF_BOOST_CLEAR &&
	    perf->sent_end > time_uptime)
		(void)perf_boost_send(perf, NV_PERF_BOOST_CLEAR, 0);
	perf->sent_mode = NV_PERF_BOOST_CLEAR;
	perf->sent_end = 0;
	if (perf->shared) {
		(void)perf_poll(perf->gsp, 0);
		if (perf_page(perf->gsp, 0) == 0)
			perf->shared = false;
	}
}

static void
perf_free(struct drm618_nouveau_perf *perf)
{

	/*
	 * The firmware may still write a page that it did not give back.  Leave
	 * it to the DMA release of the device, after the firmware is unloaded.
	 */
	if (perf->shared)
		dev_err(perf->dev, "the firmware keeps the telemetry page\n");
	else
		dma_free_coherent(perf->dev, PAGE_SIZE, perf->data, perf->dma);
	if (perf->wq != NULL)
		destroy_workqueue(perf->wq);
	mutex_destroy(&perf->lock);
	kmem_free(perf, sizeof(*perf));
}

struct drm618_nouveau_perf *
drm618_nouveau_perf_attach(struct nouveau_drm *drm, device_t self,
    const struct drm618_nouveau_perf_keep *keep)
{
	struct nvkm_gsp *gsp = nvxx_device(drm)->gsp;
	struct drm618_nouveau_perf *perf;
	int error;

	if (!nvkm_gsp_rm(gsp) || !gsp->running)
		return NULL;
	perf = kmem_zalloc(sizeof(*perf), KM_SLEEP);
	perf->gsp = gsp;
	perf->dev = drm->dev->dev;
	perf->drm = drm;
	perf->set = *keep;
	if (!perf->set.valid) {
		perf->set.valid = true;
		perf->set.hold_mode = NV_PERF_BOOST_TO_MAX;
		perf->set.hold_ms = HOLD_MS_DEFAULT;
	}
	INIT_DELAYED_WORK(&perf->hold_work, perf_hold_work);
	mutex_init(&perf->lock, MUTEX_DEFAULT, IPL_NONE);
	perf->data = dma_alloc_coherent(perf->dev, PAGE_SIZE, &perf->dma,
	    GFP_KERNEL);
	if (perf->data == NULL) {
		mutex_destroy(&perf->lock);
		kmem_free(perf, sizeof(*perf));
		return NULL;
	}
	error = perf_start(perf);
	if (error == 0) {
		perf->wq = alloc_ordered_workqueue("nvperf", 0);
		if (perf->wq == NULL)
			error = ENOMEM;
	}
	if (error == 0) {
		error = perf_sysctl_create(perf, self);
		if (error != 0)
			sysctl_teardown(&perf->log);
	}
	mutex_enter(&perf->lock);
	if (error != 0) {
		dev_err(perf->dev, "no telemetry: %d\n", error);
		perf_stop(perf);
	} else {
		perf_apply_or_drop(perf);
	}
	mutex_exit(&perf->lock);
	if (error != 0) {
		perf_free(perf);
		return NULL;
	}
	/* Only one device has its submissions followed. */
	(void)atomic_cas_ptr(&perf_hooked, NULL, perf);
	return perf;
}

void
drm618_nouveau_perf_suspend(struct drm618_nouveau_perf *perf)
{

	if (perf == NULL)
		return;
	mutex_enter(&perf->lock);
	perf_stop(perf);
	mutex_exit(&perf->lock);
}

void
drm618_nouveau_perf_resume(struct drm618_nouveau_perf *perf)
{

	if (perf == NULL)
		return;
	mutex_enter(&perf->lock);
	perf->stopped = false;
	if (perf_start(perf) != 0)
		dev_err(perf->dev, "telemetry stopped at resume\n");
	perf_apply_or_drop(perf);
	mutex_exit(&perf->lock);
}

void
drm618_nouveau_perf_detach(struct drm618_nouveau_perf *perf,
    struct drm618_nouveau_perf_keep *keep)
{

	if (perf == NULL)
		return;
	perf_unhook(perf);
	/* No handler runs after the teardown. */
	sysctl_teardown(&perf->log);
	mutex_enter(&perf->lock);
	perf_stop(perf);
	*keep = perf->set;
	mutex_exit(&perf->lock);
	/* A stopped device queues no further work. */
	cancel_delayed_work_sync(&perf->hold_work);
	perf_free(perf);
}
