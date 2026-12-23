/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * The client of the test driver ttmvram618 (drm2-ttm-vram.c): user mappings
 * of buffers in VRAM, a window of 256 pages, so that four buffers of 64 pages
 * fill it and a fifth evicts the oldest.  Every mapping has to follow its
 * buffer: a write through a mapping that was not revoked at a move lands in
 * another buffer, which the checks of all buffers see.  Run as root in the
 * guest; exit status 0 when every check passed.
 *
 *	cc -I sys/external/bsd/drm2/dist618/include/uapi -I ember/tests
 *	    -o drm2-ttm-vram-client ember/tests/drm2-ttm-vram-client.c
 *	drm2-ttm-vram-client [rounds]
 */

#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The uapi headers of the import carry the kernel annotation __user. */
#ifndef __user
#define	__user
#endif
#include <drm/drm.h>
#include <drm/drm_mode.h>

#include "drm2-ttm-vram.h"

#define	PAGES		64
#define	LEN		((size_t)PAGES * 4096)
#define	WORDS		(LEN / sizeof(uint32_t))

struct buf {
	uint32_t	handle;
	uint64_t	offset;
	uint32_t	*map;
};

static int fd, failures, checks;

#define	CHECK(cond)	do {						\
	checks++;							\
	if (!(cond)) {							\
		failures++;						\
		printf("FAIL line %d: %s (errno %d)\n", __LINE__, #cond,	\
		    errno);						\
	}								\
} while (0)

static sigjmp_buf fault_jmp;

static void
on_fault(int sig)
{

	siglongjmp(fault_jmp, sig);
}

static int
open_card(void)
{
	char path[32], name[32];
	struct drm_version v;
	int i, f;

	for (i = 0; i < 8; i++) {
		snprintf(path, sizeof(path), "/dev/dri/card%d", i);
		if ((f = open(path, O_RDWR)) == -1)
			continue;
		memset(&v, 0, sizeof(v));
		memset(name, 0, sizeof(name));
		v.name = name;
		v.name_len = sizeof(name) - 1;
		if (ioctl(f, DRM_IOCTL_VERSION, &v) == 0 &&
		    strcmp(name, TTMVRAM_NAME) == 0)
			return f;
		close(f);
	}
	errx(1, "no %s device", TTMVRAM_NAME);
}

static void
create(struct buf *b)
{
	struct drm_mode_create_dumb c;
	struct drm_mode_map_dumb m;

	memset(&c, 0, sizeof(c));
	c.width = 1024;
	c.height = PAGES;
	c.bpp = 32;
	if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &c) == -1)
		err(1, "create");
	if (c.size != LEN)
		errx(1, "size %ju", (uintmax_t)c.size);
	memset(&m, 0, sizeof(m));
	m.handle = c.handle;
	if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &m) == -1)
		err(1, "map offset");
	b->handle = c.handle;
	b->offset = m.offset;
	b->map = NULL;
}

static uint32_t *
map(const struct buf *b)
{
	void *p = mmap(NULL, LEN, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
	    (off_t)b->offset);

	if (p == MAP_FAILED)
		err(1, "mmap");
	return p;
}

static void
destroy(struct buf *b)
{
	struct drm_mode_destroy_dumb d = { .handle = b->handle };

	if (ioctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &d) == -1)
		err(1, "destroy");
}

static uint32_t
place(const struct buf *b)
{
	struct drm_ttmvram_place p = { .handle = b->handle };

	if (ioctl(fd, DRM_IOCTL_TTMVRAM_PLACE, &p) == -1)
		err(1, "place");
	return p.domain;
}

static int
move(const struct buf *b, uint32_t domain)
{
	struct drm_ttmvram_place p = { .handle = b->handle, .domain = domain };

	return ioctl(fd, DRM_IOCTL_TTMVRAM_MOVE, &p);
}

/* Every word of the buffer is written; a fault is a failure, not the end. */
static bool
fill(uint32_t *p, uint32_t seed)
{
	size_t i;

	if (sigsetjmp(fault_jmp, 1) != 0) {
		printf("fault writing %p\n", (void *)p);
		return false;
	}
	for (i = 0; i < WORDS; i++)
		p[i] = seed * 2654435761u + (uint32_t)i;
	return true;
}

