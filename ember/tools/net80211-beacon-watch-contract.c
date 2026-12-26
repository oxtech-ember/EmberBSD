/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * The real link watch of net80211 and the real rtw88 beacon deadline, driven
 * by a one-second adapter timer at every phase.  One tick is 10 ms.
 */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifndef __unused
#define	__unused			__attribute__((__unused__))
#endif
#define	hz				100
#define	mstohz(ms)			((ms) * hz / 1000)
#define	IEEE80211_ADDR_EQ(a, b)		(memcmp((a), (b), 6) == 0)
#define	IEEE80211_DPRINTF(ic, m, ...)	((void)(ic))
#define	IEEE80211_M_STA			1
#define	IEEE80211_S_SCAN		1
#define	IEEE80211_S_RUN			4
#define	IEEE80211_F_SCAN		0x1
#define	IEEE80211_CHAN_DFS		0x00080000
#define	IEEE80211_FC0_SUBTYPE_BEACON	0x80
#define	IEEE80211_FC0_SUBTYPE_PROBE_RESP 0x50

struct callout {
	bool armed;
	unsigned due;
};
struct work {
	int unused;
};
struct workqueue {
	bool queued;
};
#define	PRI_SOFTNET			1
#define	IPL_NET				2
struct ieee80211_channel {
	uint16_t ic_freq;
	uint32_t ic_flags;
};
struct ieee80211_node {
	uint8_t ni_bssid[6];
	uint8_t ni_essid[32];
	uint8_t ni_esslen;
	struct ieee80211_channel *ni_chan;
};
struct ieee80211_frame {
	uint8_t i_fc[2], i_dur[2], i_addr1[6], i_addr2[6], i_addr3[6];
	uint8_t i_seq[2];
};
struct ieee80211com {
	int ic_opmode, ic_state, ic_flags;
	struct ieee80211_node *ic_bss;
	uint8_t ic_myaddr[6];
	uint8_t ic_bmiss_count;
	int ic_bmiss_max, ic_bmiss_probes, ic_probe_left;
	int ic_beacon_ticks, ic_data_ticks;
	bool ic_data_seen;
	uint16_t ic_bmisstimeout;
	uint8_t *ic_opt_ie;
	int ic_opt_ie_len;
	bool ic_probe_queued;
	struct callout ic_probe_callout;
	struct workqueue *ic_probe_wq;
	struct work ic_probe_work;
};
struct rtw88_net_policy {
	int dying, accepting, beacon_valid;
	uint64_t epoch, beacon_epoch;
	uint32_t beacon_tick, beacon_report_tick;
};

static unsigned ticks;
static unsigned probes_sent;
static unsigned answer_at;	/* 0: no probe response in flight */
static unsigned scanned_at;

static unsigned threads;	/* workqueues that exist */
static unsigned callouts;	/* callouts that exist */
static int create_error;
static struct workqueue the_queue;

static unsigned getticks(void) { return ticks; }
static int splnet(void) { return 0; }
static void splx(int s) { (void)s; }

static int
workqueue_create(struct workqueue **wqp, const char *name,
    void (*func)(struct work *, void *), void *arg, int prio, int ipl,
    int flags)
{
	(void)name; (void)func; (void)arg; (void)prio; (void)ipl; (void)flags;
	if (create_error != 0)
		return create_error;
	threads++;
	the_queue.queued = false;
	*wqp = &the_queue;
	return 0;
}

static void workqueue_wait(struct workqueue *wq, struct work *wk)
{
	(void)wk;
	wq->queued = false;
}

static void workqueue_destroy(struct workqueue *wq)
{
	(void)wq;
	threads--;
}

static void
callout_init(struct callout *c, int flags)
{
	(void)flags;
	c->armed = false;
	callouts++;
}

static void
callout_setfunc(struct callout *c, void (*func)(void *), void *arg)
{
	(void)c; (void)func; (void)arg;
}

static void callout_halt(struct callout *c, void *lock)
{
	(void)lock;
	c->armed = false;
}

