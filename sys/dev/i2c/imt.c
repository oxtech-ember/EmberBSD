/* SPDX-License-Identifier: ISC */
/*
 * Windows Precision Touchpad I2C transport.
 * The HID report selection follows OpenBSD imt(4), by Joshua Stein.
 */
#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/callout.h>
#include <sys/device.h>
#include <sys/errno.h>
#include <sys/kmem.h>
#include <sys/sysctl.h>
#include <sys/syslog.h>
#include <sys/time.h>
#include <dev/i2c/i2cvar.h>
#include <dev/i2c/ihidev.h>
#include <dev/hid/hidmtvar.h>
#include <dev/wscons/wsconsio.h>
#include <dev/wscons/wsmousevar.h>

__CTASSERT(WSCONS_MOTION_SUBUNITS == HIDMT_MOTION_SUBUNITS);

/* Upper bound for hw.imt0.rawlog. */
#define IMT_RAWLOG_MAX		2000
/* Bytes of one raw report printed per log line. */
#define IMT_RAWLOG_BYTES	128
/*
 * Default scroll_scale: precision-scroll units for a swipe over the whole pad
 * height. wsmouse_precision_scroll() multiplies by 4096 / 12 (default scroll
 * distance), libopeninput turns one wheel click (v120 = 120) into 1920 of
 * those, i.e. 5.625 input units; 20 clicks per pad height is 112 units.
 */
#define IMT_SCROLL_SCALE	112
#define IMT_SCROLL_SCALE_MAX	100000
/*
 * Period of the stall timer, milliseconds.  It runs only while hybrid
 * assembly or gestures are on and something would hang if the reports
 * stopped (an unfinished hybrid frame, a touching contact, a swipe, a
 * consumer that still has to be sent CANCEL).
 */
#define IMT_TMO_MS		50

struct imt_softc {
	struct ihidev sc_hdev;
	device_t sc_mouse;
	struct hidmt_config sc_config;
	struct hidmt_pointer sc_pointer;
	struct hidmt_assembler sc_asm;
	struct hidmt_gstate sc_gstate;
	struct callout sc_tmo;
	uint64_t sc_last_usec;	/* time of the last report */
	/*
	 * What the wscons consumer has been told (wsmouse_gesture() can fail
	 * when the event queue is full): sc_g_need_cancel - it may still be
	 * in a swipe and CANCEL has to be sent as soon as possible;
	 * sc_g_begin_lost - BEGIN of the running swipe did not get through, so
	 * nothing else of it is sent; sc_g_dx/dy - UPDATE not delivered yet.
	 */
	bool sc_g_need_cancel, sc_g_begin_lost, sc_g_pinch;
	int sc_g_dx, sc_g_dy;
	unsigned sc_g_lost;	/* wsmouse_gesture() failures */
	struct sysctllog *sc_sysctllog;
	uint8_t *sc_mode;
	bool sc_ready, sc_enabled, sc_suspended;
	bool sc_fine;		/* motion in contact units, set per open */
	int sc_tapping;
	int sc_tapping_right;
	int sc_tapping_drag;	/* one-finger tap, then touch: left drag */
	int sc_three_drag;	/* three contacts move: left drag */
	int sc_hybrid;		/* assemble hybrid frames from several reports */
	int sc_scroll;		/* two-finger scrolling */
	int sc_scroll_natural;
	int sc_scroll_scale;
	int sc_gestures;	/* 3/4-finger swipe gestures to wscons */
	int sc_rawlog;		/* raw reports still to be logged */
	unsigned sc_drops;	/* frames rejected by hidmt_decode() */
};

static int imt_match(device_t, cfdata_t, void *);
static void imt_attach(device_t, device_t, void *);
static int imt_detach(device_t, int);
static void imt_childdet(device_t, device_t);
static int imt_enable(void *);
static int imt_set_mode(struct imt_softc *, bool);
static bool imt_suspend(device_t, const pmf_qual_t *);
static bool imt_resume(device_t, const pmf_qual_t *);
static void imt_disable(void *);
static int imt_ioctl(void *, u_long, void *, int, struct lwp *);
static void imt_intr(struct ihidev *, void *, u_int);
static int imt_sysctl_dump_desc(SYSCTLFN_PROTO);
static int imt_sysctl_rawlog(SYSCTLFN_PROTO);
static int imt_sysctl_scale(SYSCTLFN_PROTO);
static int imt_sysctl_drops(SYSCTLFN_PROTO);
static void imt_reset_state(struct imt_softc *, bool);
static int imt_sysctl_hybrid(SYSCTLFN_PROTO);
static int imt_sysctl_scroll(SYSCTLFN_PROTO);
static int imt_sysctl_gestures(SYSCTLFN_PROTO);
static void imt_tmo(void *);

