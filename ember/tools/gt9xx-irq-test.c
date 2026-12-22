/* Origin: EmberBSD - model the GT9xx chip, its INT line and the thread. */
/* SPDX-License-Identifier: BSD-2-Clause */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "gt9xx_frame.h"
#include "gt9xx_trace.h"

/*
 * The kernel around the driver.  The driver thread is a real thread that
 * runs only while the test waits for it, so every run is deterministic.
 */
typedef void *device_t;
typedef void *i2c_tag_t;
typedef int i2c_addr_t;
typedef void lwp_t;
typedef void pmf_qual_t;
typedef int kmutex_t;
typedef int kcondvar_t;

#define KM_SLEEP	0
struct sysctllog;
#define HZ		100
#define mstohz(ms)	((ms) * HZ / 1000)
#define MAX(a, b)	((a) > (b) ? (a) : (b))
#define KASSERT(x)	assert(x)
#define KERNEL_LOCKED_P()	true
/* A BSD host has it in sys/cdefs.h already. */
#ifndef __UNCONST
#define __UNCONST(x)	((void *)(uintptr_t)(x))
#endif
#define I2C_OP_READ_WITH_STOP	1
#define I2C_OP_WRITE_WITH_STOP	2
#define WSMOUSE_INPUT_ABSOLUTE_X	1
#define WSMOUSE_INPUT_ABSOLUTE_Y	2

static pthread_mutex_t baton = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t baton_cv = PTHREAD_COND_INITIALIZER;
static bool driver_turn, driver_exited, sleeping, signalled, timed_out;
static int sleep_ticks;

static void
pass_baton(bool to_driver)
{

	pthread_mutex_lock(&baton);
	driver_turn = to_driver;
	pthread_cond_broadcast(&baton_cv);
	while (driver_turn == to_driver)
		pthread_cond_wait(&baton_cv, &baton);
	pthread_mutex_unlock(&baton);
}

static void mutex_enter(kmutex_t *m) { assert((*m)++ == 0); }
static void mutex_exit(kmutex_t *m) { assert(--(*m) == 0); }
/* A signal with no sleeper is lost, as with a real condition variable. */
static void
cv_signal(kcondvar_t *cv)
{

	if (sleeping)
		signalled = true;
}
static void cv_broadcast(kcondvar_t *cv) { }
static void cv_destroy(kcondvar_t *cv) { }
static void mutex_destroy(kmutex_t *m) { assert(*m == 0); }

static int
driver_sleep(kmutex_t *m, int ticks)
{

	mutex_exit(m);
	sleep_ticks = ticks;
	timed_out = false;
	sleeping = true;
	pass_baton(false);
	sleeping = false;
	mutex_enter(m);
	return timed_out ? EWOULDBLOCK : 0;
}

static void cv_wait(kcondvar_t *, kmutex_t *);

static int
cv_timedwait(kcondvar_t *cv, kmutex_t *m, int ticks)
{

	assert(ticks > 0);
	return driver_sleep(m, ticks);
}

static void
kthread_exit(int code)
{

	pthread_mutex_lock(&baton);
	driver_exited = true;
	driver_turn = false;
	pthread_cond_broadcast(&baton_cv);
	pthread_mutex_unlock(&baton);
	pthread_exit(NULL);
}

/* A clock that only the model moves; a bus transfer takes 300 us. */
static uint64_t clock_us;
static void
nanouptime(struct timespec *ts)
{

	ts->tv_sec = clock_us / 1000000;
	ts->tv_nsec = clock_us % 1000000 * 1000;
}
static unsigned int allocated;
static void *
kmem_zalloc(size_t size, int flags)
{

	allocated++;
	return calloc(1, size);
}
static void
kmem_free(void *p, size_t size)
{

	allocated--;
	free(p);
}
static void sysctl_teardown(struct sysctllog **log) { }

static void *device_private(device_t dev) { return dev; }
static int spltty(void) { return 0; }
static void splx(int s) { }
static const char *device_xname(device_t dev) { return "gt9xx0"; }

static unsigned int errors_printed;
static void
aprint_error_dev(device_t dev, const char *fmt, ...)
{

	errors_printed++;
}

/* What wsmouse received. */
static unsigned int reports;
static unsigned int last_buttons;
static int last_x, last_y;
static void
wsmouse_input(device_t dev, unsigned int buttons, int x, int y, int z, int w,
    unsigned int flags)
{

	reports++;
	last_buttons = buttons;
	last_x = x;
	last_y = y;
}

