/* Origin: EmberBSD - expose Goodix GT9xx touchscreens as a wscons pointer. */
/* SPDX-License-Identifier: BSD-2-Clause */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/device.h>
#include <sys/kernel.h>
#include <sys/kthread.h>
#include <sys/module.h>
#include <sys/proc.h>
#include <sys/bus.h>
#include <sys/kmem.h>
#include <sys/mutex.h>
#include <sys/condvar.h>
#include <sys/xcall.h>
#include <sys/sysctl.h>
#include <sys/time.h>

#include <dev/i2c/i2cvar.h>
#ifndef _MODULE
#include "opt_fdt.h"
#endif

#include <dev/wscons/wsconsio.h>
#include <dev/wscons/wsmousevar.h>
#include "gt9xx_frame.h"
#include "gt9xx_trace.h"

#ifdef FDT
#include <dev/fdt/fdtvar.h>
#include "gt9xx_fdt.h"
#endif

/*
 * The thread reads the chip when the INT line says so.  It polls when the
 * board describes no line, and while the line has not yet proven itself.
 *
 * To measure touch latency, set hw.<dev>.trace_enable and read
 * hw.<dev>.trace: one line per report with the CLOCK_MONOTONIC time of its
 * interrupt (0: none) and of its delivery to wsmouse.  Only the superuser
 * may read it, because positions on an on-screen keyboard spell passwords.
 */
#define GT9XX_POLL_MS		20	/* no line, or a finger on the glass */
#define GT9XX_IDLE_MS		100	/* unproven line, nothing touches */
#define GT9XX_BACKSTOP_MS	100	/* proven line, lost release or error */
#define GT9XX_RECHECK_MS	10	/* INT came before the report */
#define GT9XX_RECHECKS		2
#define GT9XX_UNPROVEN_FRAMES	5	/* polled frames before we complain */

struct gt9xx_softc {
	device_t sc_dev, sc_mouse;
	i2c_tag_t sc_tag;
	i2c_addr_t sc_addr;
	lwp_t *sc_thread;
	bool sc_ready, sc_enabled, sc_dying, sc_pressed;
	uint16_t sc_maxx, sc_maxy, sc_x, sc_y;
	unsigned int sc_contacts;
	/*
	 * sc_lock covers sc_pending, sc_irq, sc_busy, sc_dying, sc_tracing
	 * and sc_intr_us.
	 */
	kmutex_t sc_lock;
	kcondvar_t sc_cv, sc_idle;
	bool sc_pending, sc_irq, sc_busy;
	/* The rest changes under the kernel lock only. */
	bool sc_suspended, sc_proven, sc_retry, sc_warned;
	unsigned int sc_recheck, sc_polled;
	int sc_trigger;		/* Goodix INT trigger mode, or -1: no line */
	int sc_phandle;
	void *sc_ih;
	/* Latency trace, off until enabled. */
	struct sysctllog *sc_log;
	struct gt9xx_trace *sc_trace;
	bool sc_tracing;
	uint64_t sc_intr_us;	/* first edge not yet taken by the thread */
	uint64_t sc_edge_us;	/* edge of the report in service, or 0 */
};

static int gt9xx_match(device_t, cfdata_t, void *);
static void gt9xx_attach(device_t, device_t, void *);
static int gt9xx_detach(device_t, int);
static void gt9xx_childdet(device_t, device_t);
static int gt9xx_enable(void *);
static void gt9xx_disable(void *);
static int gt9xx_ioctl(void *, u_long, void *, int, struct lwp *);
static void gt9xx_poll(void *);
static bool gt9xx_suspend(device_t, const pmf_qual_t *);
static bool gt9xx_resume(device_t, const pmf_qual_t *);

CFATTACH_DECL2_NEW(gt9xx, sizeof(struct gt9xx_softc), gt9xx_match,
    gt9xx_attach, gt9xx_detach, NULL, NULL, gt9xx_childdet);

static const struct device_compatible_entry gt9110_acpi[] = {
	{ .compat = "GDIX1002" },
	DEVICE_COMPAT_EOL
};
static const struct wsmouse_accessops gt9xx_accessops = {
	.enable = gt9xx_enable,
	.ioctl = gt9xx_ioctl,
	.disable = gt9xx_disable,
};