CFATTACH_DECL2_NEW(imt, sizeof(struct imt_softc), imt_match, imt_attach,
    imt_detach, NULL, NULL, imt_childdet);

static const struct wsmouse_accessops imt_accessops = {
	imt_enable, imt_ioctl, imt_disable,
};

static int
imt_match(device_t parent, cfdata_t cf, void *aux)
{
	struct ihidev_attach_arg *iha = aux;
	struct hidmt_config config;
	void *desc;
	int len;

	ihidev_get_report_desc(iha->parent, &desc, &len);
	if (iha->reportid == IHIDEV_CLAIM_ALLREPORTID ||
	    hidmt_parse(desc, len, &config) != 0 ||
	    iha->reportid != config.input_id)
		return IMATCH_NONE;
	return IMATCH_IFACECLASS;
}

static void
imt_attach(device_t parent, device_t self, void *aux)
{
	struct imt_softc *sc = device_private(self);
	struct ihidev_attach_arg *iha = aux;
	struct wsmousedev_attach_args mouse;
	const struct sysctlnode *node;
	void *desc;
	int len;

	sc->sc_hdev.sc_idev = self;
	sc->sc_hdev.sc_parent = iha->parent;
	sc->sc_hdev.sc_report_id = iha->reportid;
	sc->sc_hdev.sc_intr = imt_intr;
	ihidev_get_report_desc(iha->parent, &desc, &len);
	if (hidmt_parse(desc, len, &sc->sc_config) != 0) {
		aprint_error(": invalid Precision Touchpad descriptor\n");
		return;
	}
	sc->sc_hdev.sc_isize = sc->sc_config.input_size;
	/* No feature report belongs to the input report ID. */
	sc->sc_hdev.sc_fsize = hid_report_size(desc, len, hid_feature,
	    iha->reportid);
	sc->sc_hdev.sc_osize = hid_report_size(desc, len, hid_output,
	    iha->reportid);
	aprint_normal(": Precision Touchpad, %u parallel contacts\n",
	    sc->sc_config.nslots);

	/*
	 * One-finger tap synthesizes left click and can confuse Plasma on
	 * Nick (double left → black screen). Keep it off by default.
	 * Two-finger tap → right is safe and on by default.
	 */
	sc->sc_tapping = 0;
	sc->sc_tapping_right = 1;
	sc->sc_tapping_drag = 0;
	sc->sc_three_drag = 0;
	/* Everything below is off by default: the pre-existing behaviour. */
	sc->sc_hybrid = 0;
	sc->sc_scroll = 0;
	sc->sc_scroll_natural = 0;
	sc->sc_scroll_scale = IMT_SCROLL_SCALE;
	sc->sc_gestures = 0;
	sc->sc_rawlog = 0;
	callout_init(&sc->sc_tmo, 0);
	callout_setfunc(&sc->sc_tmo, imt_tmo, sc);
	if (sysctl_createv(&sc->sc_sysctllog, 0, NULL, &node, 0,
	    CTLTYPE_NODE, device_xname(self),
	    SYSCTL_DESCR("Precision Touchpad settings"), NULL, 0, NULL, 0,
	    CTL_HW, CTL_CREATE, CTL_EOL) == 0) {
		sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "tapping",
		    SYSCTL_DESCR("Enable one-finger tap-to-click (left button)"),
		    NULL, 0, &sc->sc_tapping, 0, CTL_CREATE, CTL_EOL);
		sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "tapping_right",
		    SYSCTL_DESCR("Enable two-finger tap (right button)"),
		    NULL, 0, &sc->sc_tapping_right, 0, CTL_CREATE, CTL_EOL);
		sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "tapping_drag",
		    SYSCTL_DESCR("With tapping: tap, then touch to drag"),
		    NULL, 0, &sc->sc_tapping_drag, 0, CTL_CREATE, CTL_EOL);
		sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "three_finger_drag",
		    SYSCTL_DESCR("Drag with three fingers (left button)"),
		    NULL, 0, &sc->sc_three_drag, 0, CTL_CREATE, CTL_EOL);
		sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "hybrid",
		    SYSCTL_DESCR("Assemble frames from several hybrid reports"),
		    imt_sysctl_hybrid, 0, (void *)sc, 0, CTL_CREATE, CTL_EOL);
		sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "scroll",
		    SYSCTL_DESCR("Two-finger scrolling"),
		    imt_sysctl_scroll, 0, (void *)sc, 0, CTL_CREATE, CTL_EOL);
		sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "gestures",
		    SYSCTL_DESCR("Two-finger pinch and three/four-finger swipes"),
		    imt_sysctl_gestures, 0, (void *)sc, 0, CTL_CREATE, CTL_EOL);
		sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "scroll_natural",
		    SYSCTL_DESCR("Natural (content follows fingers) scrolling"),
		    NULL, 0, &sc->sc_scroll_natural, 0, CTL_CREATE, CTL_EOL);
		sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "scroll_scale",
		    SYSCTL_DESCR("Scroll units for a swipe over the pad height"),
		    imt_sysctl_scale, 0, (void *)sc, 0, CTL_CREATE, CTL_EOL);
		sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "dump_desc",
		    SYSCTL_DESCR("Write 1 to log the HID descriptor and config"),
		    imt_sysctl_dump_desc, 0, (void *)sc, 0, CTL_CREATE, CTL_EOL);
		sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "rawlog",
		    SYSCTL_DESCR("Log the next N raw input reports"),
		    imt_sysctl_rawlog, 0, (void *)sc, 0, CTL_CREATE, CTL_EOL);
		sysctl_createv(&sc->sc_sysctllog, 0, &node, NULL,
		    CTLFLAG_READONLY, CTLTYPE_INT, "drops",
		    SYSCTL_DESCR("Frames dropped as malformed or incomplete"),
		    imt_sysctl_drops, 0, (void *)sc, 0, CTL_CREATE, CTL_EOL);
	}

	/* Resume can run with interrupts disabled. Allocate its buffer now. */
	sc->sc_mode = kmem_zalloc(sc->sc_config.config_size, KM_SLEEP);
	sc->sc_ready = true;
	mouse.accessops = &imt_accessops;
	mouse.accesscookie = sc;
	sc->sc_mouse = config_found(self, &mouse, wsmousedevprint, CFARGS_NONE);
	if (sc->sc_mouse == NULL)
		sc->sc_ready = false;
	if (!pmf_device_register(self, imt_suspend, imt_resume))
		aprint_error_dev(self, "could not register power handler\n");
}

