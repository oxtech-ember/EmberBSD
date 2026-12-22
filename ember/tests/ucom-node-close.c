/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * The dialin and dialout nodes of a USB serial port share one tty, and
 * specfs closes each node on its own.  Detach panicked when two closes
 * overlapped.  This model steps ucomcancel() and ucomclose() through the
 * overlapping orders.  The cv_wait() model lets the other thread finish.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef int dev_t_model;
#define dev_t dev_t_model
struct lwp;

#define UCOMHIST_FUNC() ((void)0)
#define UCOMHIST_CALLED() ((void)0)
#define DPRINTF(...) ((void)0)
#define UCOMUNIT(dev) 0
#define KASSERT(e) assert(e)
#define KASSERTMSG(e, ...) assert(e)
#define ISSET(t, f) ((t) & (f))

#define TS_ISOPEN 1
#define TS_CANCEL 2

struct tty { int t_state, t_wopen; };

struct ucom_methods {
	void (*ucom_close)(void *, int);
};

struct ucom_softc {
	bool sc_lock;
	int sc_statecv;
	enum ucom_state { UCOM_DEAD, UCOM_ATTACHED, UCOM_OPENING, UCOM_OPEN }
	    sc_state;
	unsigned sc_closing;
	bool sc_cleaning;
	struct tty *sc_tty;
	struct ucom_methods *sc_methods;
	void *sc_parent, *sc_dev;
	int sc_portno;
};

static struct tty tty;
static struct ucom_methods methods;
static struct ucom_softc softc;
static int ucom_cd;
static unsigned cleanups, waits;
static bool other_closer;
static void (*other_thread)(void);

static struct ucom_softc *
device_lookup_private(int *cd, int unit)
{
	return &softc;
}
static __attribute__((unused)) const char *
device_xname(void *dev) { return "ucom0"; }
static void mutex_enter(bool *lock) { assert(!*lock); *lock = true; }
static void mutex_exit(bool *lock) { assert(*lock); *lock = false; }
static void cv_broadcast(int *cv) { }
static __attribute__((unused)) void
cv_wait(int *cv, bool *lock)
{
	assert(*lock && other_thread != NULL);
	waits++;
	other_thread();
	other_thread = NULL;
}
static __attribute__((unused)) void ttylock(struct tty *tp) { }
static __attribute__((unused)) void ttyunlock(struct tty *tp) { }
static void ttycancel(struct tty *tp) { tp->t_state |= TS_CANCEL; }

/* ttyclose() resets the state, the cancel flag included. */
static void
ucom_cleanup(struct ucom_softc *sc, int flag)
{
	assert(!other_closer);
	assert(sc->sc_state != UCOM_OPENING);
	sc->sc_tty->t_state = 0;
	cleanups++;
}

#include "ucomcancel.inc"
#include "ucomclose.inc"

static void
reset(void)
{
	memset(&tty, 0, sizeof(tty));
	memset(&softc, 0, sizeof(softc));
	softc.sc_tty = &tty;
	softc.sc_methods = &methods;
	softc.sc_state = UCOM_OPEN;
	tty.t_state = TS_ISOPEN;
	cleanups = waits = 0;
	other_closer = false;
	other_thread = NULL;
}

static void
two_nodes(void)
{
	reset();
	ucomcancel(0, 0, 0, NULL);		/* dialin */
	ucomcancel(1, 0, 0, NULL);		/* dialout */
	ucomclose(0, 0, 0, NULL);
	/* The dialout node still drains: new opens and sleeps must wait. */
	assert(softc.sc_closing != 0);
	assert(ISSET(tty.t_state, TS_CANCEL));
	ucomclose(1, 0, 0, NULL);
	assert(softc.sc_closing == 0 && !softc.sc_cleaning);
	assert(!ISSET(tty.t_state, TS_CANCEL));
	assert(cleanups == 2 && softc.sc_state == UCOM_ATTACHED);
}

static void
opener_gives_up(void)
{
	softc.sc_state = UCOM_ATTACHED;
}

static void
close_during_first_open(void)
{
	reset();
	softc.sc_state = UCOM_OPENING;
	other_thread = opener_gives_up;
	ucomcancel(0, 0, 0, NULL);
	ucomclose(0, 0, 0, NULL);
	assert(waits == 1 && cleanups == 1);
}

static void
closer_finishes(void)
{
	other_closer = false;
	softc.sc_cleaning = false;
}

static void
close_during_close(void)
{
	reset();
	other_closer = softc.sc_cleaning = true;
	other_thread = closer_finishes;
	ucomcancel(0, 0, 0, NULL);
	ucomclose(0, 0, 0, NULL);
	assert(waits == 1 && cleanups == 1);
}

static void
woken_waiter_not_yet_run(void)
{
	reset();
	tty.t_wopen = 1;
	ucomcancel(1, 0, 0, NULL);
	ucomclose(1, 0, 0, NULL);
	assert(cleanups == 1);
}

int
main(void)
{
	two_nodes();
	close_during_first_open();
	close_during_close();
	woken_waiter_not_yet_run();
	puts("PASS: overlapping closes of the USB serial nodes");
	return 0;
}