/* The chip: one report register, one coordinate block, one INT line. */
static uint8_t status;
static uint8_t points[80];
static unsigned int bus_reads, acks;
static bool bus_broken, line_broken;
static int (*handler)(void *);
static void *handler_arg;
static bool masked;
static void (*during_ack)(void);
static bool stall_ack;

static int iic_acquire_bus(i2c_tag_t tag, int flags) { return 0; }
static void iic_release_bus(i2c_tag_t tag, int flags) { }

static int
iic_exec(i2c_tag_t tag, int op, i2c_addr_t addr, const void *cmd,
    size_t cmdlen, void *buf, size_t len, int flags)
{
	const uint8_t *c = cmd;
	const unsigned int reg = c[0] << 8 | c[1];

	clock_us += 300;
	if (bus_broken)
		return EIO;
	if (op == I2C_OP_WRITE_WITH_STOP) {
		assert(reg == 0x814e && len == 1 && *(uint8_t *)buf == 0);
		if (stall_ack) {
			/* The thread sleeps in the transfer. */
			stall_ack = false;
			pass_baton(false);
		}
		status = 0;
		acks++;
		if (during_ack != NULL) {
			void (*hook)(void) = during_ack;

			during_ack = NULL;
			hook();
		}
		return 0;
	}
	bus_reads++;
	if (reg == 0x814e) {
		/* The status alone, or with the first contact. */
		assert(len == 1 || len == 9);
		*(uint8_t *)buf = status;
		memcpy((uint8_t *)buf + 1, points, len - 1);
	} else {
		assert(reg >= 0x814f && reg - 0x814f + len <= sizeof(points));
		memcpy(buf, points + (reg - 0x814f), len);
	}
	return 0;
}

/* The interrupt controller. */
static unsigned int establishes, trigger_seen;
static bool establish_fails;
static void *
gt9xx_fdt_intr_establish(int phandle, unsigned int mode,
    int (*func)(void *), void *arg, const char *xname)
{

	if (establish_fails)
		return NULL;
	establishes++;
	trigger_seen = mode;
	handler = func;
	handler_arg = arg;
	masked = false;
	return &handler;
}
static void fdtbus_intr_mask(int phandle, void *ih) { masked = true; }
static void fdtbus_intr_unmask(int phandle, void *ih) { masked = false; }

static unsigned int disestablishes, barriers, deregisters;
static void
fdtbus_intr_disestablish(int phandle, void *ih)
{

	assert(driver_exited);
	disestablishes++;
	handler = NULL;
}
static void xc_barrier(unsigned int flags) { barriers++; }
static void pmf_device_deregister(device_t dev) { deregisters++; }
static int config_detach_children(device_t, int);
static int kthread_join(lwp_t *);

#include "gt9xx-driver.inc"

static struct gt9xx_softc sc;
static pthread_t thread;
static int mouse;

/* The thread waits on sc_cv; suspend waits on sc_idle for the thread. */
static void
cv_wait(kcondvar_t *cv, kmutex_t *m)
{

	if (cv == &sc.sc_idle) {
		mutex_exit(m);
		pass_baton(true);
		mutex_enter(m);
		return;
	}
	(void)driver_sleep(m, 0);
}

static void *
thread_start(void *arg)
{

	pthread_mutex_lock(&baton);
	while (!driver_turn)
		pthread_cond_wait(&baton_cv, &baton);
	pthread_mutex_unlock(&baton);
	mutex_enter(&sc.sc_lock);
	mutex_exit(&sc.sc_lock);
	gt9xx_poll(&sc);
	return NULL;
}

/* Run the thread until it has no wakeup left. */
static void
run(void)
{
	unsigned int passes = 0;

	while (signalled && !driver_exited) {
		assert(++passes < 100);
		signalled = false;
		pass_baton(true);
	}
}

/* Let the sleep of the thread time out. */
static void
expire(void)
{

	assert(!signalled && !driver_exited && sleep_ticks > 0);
	timed_out = true;
	pass_baton(true);
	run();
}

/* The chip puts a report in its registers. */
static void
chip_load(unsigned int count, unsigned int x, unsigned int y)
{

	memset(points, 0, sizeof(points));
	points[1] = x;
	points[2] = x >> 8;
	points[3] = y;
	points[4] = y >> 8;
	status = 0x80 | count;
}

/* The chip pulses INT. */
static void
chip_edge(void)
{

	if (!line_broken && handler != NULL && !masked)
		handler(handler_arg);
}

static void
touch(unsigned int x, unsigned int y)
{

	chip_load(1, x, y);
	chip_edge();
	run();
}

static void
lift(void)
{

	chip_load(0, 0, 0);
	chip_edge();
	run();
}

