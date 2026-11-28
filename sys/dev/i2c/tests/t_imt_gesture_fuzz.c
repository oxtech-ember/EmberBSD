/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Origin: EmberBSD (AI-assisted).
 * Random touch sequences through the real imt adapter and the real
 * hid.c/hidmt.c.  The reports have the format of the 347d:7640 Precision
 * Touchpad descriptor (five contacts in one report, no hybrid frames).  The
 * sysctl settings are the defaults of a QBOOK15 ground station: tapping,
 * two-finger right tap, three-finger drag, scrolling and gestures on.
 *
 * A model of the libopeninput wscons bridge receives the gesture events.
 * The callout runs only when the adapter armed it.  Optionally the first
 * wsmouse_gesture() of a report fails (full event queue).
 *
 * After every sequence all fingers lift; in some sequences the lift report
 * is lost and the device goes silent.  When the armed timer has run out,
 * the test requires:
 *   - no swipe and no pinch is open at the consumer;
 *   - no button is held;
 *   - hidmt_live() is false and the timer is not armed.
 * It also requires that no UPDATE arrives outside a gesture and that no
 * BEGIN of one family arrives while a gesture of the other family is open.
 *
 * Usage: t_imt_gesture_fuzz [SEQUENCES [LOSS_PERCENT [SEED]]]
 */
#define IMT_REAL_HIDMT
#include "imt_doubles.h"
#include "ptp_descriptor.h"
#include "adapter.c"

static struct imt_softc sc;
static struct device child, mouse, parent;
static struct ihidev_softc bus;
static uint64_t t_us;
static unsigned scan_time;

static uint64_t rng;

static unsigned
rnd(unsigned n)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return (unsigned)(rng % n);
}

static void
set_time(uint64_t us)
{
	t_us = us;
	test_now.tv_sec = (time_t)(us / 1000000);
	test_now.tv_nsec = (long)(us % 1000000) * 1000;
}

/* Consumer: the swipe and pinch state of the libopeninput bridge. */
static struct {
	bool swipe, pinch;
	unsigned long begins, ends, cancels;
	unsigned long orphan_updates, begin_over_other;
} con;

static void
consume(void)
{
	unsigned i;

	for (i = 0; i < ngesture; i++) {
		bool *open = gesture_pinch[i] ? &con.pinch : &con.swipe;
		bool *other = gesture_pinch[i] ? &con.swipe : &con.pinch;

		switch (gesture_phases[i]) {
		case WSMOUSE_GESTURE_BEGIN:
			if (*other)
				con.begin_over_other++;
			/* SWIPE_BEGIN and PINCH_BEGIN close the other family. */
			*other = false;
			*open = true;
			con.begins++;
			break;
		case WSMOUSE_GESTURE_UPDATE:
			if (!*open)
				con.orphan_updates++;
			break;
		case WSMOUSE_GESTURE_END:
		case WSMOUSE_GESTURE_CANCEL:
			if (*open) {
				*open = false;
				if (gesture_phases[i] == WSMOUSE_GESTURE_END)
					con.ends++;
				else
					con.cancels++;
			}
			break;
		}
	}
	ngesture = 0;
}

static unsigned loss_percent;
static unsigned long lost_reports;

/* With loss on, the first gesture send of this call may fail. */
static void
maybe_lose(void)
{
	gesture_fail = 0;
	gesture_fail_count = 0;
	if (loss_percent != 0 && rnd(100) < loss_percent) {
		gesture_fail = 1u << WSMOUSE_GESTURE_BEGIN |
		    1u << WSMOUSE_GESTURE_UPDATE | 1u << WSMOUSE_GESTURE_END |
		    1u << WSMOUSE_GESTURE_CANCEL;
		gesture_fail_count = 1;
		lost_reports++;
	}
}

/* The callout fires, if the adapter armed it. */
static bool
tick(void)
{
	if (!sc.sc_tmo.armed)
		return false;
	sc.sc_tmo.armed = false;
	maybe_lose();
	imt_tmo(&sc);
	consume();
	return true;
}