static void callout_destroy(struct callout *c)
{
	(void)c;
	callouts--;
}

static void
callout_schedule(struct callout *c, int delay)
{
	c->armed = true;
	c->due = ticks + (unsigned)delay;
}

static void
workqueue_enqueue(struct workqueue *wq, struct work *wk, void *cpu)
{
	(void)wk; (void)cpu;
	assert(!wq->queued);
	wq->queued = true;
}

static void
ieee80211_send_probereq(struct ieee80211_node *ni, const uint8_t *sa,
    const uint8_t *da, const uint8_t *bssid, const uint8_t *ssid, size_t len,
    const void *ie, size_t ielen)
{
	(void)ni; (void)sa; (void)da; (void)bssid;
	(void)ssid; (void)len; (void)ie; (void)ielen;
	probes_sent++;
	answer_at = ticks + 3;
}

static int
ieee80211_new_state(struct ieee80211com *ic, int state, int arg)
{
	(void)arg;
	ic->ic_state = state;
	if (state == IEEE80211_S_SCAN && scanned_at == 0)
		scanned_at = ticks;
	return 0;
}

#include "watch.inc"
#include "policy.inc"

/* The state change and the detach step of net80211 that own the watch. */
static void
change_state(struct ieee80211com *ic, int ostate, int nstate)
{
#include "reset.inc"
	ic->ic_state = nstate;
}

static void
detach(struct ieee80211com *ic)
{
#include "detach.inc"
}

#define	NEVER		UINT32_MAX
#define	BEACON_US	102400u
#define	TIMEOUT		72	/* seven beacons of 100 TU, in ticks */
#define	START		1000

struct world {
	unsigned gap_from, gap_ticks;	/* beacons lost, then back */
	unsigned data_every;		/* 0: no traffic */
	bool group_data;		/* group frames only */
	bool answers;			/* the AP answers probes */
	bool answers_in_gap;		/* and they survive the gap */
	unsigned gone_at;		/* the AP stops at all */
	bool dfs;
	unsigned freq;			/* 0: 2412 MHz */
	int probes;			/* 0: an adapter without the watch */
	unsigned length;
	bool silent;		/* no beacon at all after the entry to RUN */
};

