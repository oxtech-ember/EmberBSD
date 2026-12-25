/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Page faults on a GEM mapping of a TTM object while signals arrive (module
 * ttmfault618, drm2-ttm-fault.c).  Ordinary signals must not end a fault:
 * a process with a frequent SIGALRM writes into the mapping while the fault
 * has to wait for a fence or for the reservation, from user mode and from the
 * kernel (read(2) into the mapping).  A dying process must leave the wait:
 * SIGKILL and _exit(2) of another thread, within a second of a 10 s wait.
 *
 * usage: drm2-ttm-fault-client [scenario ...]; exit status 0 if all passed.
 * cc -I/usr/pkg/include -o drm2-ttm-fault-client drm2-ttm-fault-client.c -lpthread
 */
#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <sys/wait.h>

#include <libdrm/drm.h>

#include <err.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "drm2-ttm-fault.h"

#define	NPAGES		16
#define	ROUNDS		100
#define	WAIT_MS		20
#define	LONG_MS		10000

static int fd = -1;
static __u32 handle;
static volatile unsigned char *map;
static long pagesize;
static volatile sig_atomic_t alarms;

static double
now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static int
open_ttmfault(void)
{
	char path[64], name[32];
	struct drm_version v;
	int i, f;

	for (i = 0; i < 16; i++) {
		snprintf(path, sizeof(path), "/dev/dri/card%d", i);
		f = open(path, O_RDWR);
		if (f < 0)
			continue;
		memset(&v, 0, sizeof(v));
		memset(name, 0, sizeof(name));
		v.name = name;
		v.name_len = sizeof(name) - 1;
		if (ioctl(f, DRM_IOCTL_VERSION, &v) == 0 &&
		    strcmp(name, TTMFAULT_NAME) == 0)
			return f;
		close(f);
	}
	return -1;
}

static void
drm_wait(unsigned long req, unsigned ms)
{
	struct drm_ttmfault_wait w = { .handle = handle, .ms = ms };

	while (ioctl(fd, req, &w) == -1)
		err(2, "ioctl");
}

static void
on_alarm(int sig __unused)
{

	alarms++;
}

static void
start_alarm(void)
{
	struct sigaction sa;
	struct itimerval it;

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_alarm;
	sa.sa_flags = SA_RESTART;
	if (sigaction(SIGALRM, &sa, NULL) == -1)
		err(2, "sigaction");
	memset(&it, 0, sizeof(it));
	it.it_interval.tv_usec = it.it_value.tv_usec = 5000;
	if (setitimer(ITIMER_REAL, &it, NULL) == -1)
		err(2, "setitimer");
}

static void
stop_alarm(void)
{
	struct itimerval it;

	memset(&it, 0, sizeof(it));
	(void)setitimer(ITIMER_REAL, &it, NULL);
}

/* Each round: the fence unmaps the object, the write waits for it. */
static void
s_fence(void)
{
	int i;

	start_alarm();
	for (i = 0; i < ROUNDS; i++) {
		drm_wait(DRM_IOCTL_TTMFAULT_FENCE, WAIT_MS);
		map[(i % NPAGES) * pagesize] = (unsigned char)i;
		if (map[(i % NPAGES) * pagesize] != (unsigned char)i)
			errx(1, "round %d: wrong data", i);
	}
	stop_alarm();
	printf("     %d rounds, %d SIGALRM\n", i, (int)alarms);
}

/* read(2) into the mapping: the fault is taken by the kernel (copyout). */
static void
s_copy(void)
{
	unsigned char buf[64];
	int i, p[2];
	ssize_t n;

	if (pipe(p) == -1)
		err(2, "pipe");
	start_alarm();
	for (i = 0; i < ROUNDS; i++) {
		memset(buf, i, sizeof(buf));
		if (write(p[1], buf, sizeof(buf)) != (ssize_t)sizeof(buf))
			err(2, "write");
		drm_wait(DRM_IOCTL_TTMFAULT_FENCE, WAIT_MS);
		n = read(p[0], __UNVOLATILE(map + (i % NPAGES) * pagesize),
		    sizeof(buf));
		if (n != (ssize_t)sizeof(buf))
			err(1, "round %d: read %zd", i, n);
	}
	stop_alarm();
	printf("     %d rounds, %d SIGALRM\n", i, (int)alarms);
}

static volatile sig_atomic_t stop_holder;

static void *
holder(void *arg __unused)
{

	while (!stop_holder) {
		drm_wait(DRM_IOCTL_TTMFAULT_HOLD, WAIT_MS);
		usleep(1000);
	}
	return NULL;
}

/* Writes while another thread takes the reservation again and again. */
static void
s_lock(int fences)
{
	sigset_t set, old;
	pthread_t t;
	double end;
	int i;

	sigemptyset(&set);
	sigaddset(&set, SIGALRM);
	pthread_sigmask(SIG_BLOCK, &set, &old);
	if (pthread_create(&t, NULL, holder, NULL) != 0)
		errx(2, "pthread_create");
	pthread_sigmask(SIG_SETMASK, &old, NULL);
	start_alarm();
	end = now_ms() + 3000;
	for (i = 0; now_ms() < end; i++) {
		if (fences && i % 4096 == 0)
			drm_wait(DRM_IOCTL_TTMFAULT_FENCE, 2);
		map[(i % NPAGES) * pagesize] = (unsigned char)i;
	}
	stop_alarm();
	stop_holder = 1;
	pthread_join(t, NULL);
	printf("     %d writes, %d SIGALRM\n", i, (int)alarms);
}