static void
put(uint8_t *r, const struct hid_location *l, unsigned v)
{
	unsigned i, bit;

	for (i = 0; i < l->size; i++) {
		bit = l->pos + i;
		if ((v >> i) & 1)
			r[bit / 8] |= (uint8_t)(1u << (bit % 8));
	}
}

struct finger {
	bool down, lifted;	/* lifted: report tip 0 once */
	bool palm;
	unsigned id;
	int x, y;
};

static void
report(struct finger *fg, unsigned n, unsigned button)
{
	const struct hidmt_config *cfg = &sc.sc_config;
	uint8_t r[64];
	unsigned i, slot = 0;

	assert(cfg->input_size <= sizeof(r));
	memset(r, 0, sizeof(r));
	for (i = 0; i < n && slot < cfg->nslots; i++) {
		const struct hidmt_slot *s = &cfg->slots[slot];

		if (!fg[i].down && !fg[i].lifted)
			continue;
		put(r, &s->confidence, fg[i].palm ? 0 : 1);
		put(r, &s->tip, fg[i].down ? 1 : 0);
		put(r, &s->id, fg[i].id);
		put(r, &s->x, (unsigned)fg[i].x);
		put(r, &s->y, (unsigned)fg[i].y);
		fg[i].lifted = false;
		slot++;
	}
	put(r, &cfg->count, slot);
	put(r, &cfg->button, button);
	scan_time += 70;	/* 100 us units */
	if (cfg->scantime.size != 0)
		put(r, &cfg->scantime, scan_time & 0xffff);
	maybe_lose();
	imt_intr(&sc.sc_hdev, r, cfg->input_size);
	consume();
}

static void
setup(void)
{
	memset(&sc, 0, sizeof(sc));
	child.private = &sc;
	bus.sc_dev = &parent;
	parent.private = &bus;
	test_mouse = &mouse;
	test_desc = ptp_descriptor;
	test_desc_len = sizeof(ptp_descriptor);
	set_time(5000000);
	struct ihidev_attach_arg aux = {.parent = &bus, .reportid = 4};
	imt_attach(&parent, &child, &aux);
	assert(sc.sc_config.nslots == 5);
	assert(imt_enable(&sc) == 0);
	sc.sc_tapping = 1;
	sc.sc_tapping_right = 1;
	sc.sc_tapping_drag = 0;
	sc.sc_three_drag = 1;
	sc.sc_hybrid = 0;
	sc.sc_scroll = 1;
	sc.sc_gestures = 1;
}

