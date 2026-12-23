/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD; observe the CPU load governor on a running system.
 *
 * A shell command is itself a load that can raise the demand.  This program
 * stays running and only sleeps between its samples.
 *
 *	cpugov-probe idle SECONDS	raises and demand without load
 *	cpugov-probe load COUNT		time of each raise and fall under load
 *	cpugov-probe bursts SECONDS	short work must not raise the demand
 *	cpugov-probe input DEVICE	an input event raises the demand
 *
 * Exit status 0 means that the governor did what the command checks.
 */

#include <sys/types.h>
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/wait.h>

#include <err.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char *rate_node;	/* NULL without a frequency domain */

static int
node(const char *name, int *value)
{
	size_t len = sizeof(*value);

	return sysctlbyname(name, value, &len, NULL, 0);
}

static int
get(const char *name)
{
	int value;

	if (node(name, &value) == -1)
		err(1, "%s", name);
	return value;
}

static double
now_ms(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) == -1)
		err(1, "clock_gettime");
	return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static void
sleep_ms(int ms)
{
	struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };

	while (nanosleep(&ts, &ts) == -1)
		continue;
}

/*
 * Wait until the demand has the value.  With a frequency domain, wait also
 * until its rate is the target or the idle rate.  Return the time in ms, or
 * a negative value after the limit.
 */
static double
wait_for(int demand, int limit_ms)
{
	const double start = now_ms();
	int want = 0;

	if (rate_node != NULL) {
		want = get("machdep.cpufreq.cpu0.target");
		/* The kernel never raises the rate above the target. */
		if (!demand)
			want = MIN(want, get("machdep.cpufreq.cpu0.idle"));
	}
	for (;;) {
		if (get("kern.cpugov.demand") == demand &&
		    (want == 0 || get(rate_node) == want))
			return now_ms() - start;
		if (now_ms() - start > limit_ms)
			return -1;
		sleep_ms(1);
	}
}

/* A child that works for busy_ms, then sleeps for rest_ms; 0: no rest. */
static pid_t
worker(int busy_ms, int rest_ms)
{
	const pid_t pid = fork();

	if (pid == -1)
		err(1, "fork");
	if (pid != 0)
		return pid;
	if (rest_ms == 0) {
		for (;;)
			continue;
	}
	for (;;) {
		const double end = now_ms() + busy_ms;

		while (now_ms() < end)
			continue;
		sleep_ms(rest_ms);
	}
}

static void
stop(pid_t pid)
{

	(void)kill(pid, SIGKILL);
	(void)waitpid(pid, NULL, 0);
}

static void
settle(void)
{

	if (wait_for(0, get("kern.cpugov.hold_ms") + 5000) < 0)
		errx(1, "the demand does not end without load");
}

static int
probe_idle(int seconds)
{
	int before, raises, samples = 0, up = 0, i;

	settle();
	before = get("kern.cpugov.raises");
	for (i = 0; i < seconds; i++) {
		sleep_ms(1000);
		up += get("kern.cpugov.demand");
		samples++;
	}
	raises = get("kern.cpugov.raises") - before;
	printf("idle %d s: raises %d, demand up in %d of %d samples\n",
	    seconds, raises, up, samples);
	return up * 4 > samples;
}

static int
probe_load(int count)
{
	double up, down, max_up = 0, max_down = 0, min_down = 1e12;
	int i, bad = 0;

	for (i = 0; i < count; i++) {
		pid_t pid;

		settle();
		sleep_ms(200);
		pid = worker(0, 0);
		up = wait_for(1, 5000);
		sleep_ms(500);
		stop(pid);
		down = wait_for(0, get("kern.cpugov.hold_ms") + 5000);
		printf("load %d: up %.1f ms, down %.1f ms\n", i + 1, up, down);
		if (up < 0 || down < 0) {
			bad = 1;
			continue;
		}
		max_up = MAX(max_up, up);
		max_down = MAX(max_down, down);
		min_down = MIN(min_down, down);
	}
	printf("load: up to %.1f ms, down %.1f to %.1f ms, "
	    "apply last %d us, max %d us\n", max_up, min_down, max_down,
	    get("kern.cpugov.last_up_us"), get("kern.cpugov.max_up_us"));
	return bad;
}

static int
probe_bursts(int seconds)
{
	pid_t pid;
	int before, raises;

	settle();
	before = get("kern.cpugov.raises");
	pid = worker(2, 100);
	sleep_ms(seconds * 1000);
	raises = get("kern.cpugov.raises") - before;
	stop(pid);
	printf("bursts of 2 ms each 100 ms for %d s: raises %d\n", seconds,
	    raises);
	return raises > seconds / 5;
}

static int
probe_input(const char *device)
{
	struct pollfd pfd;
	double took;
	int before;

	pfd.fd = open(device, O_RDONLY | O_NONBLOCK);
	if (pfd.fd == -1)
		err(1, "%s", device);
	pfd.events = POLLIN;
	settle();
	before = get("kern.cpugov.raises");
	printf("touch or type now\n");
	(void)fflush(stdout);
	if (poll(&pfd, 1, 60000) != 1)
		errx(1, "no input event in 60 s");
	took = wait_for(1, 1000);
	printf("input: raises %d, demand after %.1f ms, apply %d us\n",
	    get("kern.cpugov.raises") - before, took,
	    get("kern.cpugov.last_up_us"));
	(void)close(pfd.fd);
	return took < 0;
}

int
main(int argc, char **argv)
{
	int value;

	if (argc != 3)
		errx(2, "usage: cpugov-probe idle|load|bursts|input ARGUMENT");
	if (get("kern.cpugov.enable") != 1)
		errx(2, "set kern.cpugov.enable=1 first");
	if (node("machdep.cpufreq.cpu0.current", &value) == 0 &&
	    node("machdep.cpufreq.cpu0.idle", &value) == 0 && value != 0)
		rate_node = "machdep.cpufreq.cpu0.current";

	if (strcmp(argv[1], "idle") == 0)
		return probe_idle(atoi(argv[2]));
	if (strcmp(argv[1], "load") == 0)
		return probe_load(atoi(argv[2]));
	if (strcmp(argv[1], "bursts") == 0)
		return probe_bursts(atoi(argv[2]));
	if (strcmp(argv[1], "input") == 0)
		return probe_input(argv[2]);
	errx(2, "unknown command %s", argv[1]);
}
