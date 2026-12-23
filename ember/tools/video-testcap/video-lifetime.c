/*
 * Origin: EmberBSD - buffer lifetime checks for video(4).
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Run as root in a test machine with a kASan kernel and the videotestcap
 * module (videotestcap.c) loaded:
 *
 *	video-lifetime [-m videotestcap.kmod] [case ...]
 *
 * Without case names all cases run.  Each case runs in a child process.  An
 * unfixed kernel can panic or hang: never run this on a machine in use.
 * "detach" needs -m and a securelevel that allows module unload.
 */

#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/videoio.h>
#include <sys/wait.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define	DEVICE	"/dev/video0"
#define	NBUF	32
#define	ROWS	3		/* default frame: ROWS pages */

#define	CHECK(e)							\
	do {								\
		if (!(e))						\
			errx(1, "line %d: %s (errno %d)", __LINE__, #e,	\
			    errno);					\
	} while (0)

struct cam {
	int	fd;
	int	n;
	size_t	len;
	uint8_t	*map[NBUF];
};

static const char *module;

static void
cam_open(struct cam *c, int flags)
{

	memset(c, 0, sizeof(*c));
	c->fd = open(DEVICE, flags);
	CHECK(c->fd >= 0);
}

static int
cam_reqbufs(struct cam *c, int count)
{
	struct v4l2_requestbuffers rb;

	memset(&rb, 0, sizeof(rb));
	rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	rb.memory = V4L2_MEMORY_MMAP;
	rb.count = count;
	if (ioctl(c->fd, VIDIOC_REQBUFS, &rb) == -1)
		return errno;
	c->n = rb.count;
	return 0;
}

static void
cam_map(struct cam *c)
{
	struct v4l2_buffer b;
	int i;

	for (i = 0; i < c->n; i++) {
		memset(&b, 0, sizeof(b));
		b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		b.memory = V4L2_MEMORY_MMAP;
		b.index = i;
		CHECK(ioctl(c->fd, VIDIOC_QUERYBUF, &b) == 0);
		c->len = b.length;
		c->map[i] = mmap(NULL, b.length, PROT_READ | PROT_WRITE,
		    MAP_SHARED, c->fd, b.m.offset);
		CHECK(c->map[i] != MAP_FAILED);
	}
}

static int
cam_qbuf(struct cam *c, int i)
{
	struct v4l2_buffer b;

	memset(&b, 0, sizeof(b));
	b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	b.memory = V4L2_MEMORY_MMAP;
	b.index = i;
	return ioctl(c->fd, VIDIOC_QBUF, &b) == -1 ? errno : 0;
}

static void
cam_queue_all(struct cam *c)
{
	int i;

	for (i = 0; i < c->n; i++)
		CHECK(cam_qbuf(c, i) == 0);
}

static int
cam_dqbuf(struct cam *c, struct v4l2_buffer *b)
{

	memset(b, 0, sizeof(*b));
	b->type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	b->memory = V4L2_MEMORY_MMAP;
	return ioctl(c->fd, VIDIOC_DQBUF, b) == -1 ? errno : 0;
}

static void
cam_stream(struct cam *c, bool on)
{
	int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;

	CHECK(ioctl(c->fd, on ? VIDIOC_STREAMON : VIDIOC_STREAMOFF,
	    &type) == 0);
}

/* The session number that wrote a whole frame; fails on a mixed one. */
static int
session_of(const uint8_t *p, size_t len)
{
	size_t i;

	for (i = 5; i < len; i++)
		CHECK(p[i] == p[4]);
	return p[4];
}

/* Take frames and give the buffers back.  All must come from one session. */
static int
cam_frames(struct cam *c, int frames)
{
	struct v4l2_buffer b;
	int i, s, session = -1;

	for (i = 0; i < frames; i++) {
		CHECK(cam_dqbuf(c, &b) == 0);
		CHECK((int)b.index < c->n);
		s = session_of(c->map[b.index], b.bytesused);
		CHECK(session == -1 || s == session);
		session = s;
		CHECK(cam_qbuf(c, b.index) == 0);
	}
	return session;
}

/* REQBUFS with fewer buffers while all of them are queued. */
static void
case_shrink(void)
{
	struct cam c;
	int i;

	for (i = 0; i < 20; i++) {
		cam_open(&c, O_RDWR);
		CHECK(cam_reqbufs(&c, 8) == 0);
		cam_queue_all(&c);
		CHECK(cam_reqbufs(&c, 2) == 0 && c.n == 2);
		cam_map(&c);
		cam_queue_all(&c);
		cam_stream(&c, true);
		cam_frames(&c, 8);
		cam_stream(&c, false);
		close(c.fd);
	}
}