static int
gt9xx_read(struct gt9xx_softc *sc, uint16_t reg, void *data, size_t len)
{
	const uint8_t cmd[2] = {reg >> 8, reg & 255};
	int error;

	error = iic_acquire_bus(sc->sc_tag, 0);
	if (error != 0)
		return (error);
	error = iic_exec(sc->sc_tag, I2C_OP_READ_WITH_STOP, sc->sc_addr,
	    cmd, sizeof(cmd), data, len, 0);
	iic_release_bus(sc->sc_tag, 0);
	return (error);
}

static int
gt9xx_ack(struct gt9xx_softc *sc)
{
	const uint8_t cmd[2] = {0x81, 0x4e}, zero = 0;
	int error;

	error = iic_acquire_bus(sc->sc_tag, 0);
	if (error != 0)
		return (error);
	error = iic_exec(sc->sc_tag, I2C_OP_WRITE_WITH_STOP, sc->sc_addr,
	    cmd, sizeof(cmd), __UNCONST(&zero), 1, 0);
	iic_release_bus(sc->sc_tag, 0);
	return (error);
}

/* The clock of CLOCK_MONOTONIC, so that programs can compare. */
static uint64_t
gt9xx_now_us(void)
{
	struct timespec now;

	nanouptime(&now);
	return (uint64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
}

/* Turn the trace on, with an empty ring, or off.  The ring stays readable. */
static void
gt9xx_trace_set(struct gt9xx_softc *sc, bool on)
{
	struct gt9xx_trace *trace;

	if (on) {
		if (sc->sc_trace == NULL) {
			trace = kmem_zalloc(sizeof(*trace), KM_SLEEP);
			/* Another enable may have run while we slept. */
			if (sc->sc_trace == NULL)
				sc->sc_trace = trace;
			else
				kmem_free(trace, sizeof(*trace));
		}
		sc->sc_trace->count = 0;
	}
	mutex_enter(&sc->sc_lock);
	sc->sc_tracing = on;
	sc->sc_intr_us = 0;
	mutex_exit(&sc->sc_lock);
}

static void
gt9xx_report(struct gt9xx_softc *sc, bool pressed, uint16_t x, uint16_t y)
{
	int s;

	KASSERT(KERNEL_LOCKED_P());
	if (sc->sc_mouse == NULL || !sc->sc_enabled)
		return;
	if (!pressed) {
		x = sc->sc_x;
		y = sc->sc_y;
	}
	if (sc->sc_tracing)
		gt9xx_trace_record(sc->sc_trace, sc->sc_edge_us,
		    gt9xx_now_us(), pressed, x, y);
	sc->sc_edge_us = 0;
	s = spltty();
	wsmouse_input(sc->sc_mouse, pressed ? 1 : 0, x, y, 0, 0,
	    WSMOUSE_INPUT_ABSOLUTE_X | WSMOUSE_INPUT_ABSOLUTE_Y);
	splx(s);
	sc->sc_pressed = pressed;
	sc->sc_x = x;
	sc->sc_y = y;
}

static bool
gt9xx_active(const struct gt9xx_softc *sc)
{

	return sc->sc_enabled && !sc->sc_suspended && sc->sc_mouse != NULL;
}

static void
gt9xx_wake(struct gt9xx_softc *sc, bool dying)
{

	mutex_enter(&sc->sc_lock);
	sc->sc_pending = true;
	if (dying)
		sc->sc_dying = true;
	cv_signal(&sc->sc_cv);
	mutex_exit(&sc->sc_lock);
}

#ifdef FDT
/* Interrupt context: no I2C here, the thread reads the chip. */
static int
gt9xx_intr(void *arg)
{
	struct gt9xx_softc *sc = arg;

	mutex_enter(&sc->sc_lock);
	if (sc->sc_tracing && !sc->sc_irq)
		sc->sc_intr_us = gt9xx_now_us();
	sc->sc_pending = sc->sc_irq = true;
	cv_signal(&sc->sc_cv);
	mutex_exit(&sc->sc_lock);
	return 1;
}
#endif

/* How long the thread may sleep; 0 is until somebody wakes it. */
static int
gt9xx_wait_ticks(const struct gt9xx_softc *sc)
{

	if (!gt9xx_active(sc))
		return 0;
	if (sc->sc_ih == NULL)
		return MAX(1, mstohz(GT9XX_POLL_MS));
	if (sc->sc_recheck != 0)
		return MAX(1, mstohz(GT9XX_RECHECK_MS));
	if (!sc->sc_proven)
		return MAX(1, mstohz(sc->sc_pressed ?
		    GT9XX_POLL_MS : GT9XX_IDLE_MS));
	if (sc->sc_pressed || sc->sc_retry)
		return MAX(1, mstohz(GT9XX_BACKSTOP_MS));
	return 0;
}

/* A ready report: did the INT line announce it? */
static void
gt9xx_prove(struct gt9xx_softc *sc, bool irq)
{

	if (sc->sc_ih == NULL)
		return;
	if (irq || sc->sc_recheck != 0) {
		sc->sc_proven = true;
		sc->sc_polled = 0;
	} else if (!sc->sc_proven && !sc->sc_warned &&
	    ++sc->sc_polled >= GT9XX_UNPROVEN_FRAMES) {
		aprint_error_dev(sc->sc_dev,
		    "no interrupt from the INT line, polling\n");
		sc->sc_warned = true;
	}
}

/* Read, decode and acknowledge one report. */
static void
gt9xx_service(struct gt9xx_softc *sc, bool irq)
{
	struct gt9xx_contact point;
	uint8_t data[81];
	unsigned int count;
	size_t frame_size, first;
	int error, decoded;

	KASSERT(KERNEL_LOCKED_P());
	if (!gt9xx_active(sc))
		return;
	/*
	 * When a contact is expected, read the status and the first contact in
	 * one transfer.  A second transfer costs seven more bus interrupts.
	 */
	first = irq || sc->sc_pressed ? gt9xx_report_size(1, 1) : 1;
	error = gt9xx_read(sc, 0x814e, data, first);
	if (error != 0)
		goto failed;
	if ((data[0] & 0x80) == 0) {
		if (irq)
			sc->sc_recheck = GT9XX_RECHECKS;
		else if (sc->sc_recheck != 0)
			sc->sc_recheck--;
		/* No report will claim this edge. */
		if (sc->sc_recheck == 0)
			sc->sc_edge_us = 0;
		sc->sc_retry = false;
		return;
	}
	gt9xx_prove(sc, irq);
	sc->sc_recheck = 0;
	count = data[0] & 15;
	frame_size = gt9xx_report_size(count, sc->sc_contacts);
	if (frame_size > first)
		error = gt9xx_read(sc, 0x814e + first, data + first,
		    frame_size - first);
	decoded = error == 0 ? gt9xx_decode_frame(data, frame_size,
	    sc->sc_maxx, sc->sc_maxy, &point) : -1;
	/* Acknowledge malformed ready frames as well, to unblock the sensor. */
	error = gt9xx_ack(sc);
	if (error != 0 || decoded != 1)
		goto failed;
	sc->sc_retry = false;
	if (!sc->sc_dying && gt9xx_active(sc))
		gt9xx_report(sc, point.pressed, point.x, point.y);
	return;
failed:
	sc->sc_recheck = 0;
	sc->sc_retry = true;
	sc->sc_edge_us = 0;
	if (!sc->sc_dying && sc->sc_pressed)
		gt9xx_report(sc, false, sc->sc_x, sc->sc_y);
}

static void
gt9xx_poll(void *arg)
{
	struct gt9xx_softc *sc = arg;
	bool irq;
	int ticks, error;

	/* A non-MPSAFE thread serializes wscons operations with the kernel lock. */
	KASSERT(KERNEL_LOCKED_P());
	mutex_enter(&sc->sc_lock);
	while (!sc->sc_dying) {
		if (!sc->sc_pending) {
			error = 0;
			ticks = gt9xx_wait_ticks(sc);
			if (ticks == 0)
				cv_wait(&sc->sc_cv, &sc->sc_lock);
			else
				error = cv_timedwait(&sc->sc_cv, &sc->sc_lock,
				    ticks);
			if (!sc->sc_pending && error != EWOULDBLOCK)
				continue;
			if (sc->sc_dying)
				break;
		}
		/*
		 * Clear before the read: an edge that comes while we read or
		 * acknowledge makes one more pass.
		 */
		irq = sc->sc_irq;
		if (irq)
			sc->sc_edge_us = sc->sc_intr_us;
		sc->sc_pending = sc->sc_irq = false;
		sc->sc_busy = true;
		mutex_exit(&sc->sc_lock);
		gt9xx_service(sc, irq);
		mutex_enter(&sc->sc_lock);
		sc->sc_busy = false;
		cv_broadcast(&sc->sc_idle);
	}
	mutex_exit(&sc->sc_lock);
	kthread_exit(0);
}

/*
 * Open the INT line and read once: a report may already wait.  The line
 * has to prove itself again, so that a reopen recovers from a dead one.
 */
static void
gt9xx_start(struct gt9xx_softc *sc)
{

	sc->sc_proven = false;
	sc->sc_polled = 0;
	sc->sc_retry = false;
	sc->sc_recheck = 0;
	sc->sc_edge_us = 0;
#ifdef FDT
	if (sc->sc_ih != NULL)
		fdtbus_intr_unmask(sc->sc_phandle, sc->sc_ih);
	else if (sc->sc_trigger >= 0) {
		sc->sc_ih = gt9xx_fdt_intr_establish(sc->sc_phandle,
		    sc->sc_trigger, gt9xx_intr, sc, device_xname(sc->sc_dev));
		if (sc->sc_ih == NULL)
			aprint_error_dev(sc->sc_dev,
			    "cannot establish the INT interrupt, polling\n");
	}
#endif
	gt9xx_wake(sc, false);
}

/* Nobody listens: the chip may pulse INT as it likes. */
static void
gt9xx_stop(struct gt9xx_softc *sc)
{

#ifdef FDT
	if (sc->sc_ih != NULL)
		fdtbus_intr_mask(sc->sc_phandle, sc->sc_ih);
#endif
	gt9xx_wake(sc, false);
}

static bool
gt9xx_suspend(device_t self, const pmf_qual_t *qual)
{
	struct gt9xx_softc *sc = device_private(self);

	/* This release comes from us, not from an edge. */
	sc->sc_edge_us = 0;
	if (sc->sc_pressed)
		gt9xx_report(sc, false, sc->sc_x, sc->sc_y);
	sc->sc_suspended = true;
	gt9xx_stop(sc);
	/* The bus suspends after us: let a transfer finish. */
	mutex_enter(&sc->sc_lock);
	while (sc->sc_busy)
		cv_wait(&sc->sc_idle, &sc->sc_lock);
	mutex_exit(&sc->sc_lock);
	return true;
}

static bool
gt9xx_resume(device_t self, const pmf_qual_t *qual)
{
	struct gt9xx_softc *sc = device_private(self);

	sc->sc_suspended = false;
	if (sc->sc_enabled)
		gt9xx_start(sc);
	return true;
}

static int
gt9xx_sysctl_tracing(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct gt9xx_softc *sc = node.sysctl_data;
	bool on = sc->sc_tracing;
	int error;

	node.sysctl_data = &on;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error != 0 || newp == NULL)
		return error;
	gt9xx_trace_set(sc, on);
	return 0;
}