static void
boot(int trigger)
{

	memset(&sc, 0, sizeof(sc));
	sc.sc_maxx = 800;
	sc.sc_maxy = 1280;
	sc.sc_contacts = 5;
	sc.sc_trigger = trigger;
	sc.sc_ready = true;
	sc.sc_mouse = &mouse;
	sc.sc_thread = &thread;
	status = 0;
	reports = bus_reads = acks = errors_printed = establishes = 0;
	last_buttons = 0;
	bus_broken = line_broken = masked = establish_fails = false;
	clock_us = 0;
	handler = NULL;
	during_ack = NULL;
	driver_turn = driver_exited = false;
	sleeping = signalled = stall_ack = false;
	disestablishes = barriers = deregisters = 0;
	assert(pthread_create(&thread, NULL, thread_start, NULL) == 0);
	pass_baton(true);
	run();
}

static void
halt(void)
{

	gt9xx_wake(&sc, true);
	run();
	assert(driver_exited);
	assert(pthread_join(thread, NULL) == 0);
}

static int
config_detach_children(device_t dev, int flags)
{

	gt9xx_childdet(dev, sc.sc_mouse);
	return 0;
}

static int
kthread_join(lwp_t *lwp)
{

	run();
	assert(driver_exited);
	assert(pthread_join(thread, NULL) == 0);
	return 0;
}

static void
open_device(void)
{

	assert(gt9xx_enable(&sc) == 0);
	run();
}

static void
close_device(void)
{

	gt9xx_disable(&sc);
	run();
}

/* A board without an INT line works as before. */
static void
test_no_line(void)
{

	boot(-1);
	assert(sleep_ticks == 0 && bus_reads == 0);
	open_device();
	assert(sleep_ticks == 2 && handler == NULL && establishes == 0);
	chip_load(1, 10, 20);
	expire();
	assert(reports == 1 && last_buttons == 1 && last_x == 10 && last_y == 20);
	assert(sleep_ticks == 2);
	chip_load(0, 0, 0);
	expire();
	assert(reports == 2 && last_buttons == 0 && last_x == 10);
	close_device();
	assert(sleep_ticks == 0 && errors_printed == 0);
	halt();
}

/* A working line: hold and release, then silence. */
static void
test_line(void)
{
	unsigned int quiet;

	boot(1);
	assert(sleep_ticks == 0);
	open_device();
	assert(establishes == 1 && trigger_seen == 1 && !masked);
	/* Unproven: a slow poll until the first touch. */
	assert(sleep_ticks == 10);
	touch(100, 200);
	assert(reports == 1 && last_buttons == 1 && last_x == 100);
	assert(sc.sc_proven && acks == 1 && status == 0 && sleep_ticks == 10);
	touch(101, 201);
	touch(101, 201);
	assert(reports == 3 && last_buttons == 1 && last_x == 101);
	/* A finger that rests sends no release by itself. */
	expire();
	assert(reports == 3 && sleep_ticks == 10);
	lift();
	assert(reports == 4 && last_buttons == 0 && last_x == 101);
	/* Idle: no timeout and no bus traffic. */
	quiet = bus_reads;
	assert(sleep_ticks == 0 && bus_reads == quiet && errors_printed == 0);
	halt();
}

/* The release edge is lost: the slow timeout finds the report. */
static void
test_missed_interrupt(void)
{

	boot(1);
	open_device();
	touch(5, 6);
	chip_load(0, 0, 0);
	assert(sc.sc_pressed && sleep_ticks == 10);
	expire();
	assert(last_buttons == 0 && sleep_ticks == 0);
	halt();
}

/* An interrupt without a report does no harm and ends. */
static void
test_spurious_interrupt(void)
{

	boot(0);
	open_device();
	/* Noise on the line proves nothing. */
	chip_edge();
	run();
	expire();
	expire();
	assert(!sc.sc_proven && sleep_ticks == 10 && reports == 0);
	touch(5, 6);
	lift();
	reports = acks = 0;
	chip_edge();
	run();
	assert(reports == 0 && acks == 0 && sleep_ticks == 1);
	expire();
	assert(sleep_ticks == 1);
	expire();
	assert(sleep_ticks == 0 && reports == 0 && acks == 0);
	halt();
}

/* The report becomes ready after its interrupt. */
static void
test_late_report(void)
{

	boot(1);
	open_device();
	chip_edge();
	run();
	assert(reports == 0 && sleep_ticks == 1);
	chip_load(1, 7, 8);
	expire();
	assert(reports == 1 && last_x == 7 && sc.sc_proven);
	halt();
}