/* REQBUFS takes the old buffers off the queues. */
static void
case_requeue(void)
{
	struct cam c;
	struct v4l2_buffer b;

	cam_open(&c, O_RDWR);
	CHECK(cam_reqbufs(&c, 4) == 0);
	cam_queue_all(&c);
	CHECK(cam_reqbufs(&c, 4) == 0);
	CHECK(cam_qbuf(&c, 2) == 0);
	cam_stream(&c, true);
	CHECK(cam_dqbuf(&c, &b) == 0);
	CHECK(b.index == 2);
	cam_stream(&c, false);
	close(c.fd);
}

static void
case_streaming(void)
{
	struct cam c;

	cam_open(&c, O_RDWR);
	CHECK(cam_reqbufs(&c, 4) == 0);
	cam_queue_all(&c);
	cam_stream(&c, true);
	CHECK(cam_reqbufs(&c, 2) == EBUSY);
	cam_map(&c);
	cam_frames(&c, 8);
	cam_stream(&c, false);
	close(c.fd);
}

/* One capture session; returns its number. */
static int
other_session(void)
{
	struct cam c;
	int i, s;

	cam_open(&c, O_RDWR);
	CHECK(cam_reqbufs(&c, 8) == 0);
	cam_map(&c);
	cam_queue_all(&c);
	cam_stream(&c, true);
	s = cam_frames(&c, 24);
	cam_stream(&c, false);
	for (i = 0; i < c.n; i++)
		CHECK(munmap(c.map[i], c.len) == 0);
	close(c.fd);
	return s;
}

static void
compare_after(struct cam *c, uint8_t **copy)
{
	int i, round;

	for (round = 0; round < 4; round++) {
		(void)other_session();
		for (i = 0; i < c->n; i++) {
			/* A later session must not reach an old mapping. */
			CHECK(memcmp(c->map[i], copy[i], c->len) == 0);
		}
	}
	/* An old mapping is private memory now: writing it is harmless. */
	for (i = 0; i < c->n; i++)
		memset(c->map[i], 0xee, c->len);
	(void)other_session();
	for (i = 0; i < c->n; i++) {
		CHECK(c->map[i][c->len - 1] == 0xee);
		CHECK(munmap(c->map[i], c->len) == 0);
	}
}

static void
snapshot(struct cam *c, uint8_t **copy)
{
	int i;

	for (i = 0; i < c->n; i++) {
		copy[i] = malloc(c->len);
		CHECK(copy[i] != NULL);
		memcpy(copy[i], c->map[i], c->len);
	}
}

/* The mapping stays after close. */
static void
case_unmapclose(void)
{
	struct cam c;
	uint8_t *copy[NBUF];

	cam_open(&c, O_RDWR);
	CHECK(cam_reqbufs(&c, 8) == 0);
	cam_map(&c);
	cam_queue_all(&c);
	cam_stream(&c, true);
	cam_frames(&c, 16);
	cam_stream(&c, false);
	snapshot(&c, copy);
	close(c.fd);
	compare_after(&c, copy);
}

/* The mapping stays after REQBUFS with fewer buffers. */
static void
case_unmapshrink(void)
{
	struct cam c, small;
	uint8_t *copy[NBUF];
	int i;

	cam_open(&c, O_RDWR);
	CHECK(cam_reqbufs(&c, 8) == 0);
	cam_map(&c);
	cam_queue_all(&c);
	cam_stream(&c, true);
	cam_frames(&c, 16);
	cam_stream(&c, false);
	/* STREAMOFF leaves dequeued buffers with the user; queue them. */
	for (i = 0; i < c.n; i++)
		(void)cam_qbuf(&c, i);
	small = c;
	CHECK(cam_reqbufs(&small, 2) == 0);
	snapshot(&c, copy);
	close(c.fd);
	compare_after(&c, copy);
}

/*
 * A process cannot take pages away from the driver.  This case also passes
 * without the fix: it guards the new buffer memory.
 */
static void
case_advise(void)
{
	struct cam c;
	struct v4l2_buffer b;
	int i, n;

	cam_open(&c, O_RDWR);
	CHECK(cam_reqbufs(&c, 4) == 0);
	cam_map(&c);
	cam_queue_all(&c);
	cam_stream(&c, true);
	for (n = 0; n < 50; n++) {
		for (i = 0; i < c.n; i++) {
			(void)msync(c.map[i], c.len, MS_INVALIDATE);
			(void)madvise(c.map[i], c.len, MADV_DONTNEED);
			(void)madvise(c.map[i], c.len, MADV_FREE);
		}
		CHECK(cam_dqbuf(&c, &b) == 0);
		CHECK(session_of(c.map[b.index], b.bytesused) != 0);
		CHECK(cam_qbuf(&c, b.index) == 0);
	}
	CHECK(mlock(c.map[0], c.len) == 0);
	CHECK(munlock(c.map[0], c.len) == 0);
	cam_frames(&c, 8);
	cam_stream(&c, false);
	close(c.fd);
}

