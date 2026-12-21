/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * Tests of the ivpu driver against the ivpu-fake QEMU device.  The jobs are
 * the test commands of that device.  Run as root:
 *
 *	ivputest [all | passive | nofirmware | bootfail | noreset]
 */

#include <sys/param.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../../../../sys/dev/pci/ivpu/ivpuio.h"

#define FJOB_MAGIC	0x424f4a46
enum { FJOB_COPY, FJOB_FAULT, FJOB_HANG, FJOB_VIOLATION };

struct fjob {
	uint32_t magic;
	uint32_t op;
	uint64_t src;
	uint64_t dst;
	uint64_t len;
};

struct bo {
	uint32_t handle;
	uint64_t vaddr;
	size_t size;
	uint8_t *map;
};

static unsigned failures, checks;

#define STEP(name)	printf("IVPU-STEP: %s\n", name)

#define CHECK(cond, ...)						\
	do {								\
		checks++;						\
		if (!(cond)) {						\
			failures++;					\
			printf("IVPU-TEST: FAIL %s:%d: ", __func__,	\
			    __LINE__);					\
			printf(__VA_ARGS__);				\
			printf("\n");					\
		}							\
	} while (0)

static int
get_int(const char *name)
{
	int val = -1;
	size_t len = sizeof(val);

	if (sysctlbyname(name, &val, &len, NULL, 0) == -1)
		return -1;
	return val;
}

static uint64_t
get_quad(const char *name)
{
	uint64_t val = 0;
	size_t len = sizeof(val);

	if (sysctlbyname(name, &val, &len, NULL, 0) == -1)
		return 0;
	return val;
}

static int
set_stage(int stage)
{

	if (sysctlbyname("hw.ivpu0.stage", NULL, NULL, &stage,
	    sizeof(stage)) == -1)
		return errno;
	return 0;
}

static int
set_int(const char *name, int val)
{

	if (sysctlbyname(name, NULL, NULL, &val, sizeof(val)) == -1)
		return errno;
	return 0;
}

/* Create /dev/ivpu0 from the major number that the kernel assigned. */
static void
make_node(void)
{
	struct kinfo_drivers *drivers;
	size_t len = 0, i;
	int mib[2] = { CTL_KERN, KERN_DRIVERS };

	if (sysctl(mib, 2, NULL, &len, NULL, 0) == -1)
		err(1, "kern.drivers");
	drivers = malloc(len);
	if (drivers == NULL || sysctl(mib, 2, drivers, &len, NULL, 0) == -1)
		err(1, "kern.drivers");
	for (i = 0; i < len / sizeof(*drivers); i++) {
		if (strcmp(drivers[i].d_name, "ivpu") != 0)
			continue;
		(void)unlink("/dev/ivpu0");
		if (mknod("/dev/ivpu0", S_IFCHR | 0600,
		    makedev(drivers[i].d_cmajor, 0)) == -1)
			err(1, "mknod");
		free(drivers);
		return;
	}
	errx(1, "no ivpu driver");
}

static int
dev_open(void)
{
	int fd = open("/dev/ivpu0", O_RDWR | O_CLOEXEC);

	if (fd == -1)
		err(1, "open /dev/ivpu0");
	return fd;
}

static uint64_t
param(int fd, uint32_t id, uint32_t index)
{
	struct ivpu_param p = { .param = id, .index = index };

	if (ioctl(fd, IVPU_IOCTL_GET_PARAM, &p) == -1)
		return ~0ULL;
	return p.value;
}

static int
bo_create(int fd, size_t size, uint32_t flags, struct bo *bo)
{
	struct ivpu_bo_create_args c = { .size = size, .flags = flags };
	struct ivpu_bo_info_args info;

	memset(bo, 0, sizeof(*bo));
	if (ioctl(fd, IVPU_IOCTL_BO_CREATE, &c) == -1)
		return errno;
	memset(&info, 0, sizeof(info));
	info.handle = c.handle;
	if (ioctl(fd, IVPU_IOCTL_BO_INFO, &info) == -1)
		return errno;
	bo->handle = c.handle;
	bo->vaddr = c.vpu_addr;
	bo->size = info.size;
	bo->map = mmap(NULL, info.size, PROT_READ | PROT_WRITE, MAP_SHARED,
	    fd, info.mmap_offset);
	if (bo->map == MAP_FAILED)
		return errno;
	return 0;
}