static int
imt_enable(void *arg)
{
	struct imt_softc *sc = arg;
	int error;

	if (!sc->sc_ready)
		return ENXIO;
	if (sc->sc_enabled || sc->sc_suspended)
		return EBUSY;
	error = ihidev_open(&sc->sc_hdev);
	if (error != 0)
		return error;
	error = imt_set_mode(sc, false);
	if (error != 0) {
		ihidev_close(&sc->sc_hdev);
		aprint_error_dev(sc->sc_hdev.sc_idev,
		    "could not enable Precision Touchpad mode\n");
		return EIO;
	}
	/* A fresh open: nothing is running and the consumer is new. */
	(void)hidmt_reset(&sc->sc_pointer, &sc->sc_asm, &sc->sc_gstate);
	sc->sc_g_need_cancel = sc->sc_g_begin_lost = false;
	sc->sc_g_dx = sc->sc_g_dy = 0;
	callout_stop(&sc->sc_tmo);
	sc->sc_fine = false;
	sc->sc_enabled = true;
	return 0;
}

static int
imt_set_mode(struct imt_softc *sc, bool poll)
{
	struct hidmt_config *cfg = &sc->sc_config;
	uint8_t *mode = sc->sc_mode;
	unsigned i;
	int error;

	memset(mode, 0, cfg->config_size);
	if (cfg->config_mode_only) {
		/* No other feature values need preserving in this report. */
		for (i = 0; i < cfg->mode.size; i++) {
			unsigned bit = cfg->mode.pos + i;
			mode[bit / 8] |= ((3U >> i) & 1U) << (bit % 8);
		}
		return ihidev_set_report_poll(sc->sc_hdev.sc_parent->sc_dev,
		    hid_feature, cfg->config_id, mode, cfg->config_size, poll);
	}
	error = ihidev_get_report_poll(sc->sc_hdev.sc_parent->sc_dev, hid_feature,
	    cfg->config_id, mode, cfg->config_size, poll);
	if (error == 0) {
		/* Input Mode 3 selects Precision Touchpad reports. */
		for (i = 0; i < cfg->mode.size; i++) {
			unsigned bit = cfg->mode.pos + i;
			mode[bit / 8] &= ~(1U << (bit % 8));
			mode[bit / 8] |= ((3U >> i) & 1U) << (bit % 8);
		}
		error = ihidev_set_report_poll(sc->sc_hdev.sc_parent->sc_dev,
		    hid_feature, cfg->config_id, mode, cfg->config_size, poll);
	}
	return error;
}