static int
gt9xx_sysctl_trace(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct gt9xx_softc *sc = node.sysctl_data;
	char *text;
	int error;

	/* The copyout may sleep: print a snapshot. */
	text = kmem_alloc(GT9XX_TRACE_TEXT, KM_SLEEP);
	node.sysctl_size = gt9xx_trace_format(sc->sc_trace, text,
	    GT9XX_TRACE_TEXT) + 1;
	node.sysctl_data = text;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	kmem_free(text, GT9XX_TRACE_TEXT);
	return error;
}

static void
gt9xx_sysctl_attach(struct gt9xx_softc *sc)
{
	const struct sysctlnode *node;
	int error;

	error = sysctl_createv(&sc->sc_log, 0, NULL, &node,
	    0, CTLTYPE_NODE, device_xname(sc->sc_dev),
	    SYSCTL_DESCR("Goodix touchscreen"), NULL, 0, NULL, 0,
	    CTL_HW, CTL_CREATE, CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&sc->sc_log, 0, &node, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_BOOL, "trace_enable",
		    SYSCTL_DESCR("record report timestamps"),
		    gt9xx_sysctl_tracing, 0, (void *)sc, 0,
		    CTL_CREATE, CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&sc->sc_log, 0, &node, NULL,
		    CTLFLAG_PRIVATE, CTLTYPE_STRING, "trace",
		    SYSCTL_DESCR("last reports with their timestamps"),
		    gt9xx_sysctl_trace, 0, (void *)sc, GT9XX_TRACE_TEXT,
		    CTL_CREATE, CTL_EOL);
	if (error != 0)
		aprint_error_dev(sc->sc_dev,
		    "cannot create sysctl nodes: %d\n", error);
}