static void
case_read(void)
{
	static uint8_t frame[ROWS * 4096], part[1000];
	struct pollfd pfd;
	struct cam c;
	size_t got;
	ssize_t r;
	uint32_t first, next;

	cam_open(&c, O_RDWR);
	CHECK(read(c.fd, frame, sizeof(frame)) == (ssize_t)sizeof(frame));
	(void)session_of(frame, sizeof(frame));
	memcpy(&first, frame, sizeof(first));
	/* A frame in several parts. */
	for (got = 0; got < sizeof(frame); got += r) {
		r = read(c.fd, part, sizeof(part));
		CHECK(r > 0 && got + r <= sizeof(frame));
		memcpy(frame + got, part, r);
	}
	(void)session_of(frame, sizeof(frame));
	memcpy(&next, frame, sizeof(next));
	CHECK(next > first);
	/* A bad address gives EFAULT and the next read() works. */
	CHECK(read(c.fd, (void *)1, sizeof(frame)) == -1 && errno == EFAULT);
	CHECK(read(c.fd, frame, sizeof(frame)) > 0);
	pfd.fd = c.fd;
	pfd.events = POLLIN;
	CHECK(poll(&pfd, 1, 2000) == 1 && (pfd.revents & POLLIN) != 0);
	CHECK(fcntl(c.fd, F_SETFL, O_NONBLOCK) == 0);
	while (read(c.fd, frame, sizeof(frame)) > 0)
		continue;
	CHECK(errno == EAGAIN);
	/* REQBUFS ends the stream that read() started. */
	CHECK(fcntl(c.fd, F_SETFL, 0) == 0);
	CHECK(cam_reqbufs(&c, 4) == 0);
	cam_map(&c);
	cam_queue_all(&c);
	cam_stream(&c, true);
	cam_frames(&c, 8);
	cam_stream(&c, false);
	close(c.fd);
}

/* Two files of one device, and what a descriptor still is. */
static void
case_files(void)
{
	struct stat fst, st;
	struct cam a, b;
	uint8_t *p;

	cam_open(&a, O_RDWR);
	cam_open(&b, O_RDWR);
	CHECK(fstat(a.fd, &fst) == 0 && stat(DEVICE, &st) == 0);
	CHECK(S_ISCHR(fst.st_mode) && fst.st_rdev == st.st_rdev);
	CHECK(cam_reqbufs(&a, 4) == 0);
	cam_map(&a);
	cam_queue_all(&a);
	cam_stream(&a, true);
	close(b.fd);
	cam_frames(&a, 8);
	/* A private mapping is a shared one, as for any device. */
	cam_stream(&a, false);
	p = mmap(NULL, a.len, PROT_READ, MAP_PRIVATE, a.fd, 0);
	CHECK(p != MAP_FAILED);
	a.map[0][100] ^= 0xff;
	CHECK(memcmp(p, a.map[0], a.len) == 0);
	CHECK(munmap(p, a.len) == 0);
	/* Arguments that must not map. */
	CHECK(mmap(NULL, a.len, PROT_READ, MAP_SHARED, a.fd, a.len * 64) ==
	    MAP_FAILED);
	CHECK(mmap(NULL, a.len * 64, PROT_READ, MAP_SHARED, a.fd, 0) ==
	    MAP_FAILED);
	cam_open(&b, O_RDONLY);
	CHECK(mmap(NULL, a.len, PROT_WRITE, MAP_SHARED, b.fd, 0) ==
	    MAP_FAILED && errno == EACCES);
	close(b.fd);
	close(a.fd);
}

/* A regression check: it also passes without the fix. */
static void
case_fork(void)
{
	struct cam c;
	pid_t pid;
	int status;

	cam_open(&c, O_RDWR);
	CHECK(cam_reqbufs(&c, 4) == 0);
	cam_map(&c);
	cam_queue_all(&c);
	cam_stream(&c, true);
	cam_frames(&c, 8);
	CHECK((pid = fork()) != -1);
	if (pid == 0) {
		cam_frames(&c, 8);
		_exit(0);
	}
	CHECK(waitpid(pid, &status, 0) == pid && status == 0);
	cam_frames(&c, 8);
	cam_stream(&c, false);
	close(c.fd);
}