static bool
imt_suspend(device_t self, const pmf_qual_t *q)
{
	struct imt_softc *sc = device_private(self);

	/* Serialize with the non-MPSAFE ihidev worker and wscons callbacks. */
	KERNEL_LOCK(1, NULL);
	sc->sc_suspended = true;
	/* wsmouse has no suspend handler to release held buttons or swipes. */
	imt_reset_state(sc, sc->sc_enabled);
	KERNEL_UNLOCK_ONE(NULL);
	return true;
}

static bool
imt_resume(device_t self, const pmf_qual_t *q)
{
	struct imt_softc *sc = device_private(self);
	bool ok = true;

	KERNEL_LOCK(1, NULL);
	/* PMF resumes ihidev first. Its reset restores the mouse report mode. */
	sc->sc_suspended = true;
	imt_reset_state(sc, false);
	if (sc->sc_enabled && imt_set_mode(sc, true) != 0) {
		aprint_error_dev(self, "could not restore Precision Touchpad mode\n");
		ok = false;
	}
	/* Retain the open reference even on failure, for retry or close. */
	if (ok)
		sc->sc_suspended = false;
	KERNEL_UNLOCK_ONE(NULL);
	return ok;
}

static void
imt_disable(void *arg)
{
	struct imt_softc *sc = arg;

	/* Tell the consumer before the device goes away. */
	imt_reset_state(sc, sc->sc_enabled);
	if (sc->sc_enabled) {
		sc->sc_enabled = false;
		ihidev_close(&sc->sc_hdev);
	}
}

static void
imt_log_raw(struct imt_softc *sc, const uint8_t *buf, u_int len,
    const struct timespec *now)
{
	char hex[3 * IMT_RAWLOG_BYTES + 4];
	u_int i, n = len < IMT_RAWLOG_BYTES ? len : IMT_RAWLOG_BYTES;

	for (i = 0; i < n; i++)
		snprintf(hex + 3 * i, 4, "%02x ", buf[i]);
	if (n > 0)
		hex[3 * n - 1] = '\0';
	else
		hex[0] = '\0';
	log(LOG_INFO, "%s: raw t=%lld len=%u: %s%s\n",
	    device_xname(sc->sc_hdev.sc_idev),
	    (long long)now->tv_sec * 1000 + now->tv_nsec / 1000000, len, hex,
	    len > n ? " ..." : "");
}

static int
imt_gesture_send(struct imt_softc *sc, int fingers, int phase, int dx, int dy)
{
	if (sc->sc_g_pinch)
		return wsmouse_pinch(sc->sc_mouse, phase, dx);
	return wsmouse_gesture(sc->sc_mouse, fingers, phase, dx, dy);
}

/*
 * Deliver the gesture phases of one step to the consumer.  Call at spltty.
 * wsmouse_gesture() fails when the event queue is full; the consumer must
 * not be left in a swipe, so a lost END/CANCEL becomes a pending CANCEL
 * that is retried on the next report or timer tick, a lost BEGIN silences
 * the rest of that swipe, and lost UPDATE deltas are carried to the next
 * UPDATE.  The order is END/CANCEL, BEGIN, UPDATE as in hidmt_motion.
 */