static void
bo_close(int fd, struct bo *bo)
{
	struct ivpu_gem_close c = { .handle = bo->handle };

	if (bo->map != NULL)
		(void)munmap(bo->map, bo->size);
	CHECK(ioctl(fd, IVPU_IOCTL_GEM_CLOSE, &c) == 0, "close: %s",
	    strerror(errno));
}

static int
submit(int fd, struct bo *cmd, const struct bo *src, const struct bo *dst,
    uint32_t op, size_t len, uint32_t priority)
{
	uint32_t handles[3] = { cmd->handle, 0, 0 };
	struct fjob job = {
		.magic = FJOB_MAGIC, .op = op, .len = len,
		.src = src != NULL ? src->vaddr : 0xdead0000ULL,
		.dst = dst != NULL ? dst->vaddr : 0,
	};
	struct ivpu_submit s = {
		.buffers_ptr = (uintptr_t)handles, .buffer_count = 1,
		.commands_offset = 64, .priority = priority,
	};

	if (src != NULL)
		handles[s.buffer_count++] = src->handle;
	if (dst != NULL)
		handles[s.buffer_count++] = dst->handle;
	memcpy(cmd->map + 64, &job, sizeof(job));
	if (ioctl(fd, IVPU_IOCTL_SUBMIT, &s) == -1)
		return errno;
	return 0;
}

static int
bo_wait(int fd, const struct bo *bo, int timeout_ms, uint32_t *status)
{
	struct ivpu_bo_wait_args w = { .handle = bo->handle };
	struct timespec ts;

	(void)clock_gettime(CLOCK_MONOTONIC, &ts);
	w.timeout_ns = ts.tv_sec * 1000000000LL + ts.tv_nsec +
	    timeout_ms * 1000000LL;
	if (ioctl(fd, IVPU_IOCTL_BO_WAIT, &w) == -1)
		return errno;
	*status = w.job_status;
	return 0;
}

/* Copy one buffer to another with a job and compare. */
static void
copy_job(int fd, uint32_t flags, size_t len, uint32_t priority,
    const char *what)
{
	struct bo cmd, src, dst;
	uint32_t status = 1234;
	size_t i;
	int error;

	CHECK(bo_create(fd, 4096, 0, &cmd) == 0, "%s: cmd", what);
	CHECK(bo_create(fd, len, flags, &src) == 0, "%s: src", what);
	CHECK(bo_create(fd, len, flags, &dst) == 0, "%s: dst", what);
	for (i = 0; i < len; i++)
		src.map[i] = (uint8_t)(i * 7 + len);
	error = submit(fd, &cmd, &src, &dst, FJOB_COPY, len, priority);
	CHECK(error == 0, "%s: submit: %s", what, strerror(error));
	error = bo_wait(fd, &cmd, 10000, &status);
	CHECK(error == 0, "%s: wait: %s", what, strerror(error));
	CHECK(status == IVPU_JOB_STATUS_SUCCESS, "%s: status %u", what,
	    status);
	CHECK(memcmp(src.map, dst.map, len) == 0, "%s: data differs", what);
	bo_close(fd, &cmd);
	bo_close(fd, &src);
	bo_close(fd, &dst);
}

/* A failing job must end as aborted and the device must come back. */
static void
failing_job(uint32_t op, const char *what)
{
	struct bo cmd;
	uint32_t status = 1234;
	int restarts = get_int("hw.ivpu0.restarts");
	int fd = dev_open();
	int error;

	STEP(what);
	CHECK(bo_create(fd, 4096, 0, &cmd) == 0, "%s: cmd", what);
	error = submit(fd, &cmd, NULL, NULL, op, 0, 0);
	CHECK(error == 0, "%s: submit: %s", what, strerror(error));
	error = bo_wait(fd, &cmd, 20000, &status);
	CHECK(error == 0, "%s: wait: %s", what, strerror(error));
	CHECK(status != IVPU_JOB_STATUS_SUCCESS, "%s: reported success", what);
	sleep(1);
	CHECK(get_int("hw.ivpu0.restarts") == restarts + 1,
	    "%s: restarts %d", what, get_int("hw.ivpu0.restarts"));
	CHECK(get_int("hw.ivpu0.stage") == 4, "%s: stage %d", what,
	    get_int("hw.ivpu0.stage"));
	bo_close(fd, &cmd);
	(void)close(fd);

	fd = dev_open();
	copy_job(fd, 0, 8192, 0, what);
	(void)close(fd);
}

