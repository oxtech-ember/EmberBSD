/* SPDX-License-Identifier: BSD-2-Clause */
/* EmberBSD trial health checks from state.c, extended with AI assistance. */
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <sys/wdog.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "control.h"

unsigned int
health_timeout(const char *value)
{
	if (!value || !*value || strlen(value) > 3 ||
	    strspn(value, "0123456789") != strlen(value))
		fail("invalid ember_update_health_timeout in rc.conf");
	unsigned int seconds = (unsigned int)atoi(value);
	if (seconds < 30 || seconds > 480)
		fail("ember_update_health_timeout must be 30 to 480 seconds");
	return seconds;
}

static int64_t
monotonic_ms(void)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0)
		return -1;
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Keep the group leader waitable until all of the hook's children are stopped. */
static void
reap_probe(pid_t child)
{
	(void)kill(-child, SIGKILL);
	while (waitpid(child, NULL, 0) < 0)
		if (errno != EINTR)
			fail("cannot reap trial health check");
}

/*
 * Leave at least a minute for confirmation. The kernel measures from
 * handoff and accepts only the first selection, including across retries.
 */
static int64_t
health_budget_ms(const char *watchdog, unsigned int timeout)
{
	struct wdog_mode wm;
	unsigned int grace = timeout + 60;
	if (grace < WDOG_BOOT_GRACE_MIN)
		grace = WDOG_BOOT_GRACE_MIN;
	unsigned int left = grace;
	int fd = open("/dev/watchdog", O_RDWR | O_CLOEXEC);
	if (fd < 0)
		fail("cannot open trial watchdog");
	bool ok = ioctl(fd, WDOGIOC_WHICH, &wm) == 0 &&
	    (wm.wm_mode & WDOG_MODE_MASK) == WDOG_MODE_ETICKLE &&
	    wm.wm_period != 0 && wm.wm_period != WDOG_PERIOD_DEFAULT &&
	    !strcmp(wm.wm_name, watchdog) &&
	    ioctl(fd, WDOGIOC_SBOOTGRACE, &left) == 0;
	close(fd);
	if (!ok || left > grace)
		fail("cannot verify trial watchdog grace");
	unsigned int elapsed = grace - left;
	return elapsed < timeout ? (int64_t)(timeout - elapsed) * 1000 : 0;
}

void
trial_health(const char *watchdog, unsigned int timeout)
{
	const struct timespec poll = {0, 100000000};
	int64_t start = monotonic_ms(), next = start;
	pid_t child = 0;

	if (start < 0)
		fail("cannot time trial health check");
	int64_t budget = watchdog ? health_budget_ms(watchdog, timeout) : 30000;
	for (;;) {
		siginfo_t result = {0};
		if (child && waitid(P_PID, child, &result, WEXITED | WNOHANG | WNOWAIT) < 0) {
			if (errno == EINTR)
				continue;
			fail("cannot wait for trial health check");
		}
		if (result.si_pid) {
			reap_probe(child);
			child = 0;
		}
		int64_t now = monotonic_ms();
		if (stopping || now < start || now - start >= budget)
			break;
		if (result.si_pid) {
			if (result.si_code != CLD_EXITED || result.si_status > 1)
				fail("trial health check failed");
			if (result.si_status == 0) {
				if (watchdog && health_budget_ms(watchdog, timeout) == 0)
					break;
				checkpoint();
				return;
			}
			next = now + 1000;
		}
		if (!child && now >= next) {
			trusted(HEALTH, false);
			checkpoint();
			child = fork();
			if (child < 0)
				fail("cannot start trial health check");
			if (child == 0) {
				if (setpgid(0, 0) == 0)
					execl(HEALTH, HEALTH, (char *)NULL);
				_exit(127);
			}
			(void)setpgid(child, child);
		}
		(void)nanosleep(&poll, NULL);
	}
	if (child)
		reap_probe(child);
	checkpoint();
	fail("trial health check timed out");
}