struct sleeper {
	struct cam	*c;
	bool		use_read;
	int		error;
};

static void *
sleeper_main(void *arg)
{
	static uint8_t frame[ROWS * 4096];
	struct sleeper *s = arg;
	struct v4l2_buffer b;

	if (s->use_read)
		s->error = read(s->c->fd, frame, sizeof(frame)) == -1 ?
		    errno : 0;
	else
		s->error = cam_dqbuf(s->c, &b);
	return NULL;
}

static void
cam_format(struct cam *c, int width, int rows)
{
	struct v4l2_format f;

	memset(&f, 0, sizeof(f));
	f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	f.fmt.pix.width = width;
	f.fmt.pix.height = rows;
	f.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
	CHECK(ioctl(c->fd, VIDIOC_S_FMT, &f) == 0);
}

/*
 * Make a thread sleep on the descriptor.  DQBUF sleeps when the user holds all
 * buffers; they contain frames by then.  read() sleeps when frames stop.
 */
static void
sleeper_start(struct cam *c, struct sleeper *s, pthread_t *t, bool use_read)
{
	struct v4l2_buffer b;
	int i;

	cam_open(c, O_RDWR);
	if (use_read) {
		cam_format(c, 1, ROWS);
	} else {
		CHECK(cam_reqbufs(c, 4) == 0);
		cam_map(c);
		cam_queue_all(c);
		cam_stream(c, true);
		for (i = 0; i < c->n; i++)
			CHECK(cam_dqbuf(c, &b) == 0);
	}
	s->c = c;
	s->use_read = use_read;
	s->error = -1;
	CHECK(pthread_create(t, NULL, sleeper_main, s) == 0);
	usleep(300000);
	CHECK(s->error == -1);
}

/* close() returns while another thread sleeps on the descriptor. */
static void
case_closesleep(void)
{
	struct sleeper s;
	struct cam c;
	pthread_t t;

	int i;

	for (i = 0; i < 2; i++) {
		sleeper_start(&c, &s, &t, i != 0);
		CHECK(close(c.fd) == 0);
		CHECK(pthread_join(t, NULL) == 0);
		CHECK(s.error == EBADF);
		(void)other_session();
	}
}

static void
modctl_run(const char *cmd, const char *arg)
{
	char line[512];

	snprintf(line, sizeof(line), "/sbin/%s %s", cmd, arg);
	CHECK(system(line) == 0);
}

/* The device goes away under a sleeping thread and a mapping. */
static void
case_detach(void)
{
	struct sleeper s;
	struct cam c;
	struct v4l2_capability cap;
	uint8_t *copy[NBUF];
	pthread_t t;
	int i, loop;

	CHECK(module != NULL);
	for (loop = 0; loop < 10; loop++) {
		bool use_read = loop % 2 != 0;

		sleeper_start(&c, &s, &t, use_read);
		if (!use_read)
			snapshot(&c, copy);
		modctl_run("modunload", "videotestcap");
		CHECK(pthread_join(t, NULL) == 0);
		CHECK(s.error == EIO);
		for (i = 0; i < c.n; i++)
			CHECK(memcmp(c.map[i], copy[i], c.len) == 0);
		CHECK(ioctl(c.fd, VIDIOC_QUERYCAP, &cap) == -1 &&
		    errno == EIO);
		CHECK(mmap(NULL, c.len, PROT_READ, MAP_SHARED, c.fd, 0) ==
		    MAP_FAILED);
		modctl_run("modload", module);
		/* The old file and mapping do not reach the new device. */
		CHECK(ioctl(c.fd, VIDIOC_QUERYCAP, &cap) == -1);
		(void)other_session();
		CHECK(close(c.fd) == 0);
		for (i = 0; i < c.n; i++) {
			CHECK(memcmp(c.map[i], copy[i], c.len) == 0);
			c.map[i][0] ^= 0xff;
			CHECK(munmap(c.map[i], c.len) == 0);
			free(copy[i]);
		}
	}
}

/* REQBUFS ends read(): a sleeping read() must return. */
static void
case_switch(void)
{
	struct cam c;
	struct sleeper s;
	pthread_t t;

	sleeper_start(&c, &s, &t, true);
	CHECK(cam_reqbufs(&c, 4) == 0);
	CHECK(pthread_join(t, NULL) == 0);
	CHECK(s.error == EBUSY);
	close(c.fd);
}

static volatile bool stop_thread;

