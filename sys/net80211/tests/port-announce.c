/* SPDX-License-Identifier: BSD-2-Clause */
/* Station address announcement after (re)association and port open. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define	IEEE80211_ADDR_LEN	6
#define	IEEE80211_ADDR_COPY(d, s)	memcpy((d), (s), IEEE80211_ADDR_LEN)
#define	IEEE80211_DPRINTF(...)	((void)0)
#define	RTM_IEEE80211_ASSOC	1
#define	RTM_IEEE80211_REASSOC	2
#define	RTM_IEEE80211_JOIN	4
#define	RTM_IEEE80211_REJOIN	5
#define	LINK_STATE_UP		2

enum ieee80211_opmode { IEEE80211_M_STA = 1, IEEE80211_M_HOSTAP = 6 };
struct ifnet { int unit; };
struct ieee80211_node {
	uint8_t ni_macaddr[IEEE80211_ADDR_LEN], ni_bssid[IEEE80211_ADDR_LEN];
};
struct ieee80211com {
	struct ifnet *ic_ifp;
	struct ieee80211_node *ic_bss;
	enum ieee80211_opmode ic_opmode;
	unsigned ic_announce;
	int ic_announce_enable;
};
struct ieee80211_join_event { uint8_t iev_addr[IEEE80211_ADDR_LEN]; };
struct ieee80211_assoc_event { int unused; };

static unsigned announces, messages, link_ups;

#define	ether_sprintf(a)	((void)(a), "")
static void rt_ieee80211msg(struct ifnet *ifp, int type, void *data, size_t len)
{ (void)ifp; (void)type; (void)data; (void)len; messages++; }
static bool ieee80211_assoc_event_snapshot(struct ieee80211com *ic,
    struct ieee80211_node *ni, struct ieee80211_assoc_event *e)
{ (void)ic; (void)ni; (void)e; return false; }
static void if_link_state_change(struct ifnet *ifp, int state)
{ (void)ifp; assert(state == LINK_STATE_UP); link_ups++; }
static void if_announce_llinfo(struct ifnet *ifp) { assert(ifp != NULL); announces++; }
#define	atomic_store_relaxed(p, v)	(*(p) = (v))
#define	atomic_load_relaxed(p)	(*(p))
static unsigned atomic_swap_uint(unsigned *p, unsigned v)
{ unsigned o = *p; *p = v; return o; }

/* PRODUCTION */

int
main(void)
{
	struct ifnet ifp = { 0 };
	struct ieee80211_node bss = { { 1 }, { 2 } }, peer = { { 3 }, { 4 } };
	struct ieee80211com ic = { &ifp, &bss, IEEE80211_M_STA, 0, 1 };

	/* Nothing to announce before the station joined a BSS. */
	ieee80211_notify_port_open(&ic);
	assert(announces == 0);
	/* The first association announces once, when the port opens. */
	ieee80211_notify_node_join(&ic, &bss, 1);
	assert(announces == 0 && link_ups == 1 && messages == 1);
	ieee80211_notify_port_open(&ic);
	assert(announces == 1);
	/* A later key change in the same association stays quiet. */
	ieee80211_notify_port_open(&ic);
	assert(announces == 1);
	/* A reassociation to another access point announces again. */
	ieee80211_notify_node_join(&ic, &bss, 0);
	ieee80211_notify_port_open(&ic);
	ieee80211_notify_port_open(&ic);
	assert(announces == 2 && link_ups == 2);
	/* The sysctl switch keeps the join pending flag but sends nothing. */
	ic.ic_announce_enable = 0;
	ieee80211_notify_node_join(&ic, &bss, 0);
	ieee80211_notify_port_open(&ic);
	assert(announces == 2);
	ic.ic_announce_enable = 1;
	/* A departure before the port opens leaves one announcement. */
	ieee80211_notify_node_join(&ic, &bss, 0);
	ieee80211_notify_node_join(&ic, &bss, 0);
	ieee80211_notify_port_open(&ic);
	ieee80211_notify_port_open(&ic);
	assert(announces == 3);
	/* Other nodes and other modes never announce. */
	ieee80211_notify_node_join(&ic, &peer, 1);
	ieee80211_notify_port_open(&ic);
	assert(announces == 3 && link_ups == 5);
	ic.ic_opmode = IEEE80211_M_HOSTAP;
	ieee80211_notify_node_join(&ic, &bss, 1);
	ieee80211_notify_port_open(&ic);
	assert(announces == 3);
	puts("PASS: 9 station port-open announcement checks");
	return 0;
}
