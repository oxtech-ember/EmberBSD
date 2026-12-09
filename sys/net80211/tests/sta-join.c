/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Origin: EmberBSD (AI-assisted).  sta-join.py inserts the production AUTH
 * branch of ieee80211_newstate().  ieee80211_sta_join() enters AUTH with
 * arg -1 after it selects ic_bss; every source state must then send AUTH
 * sequence 1 to the selected BSS.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum ieee80211_state {
	IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_AUTH,
	IEEE80211_S_ASSOC, IEEE80211_S_RUN
};
#define IEEE80211_FC0_SUBTYPE_AUTH	0xb0
#define IEEE80211_FC0_SUBTYPE_DEAUTH	0xc0
#define IEEE80211_M_STA			1
#define IEEE80211_ROAMING_AUTO		1
#define IEEE80211_ROAMING_MANUAL	2
#define IEEE80211_FEXT_STA_LEFT		0x1

struct ieee80211_node { int id; };
struct ieee80211com {
	int ic_opmode, ic_roaming;
	enum ieee80211_state ic_state;
	uint32_t ic_flags_ext;
	struct ieee80211_node *ic_bss;
};

static bool sae_active;
static int sends, send_type, send_arg, leaves;
static struct ieee80211_node *send_node;

static bool
ieee80211_sae_active(struct ieee80211com *ic)
{
	(void)ic;
	return sae_active;
}

static int
send_mgmt(struct ieee80211com *ic, struct ieee80211_node *ni, int type,
    int arg)
{
	(void)ic;
	sends++;
	send_node = ni;
	send_type = type;
	send_arg = arg;
	return 0;
}
#define IEEE80211_SEND_MGMT(ic, ni, type, arg) send_mgmt(ic, ni, type, arg)

static void
ieee80211_sta_leave(struct ieee80211com *ic, struct ieee80211_node *ni)
{
	(void)ic;
	(void)ni;
	leaves++;
}

static int
ieee80211_assoc_epoch_assign(struct ieee80211com *ic,
    struct ieee80211_node *ni)
{
	(void)ic;
	(void)ni;
	return 0;
}

/* ieee80211_newstate() has already stored nstate in ic_state. */
static int
auth_state(struct ieee80211com *ic, enum ieee80211_state ostate, int arg)
{
	struct ieee80211_node *ni = ic->ic_bss;
	int error;

	ic->ic_state = IEEE80211_S_AUTH;
	switch (IEEE80211_S_AUTH) {
/* PRODUCTION AUTH */
	default:
		break;
	}
	(void)error;
	return 0;
}

static void
reset(void)
{
	sends = send_type = send_arg = leaves = 0;
	send_node = NULL;
}

int
main(void)
{
	static const enum ieee80211_state from[] = {
		IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_AUTH,
		IEEE80211_S_ASSOC, IEEE80211_S_RUN
	};
	struct ieee80211_node bss = { 1 };
	struct ieee80211com ic = {
		.ic_opmode = IEEE80211_M_STA,
		.ic_roaming = IEEE80211_ROAMING_MANUAL, .ic_bss = &bss
	};
	size_t i;

	/* A join authenticates with the selected BSS from every state. */
	for (i = 0; i < sizeof(from) / sizeof(from[0]); i++) {
		reset();
		assert(auth_state(&ic, from[i], -1) == 0);
		assert(sends == 1 && send_node == &bss &&
		    send_type == IEEE80211_FC0_SUBTYPE_AUTH && send_arg == 1);
		assert(ic.ic_state == IEEE80211_S_AUTH && leaves == 0);
	}

	/* The native SAE owner sends its own first frame. */
	sae_active = true;
	reset();
	assert(auth_state(&ic, IEEE80211_S_RUN, -1) == 0 && sends == 0);
	sae_active = false;

	/* Received frames keep their existing handling. */
	reset();
	assert(auth_state(&ic, IEEE80211_S_RUN,
	    IEEE80211_FC0_SUBTYPE_AUTH) == 0);
	assert(sends == 1 && send_arg == 2 && ic.ic_state == IEEE80211_S_RUN);
	reset();
	assert(auth_state(&ic, IEEE80211_S_ASSOC,
	    IEEE80211_FC0_SUBTYPE_DEAUTH) == 0 && sends == 0);
	reset();
	assert(auth_state(&ic, IEEE80211_S_RUN,
	    IEEE80211_FC0_SUBTYPE_DEAUTH) == 0);
	assert(sends == 0 && leaves == 1 &&
	    (ic.ic_flags_ext & IEEE80211_FEXT_STA_LEFT) != 0);

	puts("PASS: a station join sends AUTH from every state");
	return 0;
}