static void
imt_gesture_emit(struct imt_softc *sc, unsigned mask, unsigned fingers,
    int dx, int dy, int scale)
{
	if (sc->sc_mouse == NULL)
		return;
	if (sc->sc_g_need_cancel) {
		/* An earlier END/CANCEL was lost; the consumer may be in a swipe. */
		if (imt_gesture_send(sc, 0, WSMOUSE_GESTURE_CANCEL, 0,
		    0) == 0)
			sc->sc_g_need_cancel = false;
		else
			sc->sc_g_lost++;
	}
	/* Deliver a pending final scale before a normal pinch END. */
	if ((mask & HIDMT_GESTURE_END) != 0 && sc->sc_g_pinch &&
	    sc->sc_g_dx != 0 && !sc->sc_g_begin_lost &&
	    !sc->sc_g_need_cancel) {
		if (imt_gesture_send(sc, 0, WSMOUSE_GESTURE_UPDATE,
		    sc->sc_g_dx, 0) != 0) {
			/* Do not claim a complete gesture after losing its final scale. */
			mask |= HIDMT_GESTURE_CANCEL;
			sc->sc_g_lost++;
		}
	}
	if ((mask & (HIDMT_GESTURE_END | HIDMT_GESTURE_CANCEL)) != 0) {
		if (sc->sc_g_begin_lost)
			/* The consumer never saw this swipe. */
			sc->sc_g_begin_lost = false;
		else if (!sc->sc_g_need_cancel &&
		    imt_gesture_send(sc, 0,
		    (mask & HIDMT_GESTURE_CANCEL) != 0 ?
		    WSMOUSE_GESTURE_CANCEL : WSMOUSE_GESTURE_END, 0, 0) != 0) {
			sc->sc_g_need_cancel = true;
			sc->sc_g_lost++;
		}
		sc->sc_g_dx = sc->sc_g_dy = 0;
	}
	if ((mask & HIDMT_GESTURE_BEGIN) != 0) {
		/* Keep the old event family until a pending CANCEL is delivered. */
		if (!sc->sc_g_need_cancel)
			sc->sc_g_pinch = fingers == 2;
		if (sc->sc_g_need_cancel ||
		    imt_gesture_send(sc, fingers,
		    WSMOUSE_GESTURE_BEGIN, 0, 0) != 0) {
			sc->sc_g_begin_lost = true;
			sc->sc_g_lost++;
		}
	}
	if ((mask & HIDMT_GESTURE_UPDATE) != 0) {
		if (sc->sc_g_pinch) {
			/* Scale is absolute: replace, rather than accumulate. */
			sc->sc_g_dx = scale;
			sc->sc_g_dy = 0;
		} else {
			sc->sc_g_dx += dx;
			sc->sc_g_dy += dy;
		}
	}
	/* Retry pending updates on stationary reports and watchdog ticks too. */
	if ((sc->sc_g_dx != 0 || sc->sc_g_dy != 0) &&
	    !sc->sc_g_begin_lost && !sc->sc_g_need_cancel) {
		if (imt_gesture_send(sc, 0,
		    WSMOUSE_GESTURE_UPDATE, sc->sc_g_dx,
		    sc->sc_g_dy) == 0)
			sc->sc_g_dx = sc->sc_g_dy = 0;
		else
			sc->sc_g_lost++;
	}
}

/*
 * Is something waiting for the timer?  A held button (tap and drag,
 * three-finger drag) always; otherwise only with hybrid or gestures on.
 */
static bool
imt_tmo_wanted(struct imt_softc *sc)
{
	if (sc->sc_pointer.drag_held || sc->sc_pointer.drag3)
		return true;
	if (sc->sc_hybrid == 0 && sc->sc_gestures == 0 && !sc->sc_g_need_cancel)
		return false;
	return sc->sc_g_need_cancel ||
	    hidmt_live(&sc->sc_pointer, &sc->sc_asm, &sc->sc_gstate);
}

static void
imt_tmo_arm(struct imt_softc *sc)
{
	if (imt_tmo_wanted(sc))
		callout_schedule(&sc->sc_tmo, mstohz(IMT_TMO_MS));
}

/*
 * Common reset: lifecycle events (enable, disable, suspend, resume) and
 * mode changes.  Pointer, assembler and gesture state are dropped; a swipe
 * that had begun gets CANCEL.  release: also release held buttons.
 */
static void
imt_reset_state(struct imt_softc *sc, bool release)
{
	unsigned g;
	int s;

	bool held;

	callout_stop(&sc->sc_tmo);
	held = hidmt_holds(&sc->sc_pointer);
	g = hidmt_reset(&sc->sc_pointer, &sc->sc_asm, &sc->sc_gstate);
	s = spltty();
	imt_gesture_emit(sc, g, 0, 0, 0, 0);
	if ((release || held) && sc->sc_mouse != NULL)
		wsmouse_input(sc->sc_mouse, 0, 0, 0, 0, 0, WSMOUSE_INPUT_DELTA);
	splx(s);
	imt_tmo_arm(sc);
}