static void s_hold(void) { s_lock(0); }
static void s_mixed(void) { s_lock(1); }

/* A fault that waits 10 s; the parent kills the process meanwhile. */
static void
s_kill(void)
{

	drm_wait(DRM_IOCTL_TTMFAULT_FENCE, LONG_MS);
	map[0] = 1;
	errx(1, "the write returned");
}

static void
s_kill_alarm(void)
{

	start_alarm();
	s_kill();
}

/* The same wait for the reservation, held by another process. */
static void
s_kill_hold(void)
{
	pid_t pid = fork();

	if (pid == -1)
		err(2, "fork");
	if (pid == 0) {
		drm_wait(DRM_IOCTL_TTMFAULT_HOLD, 3000);
		_exit(0);
	}
	usleep(200000);
	start_alarm();
	map[0] = 1;
	errx(1, "the write returned");
}

static void *
toucher(void *arg __unused)
{

	map[0] = 1;
	return NULL;
}

/* The same wait in another thread of the killed process. */
static void
s_kill_thread(void)
{
	pthread_t t;

	drm_wait(DRM_IOCTL_TTMFAULT_FENCE, LONG_MS);
	if (pthread_create(&t, NULL, toucher, NULL) != 0)
		errx(2, "pthread_create");
	pause();
	errx(1, "pause returned");
}

/* _exit(2) while another thread waits in a fault. */
static void
s_exit(void)
{
	pthread_t t;

	drm_wait(DRM_IOCTL_TTMFAULT_FENCE, LONG_MS);
	if (pthread_create(&t, NULL, toucher, NULL) != 0)
		errx(2, "pthread_create");
	usleep(300000);
	_exit(3);
}

static const struct scenario {
	const char	*name;
	void		(*run)(void);
	int		kill_after_ms;	/* 0: not killed */
	int		exit_code;	/* expected when not killed */
} scenarios[] = {
	{ "fence",	s_fence,	0,	0 },
	{ "copyout",	s_copy,		0,	0 },
	{ "hold",	s_hold,		0,	0 },
	{ "mixed",	s_mixed,	0,	0 },
	{ "kill",	s_kill,		500,	0 },
	{ "kill-alarm",	s_kill_alarm,	500,	0 },
	{ "kill-hold",	s_kill_hold,	700,	0 },
	{ "kill-thread", s_kill_thread,	500,	0 },
	{ "exit",	s_exit,		0,	3 },
};

static int
run(const struct scenario *s)
{
	struct drm_ttmfault_create c;
	double t0, ms, killed, limit;
	int status, ok;
	pid_t pid;

	/* A new object each time: no fence or holder is left from before. */
	memset(&c, 0, sizeof(c));
	c.size = NPAGES * pagesize;
	if (ioctl(fd, DRM_IOCTL_TTMFAULT_CREATE, &c) == -1)
		err(2, "create");
	handle = c.handle;
	map = mmap(NULL, c.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
	    (off_t)c.offset);
	if (map == MAP_FAILED)
		err(2, "mmap");

	fflush(stdout);
	t0 = now_ms();
	pid = fork();
	if (pid == -1)
		err(2, "fork");
	if (pid == 0) {
		s->run();
		fflush(stdout);
		_exit(0);
	}
	killed = 0;
	if (s->kill_after_ms) {
		usleep(s->kill_after_ms * 1000);
		killed = now_ms();
		if (kill(pid, SIGKILL) == -1)
			err(2, "kill");
	}
	if (waitpid(pid, &status, 0) != pid)
		err(2, "waitpid");
	/* For a kill, the time from the kill to the end of the process. */
	ms = now_ms() - (killed != 0 ? killed : t0);
	limit = s->kill_after_ms ? 1000 : s->exit_code ? 1300 : 60000;
	if (s->kill_after_ms)
		ok = WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL;
	else
		ok = WIFEXITED(status) && WEXITSTATUS(status) == s->exit_code;
	ok = ok && ms < limit;
	printf("%s %-11s %s %d after %.0f ms\n", ok ? "ok  " : "FAIL", s->name,
	    WIFSIGNALED(status) ? "signal" : "exit",
	    WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status), ms);
	fflush(stdout);
	munmap(__UNVOLATILE(map), c.size);
	return ok;
}

int
main(int argc, char **argv)
{
	size_t i;
	int j, fail = 0;

	pagesize = sysconf(_SC_PAGESIZE);
	fd = open_ttmfault();
	if (fd < 0)
		errx(2, "no %s device", TTMFAULT_NAME);
	for (i = 0; i < __arraycount(scenarios); i++) {
		for (j = 1; j < argc; j++)
			if (strcmp(argv[j], scenarios[i].name) == 0)
				break;
		if (argc > 1 && j == argc)
			continue;
		fail += !run(&scenarios[i]);
	}
	printf("%s: %d failed\n", fail ? "FAIL" : "PASS", fail);
	return fail != 0;
}