static void
test_passive(void)
{
	struct bo bo, cmd;
	uint32_t status;
	int fd, error;

	STEP(__func__);

	CHECK(get_int("hw.ivpu0.stage") == 0, "stage %d",
	    get_int("hw.ivpu0.stage"));
	fd = dev_open();
	CHECK(param(fd, IVPU_PARAM_DEVICE_ID, 0) == 0xad1d, "device id");
	CHECK(param(fd, IVPU_PARAM_DEVICE_REVISION, 0) == 1, "revision");
	CHECK(bo_create(fd, 10000, 0, &bo) == 0, "create while off");
	CHECK(bo.size == 12288, "size %zu", bo.size);
	CHECK(bo.vaddr >= 0x88000000ULL, "address %#jx", (uintmax_t)bo.vaddr);
	memset(bo.map, 0x5a, bo.size);
	CHECK(bo_create(fd, 4096, 0, &cmd) == 0, "cmd");
	error = submit(fd, &cmd, NULL, NULL, FJOB_COPY, 0, 0);
	CHECK(error == ENODEV, "submit while off: %s", strerror(error));
	CHECK(bo_wait(fd, &bo, 10, &status) == 0, "wait for an idle buffer");
	CHECK(param(fd, IVPU_PARAM_ENGINE_HEARTBEAT, 0) == ~0ULL,
	    "heartbeat while off");
	bo_close(fd, &bo);
	bo_close(fd, &cmd);
	(void)close(fd);
}

static void
test_stages(void)
{
	uint64_t a, b;
	int i, error;

	STEP(__func__);

	for (i = 1; i <= 4; i++) {
		error = set_stage(i);
		CHECK(error == 0, "stage %d: %s", i, strerror(error));
		CHECK(get_int("hw.ivpu0.stage") == i, "stage %d", i);
	}
	a = get_quad("hw.ivpu0.heartbeat");
	b = get_quad("hw.ivpu0.heartbeat");
	CHECK(a != 0 && b > a, "heartbeat %ju %ju", (uintmax_t)a,
	    (uintmax_t)b);
}