/* The device has gone quiet (see hidmt_stall()): release what hangs. */
static void
imt_tmo(void *arg)
{
	struct imt_softc *sc = arg;
	struct timespec now;
	uint64_t usec;
	unsigned g;
	bool released;
	int s;

	if (!sc->sc_enabled || sc->sc_suspended || sc->sc_mouse == NULL)
		return;
	getnanouptime(&now);
	usec = (uint64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
	if (hidmt_drag_expire(&sc->sc_pointer, usec)) {
		/* No new touch after the tap: it was a click. */
		s = spltty();
		wsmouse_input(sc->sc_mouse, 0, 0, 0, 0, 0, WSMOUSE_INPUT_DELTA);
		splx(s);
	}
	/*
	 * Default behaviour (everything off): no other timer rules, except
	 * that a drag whose touch went silent (lost lift report) is released.
	 */
	if (sc->sc_hybrid == 0 && sc->sc_gestures == 0 &&
	    !sc->sc_g_need_cancel) {
		if ((sc->sc_pointer.dragging || sc->sc_pointer.drag3) &&
		    usec >= sc->sc_last_usec &&
		    usec - sc->sc_last_usec >= HIDMT_DRAG_STALL_US) {
			(void)hidmt_release(&sc->sc_pointer, &sc->sc_gstate);
			s = spltty();
			wsmouse_input(sc->sc_mouse, 0, 0, 0, 0, 0,
			    WSMOUSE_INPUT_DELTA);
			splx(s);
		}
		imt_tmo_arm(sc);
		return;
	}
	g = hidmt_stall(&sc->sc_pointer, &sc->sc_asm, &sc->sc_gstate, usec,
	    sc->sc_last_usec, &released);
	s = spltty();
	imt_gesture_emit(sc, g, 0, 0, 0, 0);
	if (released)
		wsmouse_input(sc->sc_mouse, 0, 0, 0, 0, 0, WSMOUSE_INPUT_DELTA);
	splx(s);
	imt_tmo_arm(sc);
}

static void
imt_intr(struct ihidev *hdev, void *buf, u_int len)
{
	struct imt_softc *sc = (struct imt_softc *)hdev;
	struct hidmt_frame frame;
	struct hidmt_motion motion;
	struct hidmt_scroll scroll;
	struct hidmt_gconf gconf;
	struct timespec now;
	uint64_t usec;
	unsigned g, taps;
	int s, r;
	bool held;

	if (!sc->sc_enabled || sc->sc_suspended || sc->sc_mouse == NULL)
		return;
	getnanouptime(&now);
	usec = (uint64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
	sc->sc_last_usec = usec;
	/*
	 * Expire a held tap here too: a stream of reports without contacts
	 * (a palm) keeps rescheduling the callout.
	 */
	if (hidmt_drag_expire(&sc->sc_pointer, usec)) {
		s = spltty();
		wsmouse_input(sc->sc_mouse, 0, 0, 0, 0, 0, WSMOUSE_INPUT_DELTA);
		splx(s);
	}
	taps = (sc->sc_tapping != 0 ? HIDMT_TAP_LEFT : 0) |
	    (sc->sc_tapping_right != 0 ? HIDMT_TAP_RIGHT : 0) |
	    (sc->sc_tapping != 0 && sc->sc_tapping_drag != 0 ?
		HIDMT_TAP_DRAG : 0) |
	    (sc->sc_three_drag != 0 ? HIDMT_DRAG3 : 0) |
	    (sc->sc_fine ? HIDMT_FINE_MOTION : 0);
	if (sc->sc_rawlog > 0) {
		sc->sc_rawlog--;
		imt_log_raw(sc, buf, len, &now);
	}
	if (sc->sc_hybrid != 0) {
		r = hidmt_assemble(&sc->sc_config, &sc->sc_asm, buf, len, usec,
		    &frame);
		if (sc->sc_asm.lost || (r != HIDMT_ASM_MORE &&
		    r != HIDMT_ASM_READY)) {
			/*
			 * A frame was lost: the contacts cannot be tracked
			 * across the gap.  Release them (no tap) and tell the
			 * consumer; the new report below starts afresh.
			 */
			sc->sc_asm.lost = false;
			held = hidmt_holds(&sc->sc_pointer);
			g = hidmt_release(&sc->sc_pointer, &sc->sc_gstate);
			s = spltty();
			imt_gesture_emit(sc, g, 0, 0, 0, 0);
			if (held)
				wsmouse_input(sc->sc_mouse, 0, 0, 0, 0, 0,
				    WSMOUSE_INPUT_DELTA);
			splx(s);
		}
		if (r != HIDMT_ASM_READY) {
			imt_tmo_arm(sc);
			return;
		}
	} else if (hidmt_decode(&sc->sc_config, buf, len, &frame) != 0) {
		/* Reject malformed frames without retaining a possible tap. */
		sc->sc_drops++;
		held = hidmt_holds(&sc->sc_pointer);
		g = hidmt_release(&sc->sc_pointer, &sc->sc_gstate);
		s = spltty();
		imt_gesture_emit(sc, g, 0, 0, 0, 0);
		if (held)
			wsmouse_input(sc->sc_mouse, 0, 0, 0, 0, 0,
			    WSMOUSE_INPUT_DELTA);
		splx(s);
		imt_tmo_arm(sc);
		return;
	}
	if (sc->sc_scroll != 0) {
		scroll.enable = true;
		scroll.natural = sc->sc_scroll_natural != 0;
		scroll.scale = sc->sc_scroll_scale;
		scroll.range = hidmt_height(&sc->sc_config);
		hidmt_pointer_update_scroll(&sc->sc_pointer, &frame, usec,
		    taps, &scroll, &motion);
	} else
		hidmt_pointer_update(&sc->sc_pointer, &frame, usec, taps,
		    &motion);
	/* Also when off: a switch-off cancels a swipe and drops a candidate. */
	gconf.enable = sc->sc_gestures != 0;
	gconf.drag3 = sc->sc_three_drag != 0;
	gconf.start = 0;
	hidmt_gesture_update(&sc->sc_gstate, &gconf, &frame, &motion);
	s = spltty();
	imt_gesture_emit(sc, motion.gesture, motion.gesture_fingers,
	    motion.gesture_dx, motion.gesture_dy, motion.gesture_scale);
	if (motion.scroll_x != 0 || motion.scroll_y != 0)
		wsmouse_precision_scroll(sc->sc_mouse, motion.scroll_x,
		    motion.scroll_y);
	wsmouse_input(sc->sc_mouse,
	    motion.buttons | (motion.tap ? motion.tap_button : 0),
	    motion.dx, motion.dy, 0, 0, WSMOUSE_INPUT_DELTA);
	if (motion.tap)
		wsmouse_input(sc->sc_mouse, motion.buttons, 0, 0, 0, 0,
		    WSMOUSE_INPUT_DELTA);
	if (motion.click_after) {
		/* Second tap of a double tap after a held tap. */
		wsmouse_input(sc->sc_mouse, motion.buttons | 1u, 0, 0, 0, 0,
		    WSMOUSE_INPUT_DELTA);
		wsmouse_input(sc->sc_mouse, motion.buttons, 0, 0, 0, 0,
		    WSMOUSE_INPUT_DELTA);
	}
	splx(s);
	imt_tmo_arm(sc);
}

static void
imt_log_loc(const char *name, const struct hid_location *l, const char *dev)
{
	log(LOG_INFO, "%s: cfg %s pos=%u size=%u count=%u\n", dev, name,
	    l->pos, l->size, l->count);
}

static int
imt_sysctl_dump_desc(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct imt_softc *sc = node.sysctl_data;
	const struct hidmt_config *cfg = &sc->sc_config;
	const char *dev = device_xname(sc->sc_hdev.sc_idev);
	char lbl[16];
	char hex[3 * 16 + 1];
	const uint8_t *desc;
	void *d;
	int v = 0, len, error;
	unsigned off, i, n;

	node.sysctl_data = &v;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error || newp == NULL)
		return error;
	if (v != 1)
		return EINVAL;
	ihidev_get_report_desc(sc->sc_hdev.sc_parent, &d, &len);
	desc = d;
	log(LOG_INFO, "%s: desc length %d bytes\n", dev, len);
	for (off = 0; off < (unsigned)len; off += 16) {
		n = (unsigned)len - off < 16 ? (unsigned)len - off : 16;
		for (i = 0; i < n; i++)
			snprintf(hex + 3 * i, 4, "%02x ", desc[off + i]);
		hex[3 * n - 1] = '\0';
		log(LOG_INFO, "%s: desc %04x: %s\n", dev, off, hex);
	}
	log(LOG_INFO, "%s: cfg input_id=%d input_size=%u nslots=%u "
	    "config_id=%d config_size=%u config_mode_only=%d\n", dev,
	    cfg->input_id, cfg->input_size, cfg->nslots, cfg->config_id,
	    cfg->config_size, cfg->config_mode_only);
	log(LOG_INFO, "%s: cfg minx=%d maxx=%d miny=%d maxy=%d\n", dev,
	    cfg->minx, cfg->maxx, cfg->miny, cfg->maxy);
	log(LOG_INFO, "%s: cfg scale x=%d/%d y=%d/%d\n", dev,
	    cfg->xnum, cfg->xden, cfg->ynum, cfg->yden);
	imt_log_loc("count", &cfg->count, dev);
	imt_log_loc("button", &cfg->button, dev);
	imt_log_loc("mode", &cfg->mode, dev);
	imt_log_loc("scantime", &cfg->scantime, dev);
	for (i = 0; i < cfg->nslots; i++) {
		const struct hidmt_slot *sl = &cfg->slots[i];

		snprintf(lbl, sizeof(lbl), "slot%u.x", i);
		imt_log_loc(lbl, &sl->x, dev);
		snprintf(lbl, sizeof(lbl), "slot%u.y", i);
		imt_log_loc(lbl, &sl->y, dev);
		snprintf(lbl, sizeof(lbl), "slot%u.tip", i);
		imt_log_loc(lbl, &sl->tip, dev);
		snprintf(lbl, sizeof(lbl), "slot%u.conf", i);
		imt_log_loc(lbl, &sl->confidence, dev);
		snprintf(lbl, sizeof(lbl), "slot%u.id", i);
		imt_log_loc(lbl, &sl->id, dev);
	}
	return 0;
}

static int
imt_sysctl_rawlog(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct imt_softc *sc = node.sysctl_data;
	int v = sc->sc_rawlog, error;

	node.sysctl_data = &v;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error || newp == NULL)
		return error;
	if (v < 0 || v > IMT_RAWLOG_MAX)
		return EINVAL;
	sc->sc_rawlog = v;
	return 0;
}