static bool
holds(const uint32_t *p, uint32_t seed)
{
	size_t i;

	if (sigsetjmp(fault_jmp, 1) != 0) {
		printf("fault reading %p\n", (const void *)p);
		return false;
	}
	for (i = 0; i < WORDS; i++)
		if (p[i] != seed * 2654435761u + (uint32_t)i) {
			printf("word %zu of %p: %#x, seed %u\n", i,
			    (const void *)p, p[i], seed);
			return false;
		}
	return true;
}

/* What the checks of mmap refuse: offsets, lengths and other files. */
static void
refusals(const struct buf *a)
{
	void *p;
	int other;

	errno = 0;
	p = mmap(NULL, LEN + 4096, PROT_READ, MAP_SHARED, fd, (off_t)a->offset);
	CHECK(p == MAP_FAILED && errno == EINVAL);
	errno = 0;
	p = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd,
	    (off_t)a->offset + 4096);
	CHECK(p == MAP_FAILED && errno == EINVAL);
	errno = 0;
	p = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, fd, (off_t)a->offset);
	CHECK(p == MAP_FAILED && errno == EINVAL);

	/* a file that has no handle of the buffer */
	other = open_card();
	errno = 0;
	p = mmap(NULL, LEN, PROT_READ, MAP_SHARED, other, (off_t)a->offset);
	CHECK(p == MAP_FAILED && errno == EACCES);
	close(other);

	/* a part of the buffer */
	p = mmap(NULL, 8192, PROT_READ, MAP_SHARED, fd, (off_t)a->offset);
	CHECK(p != MAP_FAILED);
	if (p != MAP_FAILED) {
		CHECK(((uint32_t *)p)[1024] == 1 * 2654435761u + 1024);
		munmap(p, 8192);
	}
}

/*
 * A buffer that gets no io memory faults, again and again: nothing of a failed
 * reservation may be taken for a mapping of the buffer.
 */
static void
no_io(void)
{
	struct buf a;
	uint32_t on = 1, off = 0;
	int i;

	create(&a);
	a.map = map(&a);
	if (ioctl(fd, DRM_IOCTL_TTMVRAM_NO_IO, &on) == -1)
		err(1, "no io");
	for (i = 0; i < 3; i++) {
		if (sigsetjmp(fault_jmp, 1) == 0) {
			a.map[0] = 1;
			CHECK(!"store without io memory");
			break;
		}
		CHECK(true);
	}
	if (ioctl(fd, DRM_IOCTL_TTMVRAM_NO_IO, &off) == -1)
		err(1, "no io");
	CHECK(fill(a.map, 7) && holds(a.map, 7));
	munmap(a.map, LEN);
	destroy(&a);
}

/*
 * A child that shares the mappings writes and reads them while the parent
 * moves the buffers about and fills the VRAM with new ones.
 */
static void
stress(int rounds)
{
	struct buf s[4], t;
	int stop[2], i, r, status;
	pid_t pid;

	for (i = 0; i < 4; i++) {
		create(&s[i]);
		s[i].map = map(&s[i]);
		CHECK(fill(s[i].map, 100 + i));
	}
	if (pipe(stop) == -1)
		err(1, "pipe");
	if ((pid = fork()) == -1)
		err(1, "fork");
	if (pid == 0) {
		uint32_t pass;
		char c;

		close(stop[1]);
		if (fcntl(stop[0], F_SETFL, O_NONBLOCK) == -1)
			_exit(2);
		for (pass = 1; read(stop[0], &c, 1) != 0; pass++)
			for (i = 0; i < 4; i++)
				if (!fill(s[i].map, 1000 * pass + i) ||
				    !holds(s[i].map, 1000 * pass + i))
					_exit(1);
		printf("child: %u passes\n", pass - 1);
		fflush(stdout);
		_exit(0);
	}
	close(stop[0]);
	srandom(1);
	for (r = 0; r < rounds && failures == 0; r++) {
		struct buf *b = &s[random() % 4];

		CHECK(move(b, random() % 2 ? TTMVRAM_VRAM : TTMVRAM_SYSTEM) ==
		    0);
		/* a new buffer takes a slot of VRAM from one of them */
		create(&t);
		t.map = map(&t);
		CHECK(fill(t.map, 5000 + r));
		usleep(1000);
		CHECK(holds(t.map, 5000 + r));
		munmap(t.map, LEN);
		destroy(&t);
		if (waitpid(pid, &status, WNOHANG) == pid) {
			CHECK(!"child ended early");
			pid = -1;
			break;
		}
	}
	close(stop[1]);
	if (pid != -1) {
		if (waitpid(pid, &status, 0) == -1)
			err(1, "waitpid");
		CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
	}
	for (i = 0; i < 4; i++) {
		munmap(s[i].map, LEN);
		destroy(&s[i]);
	}
}