/* A second report and its edge arrive between the read and the ack. */
static void
next_report(void)
{

	chip_load(0, 0, 0);
	chip_edge();
}

static void
test_edge_during_service(void)
{

	boot(1);
	open_device();
	during_ack = next_report;
	touch(30, 40);
	assert(reports == 2 && last_buttons == 0 && acks == 2);
	assert(sleep_ticks == 0);
	halt();
}

/* The device tree names a line that stays silent. */
static void
test_silent_line(void)
{

	boot(1);
	line_broken = true;
	open_device();
	assert(sleep_ticks == 10);
	chip_load(1, 1, 2);
	expire();
	assert(reports == 1 && sleep_ticks == 2);
	for (int i = 0; i < 10; i++) {
		chip_load(1, 1, 2);
		expire();
	}
	assert(reports == 11 && !sc.sc_proven && errors_printed == 1);
	chip_load(0, 0, 0);
	expire();
	assert(last_buttons == 0 && sleep_ticks == 10);
	close_device();
	assert(sleep_ticks == 0);
	halt();
}

static void
test_establish_failure(void)
{

	boot(1);
	establish_fails = true;
	open_device();
	assert(sleep_ticks == 2 && errors_printed == 1);
	chip_load(1, 3, 4);
	expire();
	assert(reports == 1);
	halt();
}

/* Close masks the line; open reads a report that waited. */
static void
test_close(void)
{

	boot(1);
	open_device();
	touch(1, 1);
	close_device();
	assert(masked && sleep_ticks == 0);
	bus_reads = 0;
	chip_load(0, 0, 0);
	chip_edge();
	run();
	/* Another pin of the bank may still call a masked handler. */
	handler(handler_arg);
	run();
	assert(bus_reads == 0 && sleep_ticks == 0);
	reports = 0;
	open_device();
	assert(!masked && establishes == 1 && acks == 2);
	assert(reports == 1 && last_buttons == 0 && sleep_ticks == 10);
	touch(2, 2);
	lift();
	assert(sc.sc_proven && sleep_ticks == 0);
	/* The line dies.  A reopen polls again. */
	line_broken = true;
	close_device();
	open_device();
	chip_load(1, 3, 3);
	expire();
	assert(last_buttons == 1 && last_x == 3);
	halt();
}

static void
test_sleep(void)
{

	boot(1);
	open_device();
	touch(9, 9);
	assert(gt9xx_suspend(&sc, NULL));
	run();
	assert(last_buttons == 0 && !sc.sc_pressed && masked);
	assert(sleep_ticks == 0);
	bus_reads = 0;
	handler(handler_arg);
	run();
	assert(bus_reads == 0);
	assert(gt9xx_resume(&sc, NULL));
	run();
	/* The line has to prove itself again. */
	assert(!masked && !sc.sc_proven && bus_reads == 1 && sleep_ticks == 10);
	touch(11, 12);
	assert(last_buttons == 1 && sc.sc_proven);
	halt();
}

/* Suspend in the middle of a transfer waits for its end. */
static void
test_sleep_mid_transfer(void)
{

	boot(1);
	open_device();
	touch(9, 9);
	stall_ack = true;
	chip_load(1, 10, 10);
	chip_edge();
	signalled = false;
	pass_baton(true);
	assert(sc.sc_busy && acks == 1);
	reports = 0;
	assert(gt9xx_suspend(&sc, NULL));
	assert(!sc.sc_busy && acks == 2);
	/* The release came from suspend; no press followed it. */
	assert(reports == 1 && last_buttons == 0);
	run();
	halt();
}

/* Detach with a finger down stops the thread, then drops the line. */
static void
test_detach(void)
{

	boot(1);
	open_device();
	touch(1, 2);
	assert(gt9xx_detach(&sc, 0) == 0);
	assert(driver_exited && masked && sc.sc_thread == NULL);
	assert(disestablishes == 1 && barriers == 1 && deregisters == 1);
}

/* The controller drops off the bus with a finger down, then returns. */
static void
test_disconnect(void)
{

	boot(1);
	open_device();
	touch(50, 60);
	lift();
	touch(50, 60);
	bus_broken = true;
	chip_edge();
	run();
	assert(last_buttons == 0 && !sc.sc_pressed && sleep_ticks == 10);
	expire();
	assert(sleep_ticks == 10);
	bus_broken = false;
	status = 0;
	expire();
	assert(sleep_ticks == 0);
	touch(51, 61);
	assert(last_buttons == 1 && last_x == 51);
	halt();
}