static int
imt_sysctl_scale(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct imt_softc *sc = node.sysctl_data;
	int v = sc->sc_scroll_scale, error;

	node.sysctl_data = &v;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error || newp == NULL)
		return error;
	if (v < 1 || v > IMT_SCROLL_SCALE_MAX)
		return EINVAL;
	sc->sc_scroll_scale = v;
	return 0;
}

static int
imt_sysctl_drops(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct imt_softc *sc = node.sysctl_data;
	int v = (int)(sc->sc_drops + sc->sc_asm.drops);

	node.sysctl_data = &v;
	return sysctl_lookup(SYSCTLFN_CALL(&node));
}

/*
 * Switching hybrid, scroll or gestures drops the running state: an active
 * swipe is cancelled, a candidate and an unfinished frame are forgotten, so
 * the next switch-on starts clean.
 */
static int
imt_sysctl_flag(SYSCTLFN_ARGS, struct imt_softc *sc, int *field)
{
	struct sysctlnode node = *rnode;
	int v = *field, error;

	node.sysctl_data = &v;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error || newp == NULL)
		return error;
	v = v != 0;
	if (v == (*field != 0))
		return 0;
	/* Serialize with the non-MPSAFE ihidev worker. */
	KERNEL_LOCK(1, NULL);
	*field = v;
	imt_reset_state(sc, false);
	KERNEL_UNLOCK_ONE(NULL);
	return 0;
}