static void
test_jobs(void)
{
	struct bo cmd, src, dst, big;
	uint32_t status;
	int restarts;
	uint64_t done;
	int fd, i, error, child, wstatus;

	STEP(__func__);

	fd = dev_open();
	CHECK(param(fd, IVPU_PARAM_FW_API_VERSION, 4) == ((3 << 16) | 43),
	    "job API version");
	CHECK(param(fd, IVPU_PARAM_CAPABILITIES, IVPU_CAP_DMA_MEMORY_RANGE)
	    == 1, "DMA capability");
	CHECK(param(fd, IVPU_PARAM_CAPABILITIES, IVPU_CAP_MANAGE_CMDQ) == 0,
	    "queue capability");
	CHECK(param(fd, IVPU_PARAM_CORE_CLOCK_RATE, 0) == 1300000000ULL,
	    "clock %ju",
	    (uintmax_t)param(fd, IVPU_PARAM_CORE_CLOCK_RATE, 0));

	copy_job(fd, 0, 4096, 0, "one page");
	copy_job(fd, 0, 3 * 1024 * 1024 + 4096, 0, "several page tables");
	copy_job(fd, IVPU_BO_HIGH_MEM, 65536, 0, "SHAVE range");
	copy_job(fd, IVPU_BO_DMA_MEM, 65536, 0, "DMA range");
	for (i = 0; i <= 4; i++)
		copy_job(fd, 0, 8192, i, "priority");

	/* More jobs than one queue holds, in two processes. */
	done = get_quad("hw.ivpu0.jobs");
	child = fork();
	if (child == 0) {
		int cfd = dev_open();

		failures = 0;
		for (i = 0; i < 100; i++)
			copy_job(cfd, 0, 4096, 0, "child");
		_exit(failures != 0);
	}
	for (i = 0; i < 100; i++)
		copy_job(fd, 0, 4096, 0, "parent");
	CHECK(waitpid(child, &wstatus, 0) == child && WIFEXITED(wstatus) &&
	    WEXITSTATUS(wstatus) == 0, "child");
	CHECK(get_quad("hw.ivpu0.jobs") == done + 200, "jobs %ju",
	    (uintmax_t)(get_quad("hw.ivpu0.jobs") - done));

	/* Argument checks. */
	CHECK(bo_create(fd, 0, 0, &big) == EINVAL, "empty buffer");
	CHECK(bo_create(fd, 4096, 0x100, &big) == EINVAL, "unknown flag");
	CHECK(bo_create(fd, 600 * 1024 * 1024, 0, &big) != 0,
	    "buffer above the range");
	CHECK(bo_create(fd, 4096, 0, &cmd) == 0, "cmd");
	CHECK(bo_create(fd, 4096, 0, &src) == 0, "src");
	CHECK(bo_create(fd, 4096, 0, &dst) == 0, "dst");
	CHECK(submit(fd, &cmd, &src, &dst, FJOB_COPY, 16, 5) == EINVAL,
	    "bad priority");
	{
		uint32_t bad = 9999;
		struct ivpu_submit s = {
			.buffers_ptr = (uintptr_t)&bad, .buffer_count = 1,
		};

		error = ioctl(fd, IVPU_IOCTL_SUBMIT, &s) == -1 ? errno : 0;
		CHECK(error == ENOENT, "bad handle: %s", strerror(error));
		s.buffer_count = 0;
		error = ioctl(fd, IVPU_IOCTL_SUBMIT, &s) == -1 ? errno : 0;
		CHECK(error == EINVAL, "no buffers: %s", strerror(error));
	}
	/* A buffer closed while the job runs stays until the job ends. */
	CHECK(submit(fd, &cmd, &src, &dst, FJOB_COPY, 4096, 0) == 0, "submit");
	bo_close(fd, &src);
	CHECK(bo_wait(fd, &cmd, 10000, &status) == 0 && status == 0,
	    "job with a closed buffer: status %u", status);
	bo_close(fd, &cmd);
	bo_close(fd, &dst);
	/* The close of a context that ran jobs must not restart the NPU. */
	restarts = get_int("hw.ivpu0.restarts");
	(void)close(fd);
	CHECK(get_int("hw.ivpu0.restarts") == restarts,
	    "close restarted the NPU: %d", get_int("hw.ivpu0.restarts"));
}

static void
test_failures(void)
{
	struct bo cmd, cmd2;
	uint32_t status = 0;
	int fd, error, restarts;

	STEP(__func__);

	failing_job(FJOB_FAULT, "MMU fault");
	failing_job(FJOB_VIOLATION, "context violation");
	failing_job(FJOB_HANG, "hung job");

	/* The faulty context cannot submit again. */
	fd = dev_open();
	CHECK(bo_create(fd, 4096, 0, &cmd) == 0, "cmd");
	CHECK(submit(fd, &cmd, NULL, NULL, FJOB_FAULT, 0, 0) == 0, "submit");
	CHECK(bo_wait(fd, &cmd, 20000, &status) == 0 &&
	    status == IVPU_JOB_STATUS_ABORTED, "status %u", status);
	error = submit(fd, &cmd, NULL, NULL, FJOB_COPY, 0, 0);
	CHECK(error == EIO, "submit after fault: %s", strerror(error));
	(void)close(fd);

	/* Neither can the context that the device reports for a violation. */
	fd = dev_open();
	CHECK(bo_create(fd, 4096, 0, &cmd) == 0, "cmd");
	CHECK(submit(fd, &cmd, NULL, NULL, FJOB_VIOLATION, 0, 0) == 0,
	    "submit");
	CHECK(bo_wait(fd, &cmd, 20000, &status) == 0 && status != 0,
	    "status %u", status);
	error = submit(fd, &cmd, NULL, NULL, FJOB_COPY, 0, 0);
	CHECK(error == EIO, "submit after violation: %s", strerror(error));
	(void)close(fd);

	/* A wait ends at its deadline, a close ends the job. */
	fd = dev_open();
	restarts = get_int("hw.ivpu0.restarts");
	CHECK(bo_create(fd, 4096, 0, &cmd2) == 0, "cmd2");
	CHECK(submit(fd, &cmd2, NULL, NULL, FJOB_HANG, 0, 0) == 0, "submit");
	error = bo_wait(fd, &cmd2, 100, &status);
	CHECK(error == ETIMEDOUT, "short wait: %s", strerror(error));
	(void)munmap(cmd2.map, cmd2.size);
	(void)close(fd);
	CHECK(get_int("hw.ivpu0.restarts") > restarts, "close did not reset");
	fd = dev_open();
	copy_job(fd, 0, 4096, 0, "after cancel");
	(void)close(fd);
}

