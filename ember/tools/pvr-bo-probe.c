/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

/*
 * Origin: EmberBSD (AI-assisted); time of the PowerVR buffer ioctls.
 * It creates, maps, unmaps and closes buffers of several sizes and prints
 * the median and the maximum of each step.  It needs a render node only.
 *
 * pvr-bo-probe [gap-ms]: sleep gap-ms before each timed step, so that the
 * CPUs are idle as between two frames.  The default 0 runs back to back.
 *
 * Build for the device with -Isys/external/bsd/drm2/powervr and
 * -idirafter sys/external/bsd/drm2/dist/include/uapi.
 */

#include <sys/types.h>
#include <sys/ioctl.h>

#include <err.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "pvr_drm.h"

#define ROUNDS	32
/* A group holds its buffers at once: at most this much memory. */
#define GROUP_MAX	(UINT64_C(32) * 1024 * 1024)
/* The general heap, see pvr_heap.c.  Each round has its own window. */
#define VA_BASE	UINT64_C(0x8000000000)
#define VA_STEP	UINT64_C(0x1000000)

enum { CREATE, MAP, UNMAP, CLOSE, NSTEPS };

static int gap_ms;

static uint64_t
now_us(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		err(1, "clock_gettime");
	return (uint64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static uint32_t
timed(int fd, unsigned long cmd, void *arg, const char *name)
{
	uint64_t start;

	if (gap_ms != 0)
		(void)usleep(gap_ms * 1000);
	start = now_us();
	if (ioctl(fd, cmd, arg) != 0)
		err(1, "%s", name);
	return (uint32_t)(now_us() - start);
}

static int
compare(const void *a, const void *b)
{
	const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;

	return x < y ? -1 : x > y;
}

/*
 * The buffers of one group stay allocated until the group is done, so a
 * creation cannot take the pages that the previous round just released.
 */
static void
group(int fd, uint32_t vm, uint64_t size, uint64_t flags, const char *kind)
{
	static uint32_t us[NSTEPS][ROUNDS];
	uint32_t handle[ROUNDS];
	const int n = size * ROUNDS > GROUP_MAX ? GROUP_MAX / size : ROUNDS;
	int i, step;

	for (i = 0; i < n; i++) {
		struct drm_pvr_ioctl_create_bo_args create = {
			.size = size, .flags = flags,
		};

		us[CREATE][i] = timed(fd, DRM_IOCTL_PVR_CREATE_BO, &create,
		    "CREATE_BO");
		handle[i] = create.handle;
	}
	for (i = 0; i < n; i++) {
		struct drm_pvr_ioctl_vm_map_args map = {
			.vm_context_handle = vm,
			.device_addr = VA_BASE + i * VA_STEP,
			.handle = handle[i], .size = size,
		};

		us[MAP][i] = timed(fd, DRM_IOCTL_PVR_VM_MAP, &map, "VM_MAP");
	}
	for (i = 0; i < n; i++) {
		struct drm_pvr_ioctl_vm_unmap_args unmap = {
			.vm_context_handle = vm,
			.device_addr = VA_BASE + i * VA_STEP, .size = size,
		};

		us[UNMAP][i] = timed(fd, DRM_IOCTL_PVR_VM_UNMAP, &unmap,
		    "VM_UNMAP");
	}
	for (i = 0; i < n; i++) {
		struct drm_gem_close close_args = { .handle = handle[i] };

		us[CLOSE][i] = timed(fd, DRM_IOCTL_GEM_CLOSE, &close_args,
		    "GEM_CLOSE");
	}
	printf("%8ju KB %-8s", (uintmax_t)(size / 1024), kind);
	for (step = 0; step < NSTEPS; step++) {
		qsort(us[step], n, sizeof(us[step][0]), compare);
		printf("  %7u %7u", us[step][n / 2], us[step][n - 1]);
	}
	printf("\n");
	(void)fflush(stdout);
}

int
main(int argc, char **argv)
{
	static const uint64_t sizes[] = {
		4096, 16384, 65536, 131072, 1048576, 4194304,
	};
	struct drm_pvr_ioctl_create_vm_context_args vm = { 0 };
	uint64_t start;
	size_t i;
	int fd;

	if (argc > 2)
		errx(2, "usage: pvr-bo-probe [gap-ms]");
	if (argc == 2)
		gap_ms = atoi(argv[1]);
	fd = open("/dev/dri/renderD128", O_RDWR);
	if (fd < 0)
		err(1, "/dev/dri/renderD128");
	if (ioctl(fd, DRM_IOCTL_PVR_CREATE_VM_CONTEXT, &vm) != 0)
		err(1, "CREATE_VM_CONTEXT");
	/* Let the governor raise the rate before the first sample. */
	for (start = now_us(); now_us() - start < 100000;)
		continue;
	printf("gap %d ms, up to %d buffers per group; microseconds, median max\n",
	    gap_ms, ROUNDS);
	printf("    size    kind      CREATE_BO        VM_MAP          "
	    "VM_UNMAP        GEM_CLOSE\n");
	for (i = 0; i < __arraycount(sizes); i++) {
		group(fd, vm.handle, sizes[i],
		    DRM_PVR_BO_ALLOW_CPU_USERSPACE_ACCESS, "wc");
		group(fd, vm.handle, sizes[i],
		    DRM_PVR_BO_ALLOW_CPU_USERSPACE_ACCESS |
		    DRM_PVR_BO_EMBER_CPU_CACHED, "cached");
		group(fd, vm.handle, sizes[i], 0, "gpu");
	}
	return 0;
}
