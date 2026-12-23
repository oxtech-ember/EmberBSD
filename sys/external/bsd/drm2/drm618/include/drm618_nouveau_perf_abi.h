/*
 * SPDX-FileCopyrightText: Copyright (c) 2022-2024 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: MIT
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 */

/*
 * Clocks of GSP firmware 570.144.  Layout and numbers as in
 * open-gpu-kernel-modules 570.144 (only what is used here is named):
 *  - "RM user shared data" (RUSD), a page of system memory that the firmware
 *    fills with clocks, P-state, temperature, power and the reasons of clock
 *    limits: src/common/sdk/nvidia/inc/class/cl00de.h, and its two requests
 *    in ctrl/ctrl2080/ctrl2080internal.h;
 *  - the clock domains of a performance level: ctrl/ctrl2080/ctrl2080perf.h.
 *    The header gives neither the numbers of the domains nor the unit of a
 *    frequency;
 *  - the boost request: the kernel half of NVIDIA's driver turns the public
 *    PERF_BOOST into this internal one for the firmware (kern_perf_boost.c
 *    and ctrl2080internal.h).
 */

#ifndef _DRM618_NOUVEAU_PERF_ABI_H_
#define	_DRM618_NOUVEAU_PERF_ABI_H_

#define	NV2080_CTRL_CMD_PERF_GET_LEVEL_INFO_V2			0x2080200b
#define	NV2080_CTRL_PERF_CLK_MAX_DOMAINS			32
struct nv_perf_clk {
	u32 flags;
	u32 domain;
	u32 currentFreq;
	u32 defaultFreq;
	u32 minFreq;
	u32 maxFreq;
};
struct nv_perf_level_params {
	u32 level;
	u32 flags;
	struct nv_perf_clk perfGetClkInfoList[NV2080_CTRL_PERF_CLK_MAX_DOMAINS];
	u32 perfGetClkInfoListSize;
};

#define	NV2080_CTRL_CMD_INTERNAL_PERF_BOOST_SET_2X		0x20800a9a
struct nv_perf_boost_params {
	u8 flags;		/* NvBool that holds one of the below */
	u32 duration;		/* seconds */
};
#define	NV_PERF_BOOST_CLEAR		0
#define	NV_PERF_BOOST_1LEVEL		1
#define	NV_PERF_BOOST_TO_MAX		2
#define	NV_PERF_BOOST_DURATION_MAX	3600

#define	NV2080_CTRL_CMD_INTERNAL_INIT_USER_SHARED_DATA		0x20800afe
struct nv_rusd_init_params {
	u64 physAddr;		/* 0 to de-initialize */
};

#define	NV2080_CTRL_CMD_INTERNAL_USER_SHARED_DATA_SET_DATA_POLL	0x20800aff
struct nv_rusd_poll_params {
	u64 polledDataMask __aligned(8);
	u32 pollFrequencyMs;
};

#define	NV00DE_RUSD_POLL_CLOCK		0x1
#define	NV00DE_RUSD_POLL_PERF		0x2
#define	NV00DE_RUSD_POLL_MEMORY		0x4
#define	NV00DE_RUSD_POLL_POWER		0x8
#define	NV00DE_RUSD_POLL_THERMAL	0x10

/* A record is complete when its stamp is set and, above the start, even. */
#define	RUSD_SEQ_START			0xff00000000000000ULL
#define	RUSD_SEQ_DATA_VALID(x)						\
	(((x) < RUSD_SEQ_START && (x) != 0) ||				\
	    ((x) >= RUSD_SEQ_START && ((x) & 1) == 0))

enum {
	RUSD_CLK_GRAPHICS,
	RUSD_CLK_MEMORY,
	RUSD_CLK_VIDEO,
	RUSD_CLK_SM,
	RUSD_CLK_MAX
};

struct rusd_clk_infos {
	u64 lastModifiedTimestamp;
	u32 targetClkMHz[RUSD_CLK_MAX];
};

/* reason mask bits, in the order of RUSD_CLK_THROTTLE_REASON_* */
struct rusd_throttle {
	u64 lastModifiedTimestamp;
	u32 reasonMask;
};

struct rusd_utilization {
	u64 lastModifiedTimestamp;
	u32 gpuPercentBusy;
	u32 memoryPercentBusy;
	u32 engUtil[4][2];
};

struct rusd_pstate {
	u64 lastModifiedTimestamp;
	u32 currentPstate;	/* bit n: P-state n */
};

struct rusd_power_limits {
	u64 lastModifiedTimestamp;
	u32 requestedmW;
	u32 enforcedmW;
};

struct rusd_temperature {
	u64 lastModifiedTimestamp;
	s32 temperature;	/* NvTemp: signed 24.8 fixed, degrees C */
};

struct rusd_power {
	u64 lastModifiedTimestamp;
	u32 gpuPower;		/* mW */
	u32 modulePower;
	u32 otherPower;		/* memory (average) or CPU (instant) */
};

struct nv00de_shared_data {
	u8 bar1MemoryInfo[16] __aligned(8);
	u8 pmaMemoryInfo[24] __aligned(8);
	u8 shadowErrCont[16] __aligned(8);
	u8 grInfo[16] __aligned(8);
	struct rusd_clk_infos clkPublicDomainInfos __aligned(8);
	struct rusd_throttle clkThrottleReason __aligned(8);
	struct rusd_utilization perfDevUtil __aligned(8);
	u8 memEcc[104] __aligned(8);
	struct rusd_pstate perfCurrentPstate __aligned(8);
	struct rusd_power_limits powerLimitGpu __aligned(8);
	struct rusd_temperature temperatures[2] __aligned(8);	/* GPU, HBM */
	u8 memRowRemap[40] __aligned(8);
	struct rusd_power avgPowerUsage __aligned(8);
	struct rusd_power instPowerUsage __aligned(8);
	u8 pciBusData[48] __aligned(8);
};

__CTASSERT(offsetof(struct nv00de_shared_data, clkPublicDomainInfos) == 72);
__CTASSERT(offsetof(struct nv00de_shared_data, perfCurrentPstate) == 264);
__CTASSERT(offsetof(struct nv00de_shared_data, temperatures) == 296);
__CTASSERT(offsetof(struct nv00de_shared_data, avgPowerUsage) == 368);
__CTASSERT(sizeof(struct nv00de_shared_data) == 464);

#endif	/* _DRM618_NOUVEAU_PERF_ABI_H_ */
