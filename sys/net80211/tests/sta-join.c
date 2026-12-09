/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Origin: EmberBSD (AI-assisted).  sta-join.py inserts the production AUTH
 * branch of ieee80211_newstate() and ieee80211_sta_join().  The join enters
 * AUTH with arg -1 after it selects ic_bss; every source state must then send
 * AUTH sequence 1 to the selected BSS.  A join from RUN to another SSID must
 * leave the old BSS while it is still ic_bss, so that its leave lowers the
 * link; a join to another access point of the same SSID keeps the link.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Checks always run: several of them call the production code. */
#define CHECK(e) do { \
	if (!(e)) { \
		fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #e); \
		abort(); \
	} \
} while (0)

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
#define IEEE80211_M_IBSS		2
#define IEEE80211_R_DODEL		1
#define IEEE80211_NODE_LOCK(nt)		((void)(nt))
#define IEEE80211_NODE_UNLOCK(nt)	((void)(nt))

struct ieee80211_channel { int ch; };
struct ieee80211_node {
	int id;
	uint8_t ni_essid[32];
	uint8_t ni_esslen;
	struct ieee80211_channel *ni_chan;
};
struct ieee80211_node_table {
	const char *nt_name;
	int nt_inact_init;
};
struct ieee80211com {
	int ic_opmode, ic_roaming, ic_inact_run, ic_curmode;
	enum ieee80211_state ic_state;
	uint32_t ic_flags_ext;
	struct ieee80211_node *ic_bss;
	struct ieee80211_node_table ic_sta;
	struct ieee80211_channel *ic_curchan;
};

static bool sae_active;
static int sends, send_type, send_arg, leaves, current_leaves, new_states;
static int sae_leaves;
static struct ieee80211_node *send_node, *left;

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

/*
 * ieee80211_bss_leave() reports the departure; ieee80211_notify_node_leave()
 * lowers the link only for the current BSS.  ieee80211_sta_leave() also ends
 * the native SAE configuration, which a join must not do: the supplicant
 * configured SAE for the new BSS before the join.
 */
static void
ieee80211_bss_leave(struct ieee80211com *ic, struct ieee80211_node *ni)
{
	leaves++;
	left = ni;
	if (ni == ic->ic_bss)
		current_leaves++;
}

static void
ieee80211_sta_leave(struct ieee80211com *ic, struct ieee80211_node *ni)
{
	sae_leaves++;
	ieee80211_bss_leave(ic, ni);
}

static void ieee80211_fix_rate(struct ieee80211_node *ni, int f) { }
static void copy_bss(struct ieee80211_node *n, const struct ieee80211_node *o) { }
static void ieee80211_free_node(struct ieee80211_node *ni) { }
static int ieee80211_chan2mode(struct ieee80211com *ic,
    const struct ieee80211_channel *c) { return 0; }
static void ieee80211_reset_erp(struct ieee80211com *ic) { }
static void ieee80211_wme_initparams(struct ieee80211com *ic) { }

static int
ieee80211_new_state(struct ieee80211com *ic, enum ieee80211_state nstate,
    int arg)
{
	CHECK(arg == -1);
	new_states++;
	ic->ic_state = nstate;
	return 0;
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

/* PRODUCTION JOIN */

static void
reset(void)
{
	sends = send_type = send_arg = leaves = current_leaves = sae_leaves = 0;
	new_states = 0;
	send_node = left = NULL;
}

static void
node(struct ieee80211_node *ni, int id, const char *ssid,
    struct ieee80211_channel *chan)
{
	memset(ni, 0, sizeof(*ni));
	ni->id = id;
	ni->ni_esslen = (uint8_t)strlen(ssid);
	memcpy(ni->ni_essid, ssid, ni->ni_esslen);
	ni->ni_chan = chan;
}

/* Join "to" from state "from" with "old" as ic_bss. */
static void
join(struct ieee80211com *ic, enum ieee80211_state from,
    struct ieee80211_node *old, struct ieee80211_node *to)
{
	reset();
	ic->ic_state = from;
	ic->ic_bss = old;
	CHECK(ieee80211_sta_join(ic, to) == 1);
	CHECK(ic->ic_bss == to && ic->ic_state == IEEE80211_S_AUTH &&
	    new_states == 1);
}

int
main(void)
{
	static const enum ieee80211_state from[] = {
		IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_AUTH,
		IEEE80211_S_ASSOC, IEEE80211_S_RUN
	};
	struct ieee80211_node bss = { .id = 1 };
	struct ieee80211com ic = {
		.ic_opmode = IEEE80211_M_STA,
		.ic_roaming = IEEE80211_ROAMING_MANUAL, .ic_bss = &bss
	};
	size_t i;

	/* A join authenticates with the selected BSS from every state. */
	for (i = 0; i < sizeof(from) / sizeof(from[0]); i++) {
		reset();
		CHECK(auth_state(&ic, from[i], -1) == 0);
		CHECK(sends == 1 && send_node == &bss &&
		    send_type == IEEE80211_FC0_SUBTYPE_AUTH && send_arg == 1);
		CHECK(ic.ic_state == IEEE80211_S_AUTH && leaves == 0);
	}

	/* The native SAE owner sends its own first frame. */
	sae_active = true;
	reset();
	CHECK(auth_state(&ic, IEEE80211_S_RUN, -1) == 0 && sends == 0);
	sae_active = false;

	/* Received frames keep their existing handling. */
	reset();
	CHECK(auth_state(&ic, IEEE80211_S_RUN,
	    IEEE80211_FC0_SUBTYPE_AUTH) == 0);
	CHECK(sends == 1 && send_arg == 2 && ic.ic_state == IEEE80211_S_RUN);
	reset();
	CHECK(auth_state(&ic, IEEE80211_S_ASSOC,
	    IEEE80211_FC0_SUBTYPE_DEAUTH) == 0 && sends == 0);
	reset();
	CHECK(auth_state(&ic, IEEE80211_S_RUN,
	    IEEE80211_FC0_SUBTYPE_DEAUTH) == 0);
	CHECK(sends == 0 && leaves == 1 &&
	    (ic.ic_flags_ext & IEEE80211_FEXT_STA_LEFT) != 0);

	/* Another SSID from RUN: leave the old BSS while it is current. */
	struct ieee80211_channel chan = { 6 };
	struct ieee80211_node home, home2, phone, prefix;
	node(&home, 10, "home", &chan);
	node(&home2, 11, "home", &chan);
	node(&phone, 12, "phone", &chan);
	node(&prefix, 13, "hom", &chan);
	join(&ic, IEEE80211_S_RUN, &home, &phone);
	CHECK(leaves == 1 && current_leaves == 1 && left == &home &&
	    sae_leaves == 0);
	join(&ic, IEEE80211_S_RUN, &home, &prefix);
	CHECK(leaves == 1 && current_leaves == 1 && left == &home &&
	    sae_leaves == 0);
	/* Another access point of the same SSID keeps the link. */
	join(&ic, IEEE80211_S_RUN, &home, &home2);
	CHECK(leaves == 0);
	/* Without an association there is nothing to leave. */
	join(&ic, IEEE80211_S_AUTH, &home, &phone);
	CHECK(leaves == 0);
	join(&ic, IEEE80211_S_ASSOC, &home, &phone);
	CHECK(leaves == 0);
	join(&ic, IEEE80211_S_SCAN, NULL, &phone);
	CHECK(leaves == 0);

	puts("PASS: a station join sends AUTH from every state and leaves "
	    "another network");
	return 0;
}