static int
gt9xx_match(device_t parent, cfdata_t cf, void *aux)
{
	struct i2c_attach_args *ia = aux;
	int result;

	if (devhandle_type(ia->ia_devhandle) == DEVHANDLE_TYPE_ACPI &&
	    (ia->ia_addr == 0x14 || ia->ia_addr == 0x5d) &&
	    iic_use_direct_match(ia, cf, gt9110_acpi, &result))
		return (result);
#ifdef FDT
	result = gt9xx_fdt_match(ia, cf);
	if (result != 0)
		return (result);
#endif
	return (0);
}

static void
gt9xx_attach(device_t parent, device_t self, void *aux)
{
	struct gt9xx_softc *sc = device_private(self);
	struct i2c_attach_args *ia = aux;
	struct wsmousedev_attach_args mouse;
	uint8_t id[10], cfg[7];
	int error;

	sc->sc_dev = self;
	sc->sc_tag = ia->ia_tag;
	sc->sc_addr = ia->ia_addr;
	sc->sc_trigger = -1;
	mutex_init(&sc->sc_lock, MUTEX_DEFAULT, IPL_VM);
	cv_init(&sc->sc_cv, "gt9poll");
	cv_init(&sc->sc_idle, "gt9idle");
	aprint_naive("\n");
	aprint_normal(": Goodix touchscreen\n");
#ifdef FDT
	if (devhandle_type(ia->ia_devhandle) == DEVHANDLE_TYPE_OF) {
		error = gt9xx_fdt_prepare(ia);
		if (error != 0 || gt9xx_read(sc, 0x8140, id, sizeof(id)) != 0 ||
		    memcmp(id, "9271", 4) != 0) {
			aprint_error_dev(self, "sensor reset or identification failed\n");
			return;
		}
		sc->sc_maxx = id[6] | id[7] << 8;
		sc->sc_maxy = id[8] | id[9] << 8;
		sc->sc_contacts = 5;
		sc->sc_phandle = devhandle_to_of(ia->ia_devhandle);
		/* Module_Switch1 holds the polarity of the INT line. */
		if (gt9xx_fdt_has_intr(sc->sc_phandle)) {
			if (gt9xx_read(sc, 0x804d, cfg, 1) == 0)
				sc->sc_trigger = cfg[0] & 3;
			else
				aprint_error_dev(self,
				    "cannot read the INT polarity, polling\n");
		}
	} else
#endif
	if (devhandle_type(ia->ia_devhandle) == DEVHANDLE_TYPE_ACPI) {
		if (gt9xx_read(sc, 0x8140, id, sizeof(id)) != 0 ||
		    memcmp(id, "9110", 4) != 0 ||
		    gt9xx_read(sc, 0x8047, cfg, sizeof(cfg)) != 0) {
			aprint_error_dev(self, "sensor identification or config failed\n");
			return;
		}
		if (gt9110_decode_config(cfg, sizeof(cfg), &sc->sc_maxx,
		    &sc->sc_maxy, &sc->sc_contacts) != 0) {
			aprint_error_dev(self, "invalid sensor config\n");
			return;
		}
	} else
		return;
	if (sc->sc_maxx == 0 || sc->sc_maxy == 0 ||
	    sc->sc_maxx > 8192 || sc->sc_maxy > 8192) {
		aprint_error_dev(self, "invalid configured sensor dimensions\n");
		return;
	}
	aprint_normal_dev(self, "GT%.4s firmware %04x, %ux%u, single pointer, "
	    "%s\n", (char *)id, id[4] | id[5] << 8, sc->sc_maxx, sc->sc_maxy,
	    sc->sc_trigger >= 0 ? "INT line with polling fallback" :
	    "20 ms polling interval");
	error = kthread_create(PRI_NONE, KTHREAD_MUSTJOIN, NULL,
	    gt9xx_poll, sc, &sc->sc_thread, "%s", device_xname(self));
	if (error != 0) {
		aprint_error_dev(self, "cannot create sensor poller\n");
		return;
	}
	if (!pmf_device_register(self, gt9xx_suspend, gt9xx_resume))
		aprint_error_dev(self, "couldn't establish power handler\n");
	/* An already-open mux can call enable from inside config_found. */
	sc->sc_ready = true;
	mouse.accessops = &gt9xx_accessops;
	mouse.accesscookie = sc;
	sc->sc_mouse = config_found(self, &mouse, wsmousedevprint, CFARGS_NONE);
	if (sc->sc_mouse == NULL) {
		sc->sc_ready = false;
		gt9xx_wake(sc, true);
		(void)kthread_join(sc->sc_thread);
		sc->sc_thread = NULL;
		return;
	}
	gt9xx_sysctl_attach(sc);
	gt9xx_wake(sc, false);
}

