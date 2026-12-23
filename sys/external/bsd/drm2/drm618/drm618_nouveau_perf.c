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
 * hw.<device>.clocks asks the firmware for the clock domains of the
 * performance level clock_level.  The open headers give no domain numbers: the
 * first read asks for each domain bit and keeps the ones that are answered.
 * The values are printed as they come.  Only the superuser reads it: each
 * refused request costs a message of the driver.
 *
 * A write of N to boost_seconds asks the firmware to hold the highest P-state
 * for N seconds, 0 ends the request; a read gives the seconds that are left.
 * The request always has an end, so a forgotten one expires.  It sets no
 * voltage and lifts no power or temperature limit: the firmware keeps them,
 * and clk_limit_reasons shows which one holds the clocks down.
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

#include <nvkm/subdev/gsp.h>

#include <drm618_nouveau_perf.h>
#include <drm618_nouveau_perf_abi.h>

#include "nouveau_drv.h"

#define	POLL_MS		500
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
	uint32_t		domains;	/* the ones answered for */
	int			level_error;	/* no domain answered */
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
perf_boost_send(struct drm618_nouveau_perf *perf, int seconds)
{
	struct nvkm_gsp_object *subdev = &perf->gsp->internal.device.subdevice;
	struct nv_perf_boost_params *params;

	params = nvkm_gsp_rm_ctrl_get(subdev,
	    NV2080_CTRL_CMD_INTERNAL_PERF_BOOST_SET_2X, sizeof(*params));
	if (IS_ERR_OR_NULL(params))
		return params == NULL ? EIO : -PTR_ERR(params);
	memset(params, 0, sizeof(*params));
	params->flags = seconds ? NV_PERF_BOOST_TO_MAX : NV_PERF_BOOST_CLEAR;
	params->duration = seconds;
	return perf_ctrl_wr(subdev, params, sizeof(*params));
}

static int
perf_boost_left(const struct drm618_nouveau_perf *perf)
{
	const time_t now = time_uptime;

	return perf->set.boost_end > now ? perf->set.boost_end - now : 0;
}

static int
perf_sysctl_boost(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct drm618_nouveau_perf *perf = node.sysctl_data;
	int seconds = perf_boost_left(perf), error;

	node.sysctl_data = &seconds;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	/* With newlen 0 the lookup checked no permission to write. */
	if (error != 0 || newp == NULL || newlen == 0)
		return error;
	if (seconds < 0 || seconds > NV_PERF_BOOST_DURATION_MAX)
		return EINVAL;
	mutex_enter(&perf->lock);
	error = perf->stopped ? EAGAIN : perf_boost_send(perf, seconds);
	if (error == 0)
		perf->set.boost_end = seconds ? time_uptime + seconds : 0;
	mutex_exit(&perf->lock);
	return error;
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
	perf->domains = 0;
	perf->level_error = 0;
	mutex_exit(&perf->lock);
	return 0;
}

/* The text of "clocks"; the lock is held. */
static int
perf_clocks_text(struct drm618_nouveau_perf *perf, char *text, size_t size)
{
	uint32_t answered = 0;
	size_t used = 0;
	int error, first = 0, i;

	KASSERT(mutex_owned(&perf->lock));
	if (perf->stopped)
		return EAGAIN;
	if (perf->level_error != 0)
		return perf->level_error;
	for (i = 0; i < NV2080_CTRL_PERF_CLK_MAX_DOMAINS; i++) {
		const uint32_t domain = 1U << i;
		struct nv_perf_clk clk;

		if (perf->domains != 0 && (perf->domains & domain) == 0)
			continue;
		error = perf_level_clock(perf, domain, &clk);
		/* No answer at all: each further request would time out. */
		if (error == ETIMEDOUT || error == ENOMEM || error == EIO)
			return error;
		if (error != 0) {
			if (first == 0)
				first = error;
			continue;
		}
		answered |= domain;
		used += snprintf(text + used, size - used,
		    "domain 0x%08x current %u default %u min %u max %u\n",
		    domain, clk.currentFreq, clk.defaultFreq, clk.minFreq,
		    clk.maxFreq);
		if (used >= size)
			break;
	}
	if (answered == 0) {
		/* Do not ask again until clock_level is written. */
		perf->level_error = first != 0 ? first : EIO;
		return perf->level_error;
	}
	perf->domains = answered;
	return 0;
}

static int
perf_sysctl_clocks(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct drm618_nouveau_perf *perf = node.sysctl_data;
	const size_t size = NV2080_CTRL_PERF_CLK_MAX_DOMAINS * 96;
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
		    NV2080_CTRL_PERF_CLK_MAX_DOMAINS * 96, CTL_CREATE,
		    CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&perf->log, 0, &root, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "boost_seconds",
		    SYSCTL_DESCR("hold the highest P-state for so long"),
		    perf_sysctl_boost, 0, (void *)perf, 0, CTL_CREATE,
		    CTL_EOL);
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
	if (perf_boost_left(perf) != 0)
		(void)perf_boost_send(perf, 0);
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
	mutex_destroy(&perf->lock);
	kmem_free(perf, sizeof(*perf));
}

/* Ask again for what is left of a boost; the lock is held. */
static void
perf_boost_again(struct drm618_nouveau_perf *perf)
{
	const int left = perf_boost_left(perf);
	int error;

	KASSERT(mutex_owned(&perf->lock));
	if (left == 0)
		return;
	error = perf_boost_send(perf, left);
	if (error != 0) {
		perf->set.boost_end = 0;
		dev_err(perf->dev, "the boost was not restored: %d\n", error);
	}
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
	perf->set = *keep;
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
		error = perf_sysctl_create(perf, self);
		if (error != 0)
			sysctl_teardown(&perf->log);
	}
	mutex_enter(&perf->lock);
	if (error != 0) {
		dev_err(perf->dev, "no telemetry: %d\n", error);
		perf_stop(perf);
	} else {
		perf_boost_again(perf);
	}
	mutex_exit(&perf->lock);
	if (error != 0) {
		perf_free(perf);
		return NULL;
	}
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
	perf_boost_again(perf);
	mutex_exit(&perf->lock);
}

void
drm618_nouveau_perf_detach(struct drm618_nouveau_perf *perf,
    struct drm618_nouveau_perf_keep *keep)
{

	if (perf == NULL)
		return;
	/* No handler runs after the teardown. */
	sysctl_teardown(&perf->log);
	mutex_enter(&perf->lock);
	perf_stop(perf);
	*keep = perf->set;
	mutex_exit(&perf->lock);
	perf_free(perf);
}