static int
clampv(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

int
main(int argc, char **argv)
{
	unsigned long nseq = argc > 1 ? strtoul(argv[1], NULL, 10) : 20000;
	unsigned long s, frames = 0, fails = 0;
	unsigned nextid = 1;
	int maxx, maxy;

	loss_percent = argc > 2 ? (unsigned)atoi(argv[2]) : 0;
	rng = argc > 3 ? strtoull(argv[3], NULL, 10) : 88172645463325252ull;
	if (rng == 0)
		rng = 1;
	setup();
	maxx = sc.sc_config.maxx;
	maxy = sc.sc_config.maxy;

	for (s = 0; s < nseq; s++) {
		struct finger fg[5];
		/* Kinds 0-2: four-finger swipes; 3-5: any touch, clicks, gaps. */
		unsigned kind = rnd(6);
		unsigned want = kind < 3 ? 4 : 1 + rnd(5);
		unsigned steps = 5 + rnd(120), button = 0, i, k, ticks;
		int dirx = (int)rnd(3) - 1, diry = (int)rnd(3) - 1;
		/* The lift report is lost: only the silence timer releases. */
		bool lost_lift = kind == 5 && rnd(4) == 0;
		bool any;

		if (dirx == 0 && diry == 0)
			dirx = 1;
		memset(fg, 0, sizeof(fg));
		for (k = 0; k < steps + want * 3 + 10; k++) {
			/* Fingers land one by one in the first frames. */
			for (i = 0; i < want; i++)
				if (!fg[i].down && !fg[i].lifted &&
				    k < steps && k >= i * (1 + rnd(3))) {
					fg[i].down = true;
					fg[i].palm = kind >= 3 && rnd(30) == 0;
					fg[i].id = nextid++ % 8;
					fg[i].x = (int)rnd((unsigned)maxx / 2) +
					    150 * (int)i;
					fg[i].y = (int)rnd((unsigned)maxy / 2);
				}
			/* They move together, with some jitter. */
			for (i = 0; i < want; i++)
				if (fg[i].down) {
					fg[i].x = clampv(fg[i].x + dirx *
					    (int)(4 + rnd(30)) + (int)rnd(7) - 3,
					    0, maxx);
					fg[i].y = clampv(fg[i].y + diry *
					    (int)(4 + rnd(30)) + (int)rnd(7) - 3,
					    0, maxy);
				}
			/* A finger lifts or lands again in a swipe. */
			if (kind == 2 && k < steps && rnd(40) == 0) {
				i = rnd(want);
				if (fg[i].down) {
					fg[i].down = false;
					fg[i].lifted = true;
				} else if (!fg[i].lifted) {
					fg[i].down = true;
					fg[i].id = nextid++ % 8;
				}
			}
			/* The mechanical switch. */
			if (kind >= 3 && rnd(60) == 0)
				button = !button;
			if (lost_lift && k >= steps)
				break;
			/* At the end the fingers lift in random order. */
			if (k >= steps) {
				button = 0;
				for (i = 0; i < want; i++)
					if (fg[i].down && rnd(3) == 0) {
						fg[i].down = false;
						fg[i].lifted = true;
					}
			}
			set_time(t_us + 6000 + rnd(3000));
			/* A silent gap: the timer runs while it is armed. */
			if (kind == 5 && rnd(80) == 0) {
				uint64_t until = t_us + 300000;

				while (t_us < until) {
					set_time(t_us + IMT_TMO_MS * 1000);
					(void)tick();
				}
			}
			report(fg, want, button);
			frames++;
			any = false;
			for (i = 0; i < want; i++)
				any |= fg[i].down || fg[i].lifted;
			if (k >= steps && !any)
				break;
		}
		/* The fingers still down lift together. */
		any = false;
		for (i = 0; i < want; i++)
			if (fg[i].down) {
				fg[i].down = false;
				fg[i].lifted = true;
				any = true;
			}
		if (any && !lost_lift) {
			set_time(t_us + 7000);
			report(fg, want, 0);
			frames++;
		}
		/* The device is silent; the timer runs while it is armed. */
		for (ticks = 0; ticks < 100; ticks++) {
			set_time(t_us + IMT_TMO_MS * 1000);
			if (!tick())
				break;
		}
		if (con.swipe || con.pinch || last_buttons != 0 ||
		    sc.sc_tmo.armed ||
		    hidmt_live(&sc.sc_pointer, &sc.sc_asm, &sc.sc_gstate)) {
			if (fails++ < 5)
				fprintf(stderr, "FAIL sequence %lu kind %u: "
				    "swipe %d pinch %d buttons %#x armed %d "
				    "live %d\n", s, kind, con.swipe, con.pinch,
				    last_buttons, sc.sc_tmo.armed,
				    hidmt_live(&sc.sc_pointer, &sc.sc_asm,
				    &sc.sc_gstate));
			con.swipe = con.pinch = false;
		}
		set_time(t_us + 400000 + rnd(1000000));
	}
	if (con.orphan_updates != 0 || con.begin_over_other != 0)
		fails++;
	printf("imt gesture fuzz: loss %u%%, %lu sequences, %lu frames, "
	    "%lu begins, %lu ends, %lu cancels, %lu lost reports, "
	    "%lu orphan updates, %lu begins over the other family: %s\n",
	    loss_percent, nseq, frames, con.begins, con.ends, con.cancels,
	    lost_reports, con.orphan_updates, con.begin_over_other,
	    fails ? "FAIL" : "PASS");
	imt_detach(&child, 0);
	return fails ? 1 : 0;
}