static void
test_stop_start(void)
{
	struct bo cmd;
	uint32_t status = 0;
	int fd;

	STEP(__func__);

	fd = dev_open();
	copy_job(fd, 0, 4096, 0, "before stop");
	CHECK(bo_create(fd, 4096, 0, &cmd) == 0, "cmd");
	CHECK(submit(fd, &cmd, NULL, NULL, FJOB_HANG, 0, 0) == 0, "submit");
	CHECK(set_stage(0) == 0, "stop with a job");
	CHECK(bo_wait(fd, &cmd, 5000, &status) == 0 &&
	    status == IVPU_JOB_STATUS_ABORTED, "status %u", status);
	CHECK(set_stage(4) == 0, "start again");
	copy_job(fd, 0, 4096, 0, "open context after restart");
	bo_close(fd, &cmd);
	(void)close(fd);
}

/* The device never starts: a clear error and no device left on. */
static void
test_bootfail(void)
{
	int error = set_stage(4);

	CHECK(error == ETIMEDOUT, "boot: %s", strerror(error));
	CHECK(get_int("hw.ivpu0.stage") == 0, "stage %d",
	    get_int("hw.ivpu0.stage"));
	CHECK(set_stage(3) == 0, "lower stages still work");
	CHECK(set_stage(0) == 0, "off");
}

/* The reset fails: the driver must keep its memory and stay loaded. */
static void
test_noreset(void)
{
	struct bo cmd, data, extra;
	uint32_t status = 0;
	int fd, newfd;

	CHECK(set_stage(4) == 0, "start");
	fd = dev_open();
	if (bo_create(fd, 4096, 0, &cmd) != 0 ||
	    bo_create(fd, 4096, 0, &data) != 0)
		errx(1, "allocate buffers for failed reset");
	CHECK(submit(fd, &cmd, &data, NULL, FJOB_HANG, 0, 0) == 0,
	    "start a job before reset");
	bo_close(fd, &data);
	CHECK(set_stage(0) == EIO, "stop must report the failed reset");
	CHECK(bo_wait(fd, &cmd, 5000, &status) == 0 &&
	    status == IVPU_JOB_STATUS_ABORTED, "abort pending job: status %u",
	    status);
	CHECK(bo_create(fd, 4096, 0, &extra) == EIO,
	    "no new buffer on a dead device");
	bo_close(fd, &cmd);
	CHECK(close(fd) == 0, "close after failed reset");
	newfd = open("/dev/ivpu0", O_RDWR | O_CLOEXEC);
	CHECK(newfd == -1 && errno == EIO, "no new context on a dead device");
	if (newfd != -1)
		(void)close(newfd);
	CHECK(set_stage(4) == EIO, "no restart of a dead device");
}