/* One transfer brings an announced contact; a second one only the others. */
static void
test_transfers(void)
{

	boot(1);
	open_device();
	touch(5, 6);
	bus_reads = 0;
	touch(7, 8);
	assert(bus_reads == 1 && last_x == 7 && last_y == 8);
	chip_load(2, 9, 10);
	/* The second contact has a higher ID and does not move the pointer. */
	points[8] = 1;
	bus_reads = 0;
	chip_edge();
	run();
	assert(bus_reads == 2 && last_x == 9 && last_y == 10);
	lift();
	halt();
}

/* The text of the trace, as hw.gt9xx0.trace prints it. */
static const char *
trace_text(void)
{
	static char text[GT9XX_TRACE_TEXT];

	assert(gt9xx_trace_format(sc.sc_trace, text, sizeof(text)) ==
	    strlen(text));
	return text;
}

#define TRACE_HEAD	"seq intr_us report_us pressed x y\n"

/* Each report carries the time of its edge and of its delivery. */
static void
test_trace(void)
{

	boot(1);
	open_device();
	touch(1, 1);
	assert(sc.sc_trace == NULL && strcmp(trace_text(), TRACE_HEAD) == 0);
	lift();
	gt9xx_trace_set(&sc, true);
	clock_us = 2000000;
	/* One read of the contact and one acknowledge. */
	touch(100, 200);
	clock_us = 3000000;
	/* The edge comes before the report: the first recheck finds it. */
	chip_edge();
	run();
	chip_load(1, 101, 201);
	clock_us = 3010000;
	expire();
	/* An edge without a report does not stick to the next one. */
	chip_edge();
	run();
	expire();
	expire();
	clock_us = 4000000;
	chip_load(1, 102, 202);
	expire();
	/* A release that the driver makes itself has no edge. */
	bus_broken = true;
	clock_us = 5000000;
	chip_edge();
	run();
	bus_broken = false;
	assert(strcmp(trace_text(), TRACE_HEAD
	    "0 2000000 2000600 1 100 200\n"
	    "1 3000000 3010600 1 101 201\n"
	    "2 0 4000600 1 102 202\n"
	    "3 0 5000300 0 102 202\n") == 0);
	/* Off keeps the ring; on clears it. */
	gt9xx_trace_set(&sc, false);
	status = 0;
	touch(7, 7);
	assert(sc.sc_trace->count == 4);
	gt9xx_trace_set(&sc, true);
	assert(strcmp(trace_text(), TRACE_HEAD) == 0 && allocated == 1);
	assert(gt9xx_detach(&sc, 0) == 0);
	assert(allocated == 0);
}

/* A polled report says so; the ring keeps the last reports, oldest first. */
static void
test_trace_ring(void)
{
	static char text[GT9XX_TRACE_TEXT];
	struct gt9xx_trace *trace;
	const char *p;
	unsigned int lines = 0;
	size_t len;

	boot(-1);
	open_device();
	gt9xx_trace_set(&sc, true);
	chip_load(1, 3, 4);
	clock_us = 7000000;
	expire();
	assert(strcmp(trace_text(), TRACE_HEAD "0 0 7000900 1 3 4\n") == 0);
	halt();
	trace = sc.sc_trace;
	for (unsigned int i = 1; i < GT9XX_TRACE_SLOTS + 88; i++)
		gt9xx_trace_record(trace, UINT64_MAX, UINT64_MAX, true,
		    UINT16_MAX, UINT16_MAX);
	/* The widest lines fit. */
	trace->count += 4000000000u;
	len = gt9xx_trace_format(trace, text, sizeof(text));
	assert(len == strlen(text) && text[len - 1] == '\n');
	for (p = text; (p = strchr(p, '\n')) != NULL; p++)
		lines++;
	assert(lines == GT9XX_TRACE_SLOTS + 1);
	/* A short buffer keeps whole lines. */
	len = gt9xx_trace_format(trace, text, 100);
	assert(len == strlen(text) && len < 100 && text[len - 1] == '\n');
	trace->count = GT9XX_TRACE_SLOTS + 88;
	len = gt9xx_trace_format(trace, text, sizeof(text));
	assert(strncmp(text + strlen(TRACE_HEAD), "88 ", 3) == 0);
	kmem_free(trace, sizeof(*trace));
}

int
main(void)
{

	test_no_line();
	test_line();
	test_missed_interrupt();
	test_spurious_interrupt();
	test_late_report();
	test_edge_during_service();
	test_silent_line();
	test_establish_failure();
	test_close();
	test_sleep();
	test_sleep_mid_transfer();
	test_detach();
	test_disconnect();
	test_transfers();
	test_trace();
	test_trace_ring();
	puts("PASS");
	return 0;
}