/* VIDIOC_S_FMT from a second thread. */
static void *
format_main(void *arg)
{
	int rows = 1;

	while (!stop_thread) {
		cam_format(arg, 2048, rows);
		rows = rows == 1 ? 8 : 1;
	}
	return NULL;
}

/*
 * The frame size changes while REQBUFS allocates.  A stress: it passes when
 * the kernel reports nothing.
 */
static void
case_format(void)
{
	static uint8_t frame[8 * 4096];
	struct cam c;
	pthread_t t;
	int i, j;

	for (i = 0; i < 300; i++) {
		cam_open(&c, O_RDWR);
		stop_thread = false;
		CHECK(pthread_create(&t, NULL, format_main, &c) == 0);
		if (i % 2 != 0) {
			(void)fcntl(c.fd, F_SETFL, O_NONBLOCK);
			for (j = 0; j < 5; j++) {
				(void)read(c.fd, frame, sizeof(frame));
				usleep(10000);
			}
		} else {
			CHECK(cam_reqbufs(&c, 8) == 0);
			cam_map(&c);
			cam_queue_all(&c);
			cam_stream(&c, true);
			usleep(50000);
			cam_stream(&c, false);
			for (j = 0; j < c.n; j++)
				CHECK(munmap(c.map[j], c.len) == 0);
		}
		stop_thread = true;
		CHECK(pthread_join(t, NULL) == 0);
		/* The last close: the next open has no method yet. */
		close(c.fd);
	}
}

/* QBUF and QUERYBUF of the last index from a second thread. */
static void *
index_main(void *arg)
{
	struct cam *c = arg;
	struct v4l2_buffer b;

	while (!stop_thread) {
		memset(&b, 0, sizeof(b));
		b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		b.memory = V4L2_MEMORY_MMAP;
		b.index = NBUF - 1;
		(void)ioctl(c->fd, VIDIOC_QUERYBUF, &b);
		(void)cam_qbuf(c, NBUF - 1);
	}
	return NULL;
}

/* The number of buffers changes under QBUF.  A stress, as above. */
static void
case_race(void)
{
	struct cam c;
	pthread_t t;
	int i, k;

	cam_open(&c, O_RDWR);
	stop_thread = false;
	CHECK(cam_reqbufs(&c, NBUF) == 0);
	CHECK(pthread_create(&t, NULL, index_main, &c) == 0);
	for (i = 0; i < 2000; i++) {
		/* The other thread can queue the last buffer first. */
		for (k = 0; k < c.n; k++)
			(void)cam_qbuf(&c, k);
		CHECK(cam_reqbufs(&c, i % 2 != 0 ? NBUF : 2) == 0);
	}
	stop_thread = true;
	CHECK(pthread_join(t, NULL) == 0);
	close(c.fd);
}

/* Many short sessions, for leaks and late reports. */
static void
case_churn(void)
{
	int i;

	for (i = 0; i < 100; i++)
		other_session();
}

static const struct {
	const char *name;
	void (*run)(void);
} cases[] = {
	{ "streaming", case_streaming },
	{ "unmapclose", case_unmapclose },
	{ "unmapshrink", case_unmapshrink },
	{ "shrink", case_shrink },
	{ "requeue", case_requeue },
	{ "advise", case_advise },
	{ "read", case_read },
	{ "files", case_files },
	{ "fork", case_fork },
	{ "closesleep", case_closesleep },
	{ "detach", case_detach },
	{ "switch", case_switch },
	{ "format", case_format },
	{ "race", case_race },
	{ "churn", case_churn },
};

int
main(int argc, char **argv)
{
	int ch, i, j, status, failed = 0;
	pid_t pid;

	setvbuf(stdout, NULL, _IOLBF, 0);
	while ((ch = getopt(argc, argv, "m:")) != -1) {
		if (ch != 'm')
			errx(2, "usage: video-lifetime [-m module] [case ...]");
		module = optarg;
	}
	for (i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++) {
		for (j = optind; j < argc; j++)
			if (strcmp(argv[j], cases[i].name) == 0)
				break;
		if (optind < argc && j == argc)
			continue;
		printf("CASE %s\n", cases[i].name);
		CHECK((pid = fork()) != -1);
		if (pid == 0) {
			alarm(240);
			cases[i].run();
			_exit(0);
		}
		CHECK(waitpid(pid, &status, 0) == pid);
		if (status != 0)
			failed++;
		printf("%s %s (status %#x)\n",
		    status == 0 ? "PASS" : "FAIL", cases[i].name, status);
	}
	printf("video-lifetime: %d failed\n", failed);
	return failed != 0;
}