int
main(int argc, char **argv)
{
	struct buf a, b, c, d, e, f;
	int rounds = argc > 1 ? atoi(argv[1]) : 200;
	int to_child[2], to_parent[2], status;
	uint32_t *again;
	pid_t pid;
	char x = 0;

	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGSEGV, on_fault);
	signal(SIGBUS, on_fault);
	fd = open_card();

	create(&a);
	create(&b);
	create(&c);
	create(&d);
	CHECK(place(&a) == TTMVRAM_VRAM && place(&d) == TTMVRAM_VRAM);
	a.map = map(&a);
	CHECK(fill(a.map, 1));
	if (failures != 0)
		goto done;	/* no CPU view of VRAM at all */
	CHECK(holds(a.map, 1));
	refusals(&a);
	b.map = map(&b);
	c.map = map(&c);
	d.map = map(&d);
	CHECK(fill(b.map, 2));
	CHECK(fill(c.map, 3));
	CHECK(fill(d.map, 4));

	/* e evicts a, the oldest, and takes its place */
	create(&e);
	CHECK(place(&a) == TTMVRAM_SYSTEM);
	CHECK(place(&e) == TTMVRAM_VRAM);
	e.map = map(&e);
	CHECK(fill(e.map, 5));
	CHECK(holds(a.map, 1));		/* what was written is what moved */
	CHECK(fill(a.map, 11));		/* a revoked mapping: not into e */
	CHECK(holds(e.map, 5));
	CHECK(holds(b.map, 2) && holds(c.map, 3) && holds(d.map, 4));
	again = map(&a);
	CHECK(holds(again, 11));
	munmap(again, LEN);

	/* a child that has b mapped sees the eviction of b */
	if (pipe(to_child) == -1 || pipe(to_parent) == -1)
		err(1, "pipe");
	if ((pid = fork()) == -1)
		err(1, "fork");
	if (pid == 0) {
		failures = checks = 0;
		CHECK(holds(b.map, 2));
		CHECK(fill(b.map, 22));
		if (write(to_parent[1], &x, 1) != 1 ||
		    read(to_child[0], &x, 1) != 1)
			_exit(2);
		CHECK(holds(b.map, 22));
		CHECK(fill(b.map, 222));
		fflush(stdout);
		_exit(failures != 0);
	}
	CHECK(read(to_parent[0], &x, 1) == 1);
	create(&f);			/* evicts b */
	CHECK(place(&b) == TTMVRAM_SYSTEM);
	f.map = map(&f);
	CHECK(fill(f.map, 6));
	CHECK(write(to_child[1], &x, 1) == 1);
	CHECK(waitpid(pid, &status, 0) == pid);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
	CHECK(holds(f.map, 6));
	CHECK(holds(b.map, 222));

	/* back to VRAM and out again: each move revokes the other kind of page */
	CHECK(move(&a, TTMVRAM_VRAM) == 0);
	CHECK(place(&a) == TTMVRAM_VRAM);
	CHECK(holds(a.map, 11));
	CHECK(fill(a.map, 111));
	CHECK(move(&a, TTMVRAM_SYSTEM) == 0);
	CHECK(holds(a.map, 111));	/* the write had reached VRAM */
	CHECK(fill(a.map, 1111));
	CHECK(holds(c.map, 3));		/* evicted by the return of a */
	CHECK(holds(d.map, 4) && holds(e.map, 5) && holds(f.map, 6));

	/* a mapping keeps its buffer after the handle is closed */
	destroy(&e);
	CHECK(holds(e.map, 5));
	CHECK(fill(e.map, 55) && holds(e.map, 55));
	munmap(e.map, LEN);

	munmap(a.map, LEN);
	munmap(b.map, LEN);
	munmap(c.map, LEN);
	munmap(d.map, LEN);
	munmap(f.map, LEN);
	destroy(&a);
	destroy(&b);
	destroy(&c);
	destroy(&d);
	destroy(&f);

	no_io();
	stress(rounds);
done:
	printf("%s: %d checks, %d failed\n", failures ? "FAIL" : "PASS",
	    checks, failures);
	return failures != 0;
}
