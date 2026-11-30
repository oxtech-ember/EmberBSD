/* SPDX-License-Identifier: BSD-2-Clause */
/* Production BSD signal monitor functions with a scripted station signal. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint32_t u32;
#define ETH_ALEN 6
#define WPA_INVALID_NOISE 9999
#define MSG_DEBUG 0
#define os_memset memset
#define os_memcpy memcpy
#define os_memcmp memcmp
#define wpa_printf(...) ((void)0)

enum wpa_event_type { EVENT_SIGNAL_CHANGE = 1 };
struct hostap_sta_driver_data {
	int signal;
	signed char avg_signal;
	unsigned long current_tx_rate;
};
struct wpa_signal_info {
	u32 frequency;
	int above_threshold;
	struct hostap_sta_driver_data data;
	int current_noise;
};
union wpa_event_data {
	struct wpa_signal_info signal_change;
};
struct bsd_driver_data {
	void *ctx;
	int sta_sig_threshold;
	int sta_sig_hysteresis;
	int sta_sig_last;
	u8 sta_sig_bssid[ETH_ALEN];
};

static unsigned checks, timers, events;
static int timer_armed, assoc = 1, block = 1, avg, last = -WPA_INVALID_NOISE;
static int ev_above, ev_signal;
static u8 cur_bssid[ETH_ALEN] = {2, 0, 0, 0, 0, 1};

#define CHECK(e) do { if (!(e)) { \
	fprintf(stderr, "FAIL:%d: %s\n", __LINE__, #e); exit(1); \
} checks++; } while (0)

typedef void (*eloop_fn)(void *, void *);
static int
eloop_register_timeout(unsigned s, unsigned us, eloop_fn fn, void *a, void *b)
{
	timers++;
	timer_armed = 1;
	return 0;
}
static int
eloop_cancel_timeout(eloop_fn fn, void *a, void *b)
{
	timer_armed = 0;
	return 0;
}
static int
bsd_sta_signal_read(struct bsd_driver_data *drv, struct wpa_signal_info *info,
		    u8 *bssid, int *blk)
{
	if (!assoc)
		return -1;
	memset(info, 0, sizeof(*info));
	info->data.signal = last;
	info->data.avg_signal = (signed char)avg;
	if (bssid)
		memcpy(bssid, cur_bssid, ETH_ALEN);
	if (blk)
		*blk = block;
	return 0;
}
static void
wpa_supplicant_event(void *ctx, enum wpa_event_type type,
		     union wpa_event_data *data)
{
	CHECK(type == EVENT_SIGNAL_CHANGE);
	events++;
	ev_above = data->signal_change.above_threshold;
	ev_signal = data->signal_change.data.signal;
}

#include "monitor.h"

static struct bsd_driver_data drv;

/* One poll with a smoothed signal; returns whether an event fired. */
static int
poll_at(int sig)
{
	unsigned before = events;

	avg = sig;
	bsd_sta_signal_monitor_timeout(&drv, NULL);
	CHECK(timer_armed);
	return events != before;
}

int
main(void)
{
	/* A kernel without the signal block refuses while associated. */
	block = 0;
	CHECK(bsd_sta_signal_monitor(&drv, -65, 4) == -1);
	CHECK(!timer_armed && drv.sta_sig_threshold == 0);
	block = 1;
	CHECK(bsd_sta_signal_monitor(&drv, -65, 4) == 0 && timer_armed);

	/* No signal yet: no event. The first reading reports its side. */
	CHECK(!poll_at(0));
	CHECK(poll_at(-60) && ev_above == 1 && ev_signal == -60);
	/* Inside the hysteresis or on the threshold: nothing. */
	CHECK(!poll_at(-63) && !poll_at(-65) && !poll_at(-57));
	CHECK(poll_at(-55) && ev_above == 1 && ev_signal == -55);
	CHECK(poll_at(-66) && ev_above == 0 && ev_signal == -66);
	CHECK(!poll_at(-69) && !poll_at(-64));
	CHECK(poll_at(-71) && ev_above == 0);
	CHECK(poll_at(-60) && ev_above == 1);

	/* Without a smoothed value the last frame's signal is used. */
	avg = 0; last = -80;
	bsd_sta_signal_monitor_timeout(&drv, NULL);
	CHECK(ev_above == 0 && ev_signal == -80);
	last = -WPA_INVALID_NOISE;

	/* A new AP starts a new series. */
	CHECK(!poll_at(-79));
	cur_bssid[5] = 2;
	CHECK(poll_at(-79) && ev_above == 0);

	/* Not associated: keep polling quietly, then start a new series. */
	assoc = 0;
	CHECK(!poll_at(-50) && drv.sta_sig_last == 0);
	assoc = 1;
	CHECK(poll_at(-79) && ev_above == 0);

	/* Hysteresis below zero counts as zero; zero threshold stops. */
	CHECK(bsd_sta_signal_monitor(&drv, -70, -3) == 0 &&
	    drv.sta_sig_hysteresis == 0 && drv.sta_sig_last == 0);
	CHECK(poll_at(-69) && poll_at(-68) && !poll_at(-68));
	CHECK(bsd_sta_signal_monitor(&drv, 0, 0) == 0 && !timer_armed);
	printf("PASS: %u BSD signal monitor checks\n", checks);
	return 0;
}