static int
gt9xx_enable(void *arg)
{
	struct gt9xx_softc *sc = arg;

	KASSERT(KERNEL_LOCKED_P());
	if (!sc->sc_ready || sc->sc_dying)
		return ENXIO;
	if (sc->sc_enabled)
		return EBUSY;
	sc->sc_enabled = true;
	sc->sc_pressed = false;
	if (!sc->sc_suspended)
		gt9xx_start(sc);
	return 0;
}

static void
gt9xx_disable(void *arg)
{
	struct gt9xx_softc *sc = arg;

	KASSERT(KERNEL_LOCKED_P());
	sc->sc_enabled = false;
	sc->sc_pressed = false;
	gt9xx_stop(sc);
}

static int
gt9xx_ioctl(void *arg, u_long cmd, void *data, int flag, struct lwp *l)
{
	struct gt9xx_softc *sc = arg;
	struct wsmouse_calibcoords *cal;

	switch (cmd) {
	case WSMOUSEIO_GTYPE:
		*(u_int *)data = WSMOUSE_TYPE_TPANEL;
		return 0;
	case WSMOUSEIO_GCALIBCOORDS:
		cal = data;
		memset(cal, 0, sizeof(*cal));
		cal->maxx = sc->sc_maxx;
		cal->maxy = sc->sc_maxy;
		cal->samplelen = WSMOUSE_CALIBCOORDS_RESET;
		return 0;
	case WSMOUSEIO_SCALIBCOORDS:
		cal = data;
		return cal->samplelen == WSMOUSE_CALIBCOORDS_RESET ? 0 : EINVAL;
	default:
		return EPASSTHROUGH;
	}
}