/* Returns the tick at which the station starts to scan, or 0. */
static unsigned
run(const struct world *w, unsigned phase)
{
	static const uint8_t ap[6] = { 2, 0, 0, 0, 0, 1 };
	static const uint8_t me[6] = { 2, 0, 0, 0, 0, 2 };
	static const uint8_t all[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	struct ieee80211_channel chan = {
		(uint16_t)(w->freq != 0 ? w->freq : 2412),
		w->dfs ? IEEE80211_CHAN_DFS : 0
	};
	struct ieee80211_node bss;
	struct ieee80211com ic;
	struct rtw88_net_policy policy;
	struct ieee80211_frame wh;
	uint8_t beacon[36];
	uint64_t next_us = (uint64_t)START * 10000;
	int started;

	memset(&bss, 0, sizeof(bss));
	memset(&ic, 0, sizeof(ic));
	memset(&policy, 0, sizeof(policy));
	memset(&wh, 0, sizeof(wh));
	memset(beacon, 0, sizeof(beacon));
	memcpy(bss.ni_bssid, ap, 6);
	bss.ni_chan = &chan;
	memcpy(wh.i_addr1, w->group_data ? all : me, 6);
	memcpy(wh.i_addr2, ap, 6);
	memcpy(wh.i_addr3, ap, 6);
	beacon[0] = 0x80;
	memcpy(beacon + 16, ap, 6);
	ic.ic_opmode = IEEE80211_M_STA;
	ic.ic_bss = &bss;
	memcpy(ic.ic_myaddr, me, 6);
	ic.ic_bmiss_max = 2;
	ic.ic_bmisstimeout = 700;
	policy.accepting = 1;
	policy.epoch = 1;
	probes_sent = answer_at = scanned_at = 0;
	ticks = START;
	assert(threads == 0 && callouts == 0);
	if (w->probes != 0)
		ieee80211_link_watch_enable(&ic, w->probes);
	change_state(&ic, IEEE80211_S_SCAN, IEEE80211_S_RUN);
	started = rtw88_net_beacon_start(&policy, 1, ticks);
	assert(started == 0);

	for (; ticks < START + w->length && scanned_at == 0; ticks++) {
		bool gone = ticks >= w->gone_at;
		bool gap = ticks >= w->gap_from &&
		    ticks - w->gap_from < w->gap_ticks;

		if ((uint64_t)ticks * 10000 >= next_us) {
			next_us += BEACON_US;
			if (!gone && !gap && !w->silent) {
				(void)rtw88_net_beacon_note(&policy, 1, ticks,
				    beacon, sizeof(beacon), ap);
				ic.ic_bmiss_count = 0;
				ieee80211_bss_beacon(&ic, &wh,
				    IEEE80211_FC0_SUBTYPE_BEACON);
			}
		}
		if (w->data_every != 0 && !gone &&
		    ticks % w->data_every == 0)
			ieee80211_bss_data(&ic, &wh);
		if (answer_at != 0 && ticks >= answer_at) {
			answer_at = 0;
			if (w->answers && !gone && (!gap || w->answers_in_gap)) {
				ic.ic_bmiss_count = 0;
				ieee80211_bss_beacon(&ic, &wh,
				    IEEE80211_FC0_SUBTYPE_PROBE_RESP);
			}
		}
		if (ic.ic_probe_callout.armed &&
		    ticks >= ic.ic_probe_callout.due) {
			ic.ic_probe_callout.armed = false;
			ieee80211_probe_timeout(&ic);
		}
		if (ic.ic_probe_wq != NULL && the_queue.queued) {
			the_queue.queued = false;
			ieee80211_probe_work(&ic.ic_probe_work, &ic);
		}
		if (ticks % 100 == phase && rtw88_net_beacon_poll(&policy, 1,
		    ticks, TIMEOUT))
			ieee80211_beacon_miss(&ic);
	}
	detach(&ic);
	assert(threads == 0 && callouts == 0 && ic.ic_probe_wq == NULL);
	return scanned_at;
}

static unsigned failures;

#define	CHECK(cond, what) do {						\
	if (!(cond)) {							\
		if (failures < 20)					\
			fprintf(stderr, "%s (phase %u)\n", what, phase);	\
		failures++;						\
	}								\
} while (0)

