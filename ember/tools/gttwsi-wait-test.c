/*
 * Origin: EmberBSD - the step wait of the Marvell/Allwinner TWSI driver on a
 * model controller.  The model keeps IFLG write-one-to-clear and counts the
 * interrupts that a step raises.
 */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "gttwsi-reg.inc"

#define I2C_F_POLL	0x80
#define TWSI_CONTROL	0
#define TWSI_STATUS	1
#define STAT_OK		0x50
#define hz		100
#define DELAY(us)	((void)0)
#define KASSERT(x)	assert(x)
#define aprint_error_dev(dev, ...)	((void)(dev), printf(__VA_ARGS__))

typedef int device_t;
struct kmutex { bool held; };
struct gttwsi_softc {
	device_t sc_dev;
	struct kmutex sc_mtx;
	int sc_cv;
	bool sc_iflg_rwc;
};

static uint32_t reg;		/* control register */
static int step_reads;		/* reads until the step completes */
static int interrupts, sleeps, writes;
static uint32_t armed_value;
static bool line_high;

static void mutex_enter(struct kmutex *m) { assert(!m->held); m->held = true; }
static void mutex_exit(struct kmutex *m) { assert(m->held); m->held = false; }
static void cv_broadcast(int *cv) { (void)cv; }

/* The controller raises its line while INTEN and IFLG are both set. */
static void
update_line(void)
{
	const bool high = (reg & (CONTROL_INTEN | CONTROL_IFLG)) ==
	    (CONTROL_INTEN | CONTROL_IFLG);

	if (high && !line_high)
		interrupts++;
	line_high = high;
}

static void
step(void)
{
	if (step_reads > 0 && --step_reads == 0) {
		reg |= CONTROL_IFLG;
		reg &= ~CONTROL_START;
		update_line();
	}
}

static uint32_t
gttwsi_read_4(struct gttwsi_softc *sc, uint32_t r)
{
	if (r == TWSI_STATUS)
		return STAT_OK;
	step();
	return reg;
}

static void
gttwsi_write_4(struct gttwsi_softc *sc, uint32_t r, uint32_t val)
{
	const uint32_t iflg = reg & CONTROL_IFLG;

	assert(r == TWSI_CONTROL);
	writes++;
	if (val & CONTROL_INTEN)
		armed_value = val;
	if (sc->sc_iflg_rwc) {
		/* A zero IFLG or START bit has no effect. */
		reg = (val & ~CONTROL_IFLG) | (reg & CONTROL_START);
		if ((val & CONTROL_IFLG) == 0)
			reg |= iflg;
	} else
		reg = val;
	update_line();
}

static int gttwsi_intr(void *);
static struct gttwsi_softc sc_global;

static int
cv_timedwait(int *cv, struct kmutex *m, int ticks)
{
	(void)cv;
	sleeps++;
	assert(sleeps < 100);
	mutex_exit(m);
	while (!line_high && step_reads > 0)
		step();
	if (!line_high) {
		mutex_enter(m);
		return EWOULDBLOCK;
	}
	assert(gttwsi_intr(&sc_global) == 1);
	mutex_enter(m);
	return 0;
}

#include "gttwsi-driver.inc"

static void
start(bool rwc, int reads)
{
	sc_global = (struct gttwsi_softc){ .sc_iflg_rwc = rwc };
	reg = 0;
	step_reads = reads;
	interrupts = sleeps = writes = 0;
	armed_value = 0;
	line_high = false;
}

int
main(void)
{
	/* A short step raises no interrupt. */
	start(true, TWSI_SPIN_POLLS / 2);
	assert(gttwsi_wait(&sc_global, CONTROL_ACK, STAT_OK, 0, 0, "short") == 0);
	assert(interrupts == 0 && sleeps == 0 && writes == 1);

	/* A long step asks for one interrupt and sleeps for it. */
	start(true, TWSI_SPIN_POLLS * 3);
	assert(gttwsi_wait(&sc_global, CONTROL_ACK, STAT_OK, 0, 0, "long") == 0);
	assert(interrupts == 1 && sleeps == 1 && writes == 3);
	assert(armed_value ==
	    (CONTROL_ACK | CONTROL_TWSIEN | CONTROL_INTEN));
	assert(reg & CONTROL_IFLG);

	/* The write that asks for the interrupt does not repeat START. */
	start(true, TWSI_SPIN_POLLS * 3);
	assert(gttwsi_wait(&sc_global, CONTROL_START, STAT_OK, 0, 0, "start") == 0);
	assert(armed_value == (CONTROL_TWSIEN | CONTROL_INTEN));

	/* A step that ends after the last poll still wakes the waiter. */
	for (int reads = TWSI_SPIN_POLLS - 1; reads <= TWSI_SPIN_POLLS + 3;
	    reads++) {
		start(true, reads);
		assert(gttwsi_wait(&sc_global, 0, STAT_OK, 0, 0, "edge") == 0);
		assert(sleeps <= 1 && interrupts <= 1);
	}

	/* A dead controller times out. */
	start(true, 0);
	assert(gttwsi_wait(&sc_global, 0, STAT_OK, 0, 0, "dead") == EWOULDBLOCK);

	/* Controllers without write-one-to-clear IFLG stay polled. */
	start(false, TWSI_SPIN_POLLS * 3);
	assert(gttwsi_wait(&sc_global, 0, STAT_OK, 0, 0, "polled") == 0);
	assert(interrupts == 0 && sleeps == 0 && writes == 1);

	puts("TWSI step wait: short, long, start, edge, timeout and polled passed");
	return 0;
}