static int
gt9xx_detach(device_t self, int flags)
{
	struct gt9xx_softc *sc = device_private(self);
	int error;

	KASSERT(KERNEL_LOCKED_P());
	error = config_detach_children(self, flags);
	if (error != 0)
		return error;
	sc->sc_ready = false;
	/* Waits for a reader of the trace, then no new one comes. */
	sysctl_teardown(&sc->sc_log);
	gt9xx_wake(sc, true);
	if (sc->sc_thread != NULL) {
		error = kthread_join(sc->sc_thread);
		if (error != 0)
			return error;
		sc->sc_thread = NULL;
	}
	pmf_device_deregister(self);
#ifdef FDT
	if (sc->sc_ih != NULL) {
		fdtbus_intr_disestablish(sc->sc_phandle, sc->sc_ih);
		/* Wait for a handler that runs on another CPU. */
		xc_barrier(0);
	}
#endif
	if (sc->sc_trace != NULL)
		kmem_free(sc->sc_trace, sizeof(*sc->sc_trace));
	cv_destroy(&sc->sc_idle);
	cv_destroy(&sc->sc_cv);
	mutex_destroy(&sc->sc_lock);
	return 0;
}

static void
gt9xx_childdet(device_t self, device_t child)
{
	struct gt9xx_softc *sc = device_private(self);

	KASSERT(KERNEL_LOCKED_P());
	KASSERT(child == sc->sc_mouse);
	sc->sc_mouse = NULL;
	sc->sc_enabled = false;
	sc->sc_pressed = false;
	gt9xx_stop(sc);
}

MODULE(MODULE_CLASS_DRIVER, gt9xx, "iic");
#ifdef _MODULE
#include "ioconf.c"
#endif
static int
gt9xx_modcmd(modcmd_t cmd, void *arg)
{
	switch (cmd) {
	case MODULE_CMD_INIT:
#ifdef _MODULE
		return config_init_component(cfdriver_ioconf_gt9xx,
		    cfattach_ioconf_gt9xx, cfdata_ioconf_gt9xx);
#else
		return 0;
#endif
	case MODULE_CMD_FINI:
#ifdef _MODULE
		return config_fini_component(cfdriver_ioconf_gt9xx,
		    cfattach_ioconf_gt9xx, cfdata_ioconf_gt9xx);
#else
		return 0;
#endif
	default:
		return ENOTTY;
	}
}