int
main(void)
{
	static const unsigned gaps[] = { 200, 500 };
	static const unsigned radar[] = { 5260, 5500, 5720 };
	static const unsigned plain[] = { 5180, 5745 };
	unsigned phase, i, j, old_dropped[2] = { 0, 0 };
	unsigned old_worst = 0, new_worst = 0, silent_worst = 0;
	unsigned entry_worst = 0;

	for (phase = 0; phase < 100; phase++) {
		struct world w;

		for (i = 0; i < 2; i++) {
			memset(&w, 0, sizeof(w));
			w.gap_from = START + 500;
			w.gap_ticks = gaps[i];
			w.gone_at = NEVER;
			w.length = 2000;
			w.data_every = 20;
			w.answers = true;

			w.probes = 0;
			if (run(&w, phase) != 0)
				old_dropped[i]++;
			w.probes = 5;
			CHECK(run(&w, phase) == 0, "a gap with data dropped the link");

			/* No traffic: the AP answers the probes. */
			w.data_every = 0;
			w.answers_in_gap = true;
			CHECK(run(&w, phase) == 0, "an answering AP was dropped");
		}

		/* A DFS channel keeps the plain deadline. */
		memset(&w, 0, sizeof(w));
		w.gap_from = START + 500;
		w.gap_ticks = 500;
		w.gone_at = NEVER;
		w.length = 2000;
		w.data_every = 20;
		w.dfs = true;
		i = run(&w, phase);
		w.probes = 5;
		CHECK(i != 0 && run(&w, phase) == i, "DFS behaviour changed");
		/* rtw88 does not flag its radar channels: 52, 100 and 144. */
		w.dfs = false;
		for (j = 0; j < 3; j++) {
			w.freq = radar[j];
			w.probes = 0;
			i = run(&w, phase);
			w.probes = 5;
			CHECK(i != 0 && run(&w, phase) == i,
			    "radar band behaviour changed");
		}
		/* 36 and 149 are not radar channels. */
		for (j = 0; j < 2; j++) {
			w.freq = plain[j];
			CHECK(run(&w, phase) == 0, "a plain 5 GHz channel dropped");
		}
		w.freq = 0;

		/* Group frames do not move the deadline. */
		w.dfs = false;
		w.group_data = true;
		CHECK(run(&w, phase) != 0, "a group frame kept the link");

		/* The AP disappears. */
		memset(&w, 0, sizeof(w));
		w.gap_from = NEVER;
		w.gone_at = START + 500;
		w.length = 3000;
		w.data_every = 20;
		w.answers = true;
		w.probes = 0;
		i = run(&w, phase);
		CHECK(i != 0, "the old station never left a dead AP");
		if (i - w.gone_at > old_worst)
			old_worst = i - w.gone_at;
		w.probes = 5;
		i = run(&w, phase);
		CHECK(i != 0, "the station never left a dead AP");
		CHECK(probes_sent == 5, "not five probes before the scan");
		if (i - w.gone_at > new_worst)
			new_worst = i - w.gone_at;

		/* Beacons stop for good while data still passes. */
		w.gone_at = NEVER;
		w.gap_from = START + 500;
		w.gap_ticks = 2500;
		i = run(&w, phase);
		CHECK(i != 0 && i - w.gap_from >= 900,
		    "no end, or an early end, without beacons");
		if (i != 0 && i - w.gap_from > silent_worst)
			silent_worst = i - w.gap_from;

		/*
		 * No beacon since the entry to RUN, and the AP answers every
		 * probe: with and without data the limit still applies.
		 */
		memset(&w, 0, sizeof(w));
		w.silent = true;
		w.gap_from = NEVER;
		w.gone_at = NEVER;
		w.length = 2500;
		w.answers = true;
		w.probes = 5;
		for (j = 0; j < 2; j++) {
			w.data_every = j != 0 ? 20 : 0;
			i = run(&w, phase);
			CHECK(i != 0 && i - START >= 900 &&
			    i - START <= 1000 + 100 + 10,
			    "no limit before the first beacon");
			if (i != 0 && i - START > entry_worst)
				entry_worst = i - START;
		}

		/* With no thread the plain deadline stays. */
		memset(&w, 0, sizeof(w));
		w.gap_from = START + 500;
		w.gap_ticks = 500;
		w.gone_at = NEVER;
		w.length = 2000;
		w.data_every = 20;
		i = run(&w, phase);
		j = probes_sent;
		create_error = ENOMEM;
		w.probes = 5;
		CHECK(i != 0 && run(&w, phase) == i && probes_sent == j,
		    "a failed thread changed the behaviour");
		create_error = 0;
	}

	phase = 0;
	CHECK(old_dropped[0] > 0 && old_dropped[1] == 100,
	    "the old behaviour does not show the fault");
	CHECK(new_worst <= TIMEOUT + 100 + 250, "a dead AP is kept too long");
	CHECK(silent_worst <= 1000 + 100 + 10, "no beacon for over 10 s");
	printf("old: %u%% of phases drop on 2 s, %u%% on 5 s; new: none\n",
	    old_dropped[0], old_dropped[1]);
	printf("dead AP, worst: old %u ms, new %u ms\n",
	    old_worst * 10, new_worst * 10);
	printf("no beacons, worst: %u ms; none since RUN: %u ms\n",
	    silent_worst * 10, entry_worst * 10);
	if (failures != 0) {
		fprintf(stderr, "%u failures\n", failures);
		return 1;
	}
	printf("beacon link watch: PASS\n");
	return 0;
}