static int
imt_sysctl_hybrid(SYSCTLFN_ARGS)
{
	struct imt_softc *sc = rnode->sysctl_data;

	return imt_sysctl_flag(SYSCTLFN_CALL(rnode), sc, &sc->sc_hybrid);
}

static int
imt_sysctl_scroll(SYSCTLFN_ARGS)
{
	struct imt_softc *sc = rnode->sysctl_data;

	return imt_sysctl_flag(SYSCTLFN_CALL(rnode), sc, &sc->sc_scroll);
}

static int
imt_sysctl_gestures(SYSCTLFN_ARGS)
{
	struct imt_softc *sc = rnode->sysctl_data;

	return imt_sysctl_flag(SYSCTLFN_CALL(rnode), sc, &sc->sc_gestures);
}

static int
imt_ioctl(void *arg, u_long cmd, void *data, int flag, struct lwp *l)
{
	struct imt_softc *sc = arg;
	struct wsmouse_gesture_info *gi;
	int units;

	switch (cmd) {
	case WSMOUSEIO_SMOTIONSUBUNITS:
		units = *(int *)data;
		if (units != 1 && units != WSCONS_MOTION_SUBUNITS)
			return EINVAL;
		sc->sc_fine = units != 1;
		return 0;
	case WSMOUSEIO_GPINCH:
	case WSMOUSEIO_GGESTURE:
		/* This device can report swipes; hw.imt0.gestures turns them on. */
		gi = data;
		gi->wgi_supported = 1;
		gi->wgi_enabled = sc->sc_gestures != 0;
		return 0;
	case WSMOUSEIO_GTYPE:
		/* NetBSD wscons consumes pointer events from the contact policy. */
		*(u_int *)data = WSMOUSE_TYPE_USB;
		return 0;
	default:
		return EPASSTHROUGH;
	}
}

static int
imt_detach(device_t self, int flags)
{
	struct imt_softc *sc = device_private(self);
	int error;

	error = config_detach_children(self, flags);
	if (error != 0)
		return error;
	sysctl_teardown(&sc->sc_sysctllog);
	pmf_device_deregister(self);
	callout_halt(&sc->sc_tmo, NULL);
	callout_destroy(&sc->sc_tmo);
	if (sc->sc_mode != NULL)
		kmem_free(sc->sc_mode, sc->sc_config.config_size);
	return 0;
}

static void
imt_childdet(device_t self, device_t child)
{
	struct imt_softc *sc = device_private(self);

	KASSERT(child == sc->sc_mouse);
	sc->sc_mouse = NULL;
}