/* Automatic mode: start at open, stop after the idle time. */
static void
test_auto(void)
{
	int fd, fd2;

	STEP(__func__);

	CHECK(get_int("hw.ivpu0.auto") == 0, "auto is off at load");
	CHECK(set_int("hw.ivpu0.auto", 2) == EINVAL, "bad auto value");
	CHECK(set_int("hw.ivpu0.idle", 1000) == 0, "idle time");
	CHECK(set_int("hw.ivpu0.auto", 1) == 0, "auto on");
	sleep(2);
	CHECK(get_int("hw.ivpu0.stage") == 0, "no start without open");

	fd = dev_open();
	CHECK(get_int("hw.ivpu0.stage") == 4, "open starts: stage %d",
	    get_int("hw.ivpu0.stage"));
	copy_job(fd, 0, 4096, 0, "auto first open");
	sleep(3);
	CHECK(get_int("hw.ivpu0.stage") == 4, "no stop while open");
	fd2 = dev_open();
	(void)close(fd);
	sleep(3);
	CHECK(get_int("hw.ivpu0.stage") == 4, "no stop with one open left");
	copy_job(fd2, 0, 4096, 0, "second descriptor");
	(void)close(fd2);
	sleep(3);
	CHECK(get_int("hw.ivpu0.stage") == 0, "idle stop: stage %d",
	    get_int("hw.ivpu0.stage"));

	fd = dev_open();
	CHECK(get_int("hw.ivpu0.stage") == 4, "second start");
	copy_job(fd, 0, 8192, 0, "auto second open");
	(void)close(fd);

	/* Automatic mode off: the stage stays as the operator set it. */
	CHECK(set_int("hw.ivpu0.auto", 0) == 0, "auto off");
	CHECK(set_stage(4) == 0, "manual start");
	sleep(3);
	CHECK(get_int("hw.ivpu0.stage") == 4, "no stop without auto");
	CHECK(set_stage(0) == 0, "manual stop");
}

/* Automatic mode: a start that fails reaches the program and is counted. */
static void
test_autofail(void)
{
	int i, fd;

	STEP(__func__);

	CHECK(set_int("hw.ivpu0.auto", 1) == 0, "auto on");
	for (i = 0; i < 4; i++) {
		fd = open("/dev/ivpu0", O_RDWR | O_CLOEXEC);
		CHECK(fd == -1 && errno == ENOENT, "open %d: errno %d", i,
		    fd == -1 ? errno : 0);
		if (fd != -1)
			(void)close(fd);
		CHECK(get_int("hw.ivpu0.stage") == 0, "stage %d",
		    get_int("hw.ivpu0.stage"));
	}
	fd = open("/dev/ivpu0", O_RDWR | O_CLOEXEC);
	CHECK(fd == -1 && errno == EIO, "no more starts: errno %d",
	    fd == -1 ? errno : 0);
	if (fd != -1)
		(void)close(fd);
	CHECK(set_stage(0) == 0, "an explicit request clears the count");
	fd = open("/dev/ivpu0", O_RDWR | O_CLOEXEC);
	CHECK(fd == -1 && errno == ENOENT, "start tried again: errno %d",
	    fd == -1 ? errno : 0);
	if (fd != -1)
		(void)close(fd);
	CHECK(set_int("hw.ivpu0.auto", 0) == 0, "auto off");
}

int
main(int argc, char **argv)
{
	const char *mode = argc > 1 ? argv[1] : "all";

	setvbuf(stdout, NULL, _IOLBF, 0);
	make_node();
	if (strcmp(mode, "all") == 0) {
		test_passive();
		test_stages();
		test_jobs();
		test_failures();
		test_stop_start();
		CHECK(set_stage(0) == 0, "final stop");
	} else if (strcmp(mode, "passive") == 0) {
		test_passive();
	} else if (strcmp(mode, "nofirmware") == 0) {
		test_passive();
		CHECK(set_stage(4) == ENOENT, "start without firmware");
		CHECK(get_int("hw.ivpu0.stage") == 0, "stage");
	} else if (strcmp(mode, "auto") == 0) {
		test_passive();
		test_auto();
	} else if (strcmp(mode, "autofail") == 0) {
		test_passive();
		test_autofail();
	} else if (strcmp(mode, "bootfail") == 0) {
		test_bootfail();
	} else if (strcmp(mode, "noreset") == 0) {
		test_noreset();
	} else {
		errx(2, "unknown mode %s", mode);
	}
	printf("IVPU-TEST: %s %s: %u checks, %u failures\n",
	    failures == 0 ? "PASS" : "FAIL", mode, checks, failures);
	return failures != 0;
}
