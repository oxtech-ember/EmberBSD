#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted), leaving a native SAE session.
"""Run the actual leave path of iwx with a model of net80211 and the task.

A native SAE session ends at once when INIT is requested.  The frame that
tells the AP must be queued under the old pairwise key, go out before the
teardown, and the teardown must finish before the request returns.
"""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

NAMES = (("int", "iwx_leave_send"), ("void", "iwx_leave_notify"),
         ("void", "iwx_leave_finish"), ("int", "iwx_newstate"))

PRELUDE = r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "if_iwx_ht.h"
#define IEEE80211_FC0_SUBTYPE_DEAUTH 0xc0
#define IEEE80211_REASON_AUTH_LEAVE 3
#define IFF_DEBUG 4
#define IWX_FLAG_STA_ACTIVE 1
#define IWX_FLAG_HW_ERR 2
#define IWX_FLAG_RFKILL 4
#define IWX_FLAG_SHUTDOWN 8
#define MSEC_TO_NSEC(n) (n)
#define IF_IS_EMPTY(q) ((q)->len == 0)
#define IC2IFP(ic) ((ic)->ic_ifp)
#define printf(...) ((void)device_xname(NULL))
#define IEEE80211_SEND_MGMT(ic, ni, type, reason) \
    send_mgmt(ic, ni, type, reason)
enum ieee80211_state { IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_AUTH,
    IEEE80211_S_ASSOC, IEEE80211_S_RUN };
enum { IEEE80211_M_STA = 1, IEEE80211_M_MONITOR };
struct ifqueue { int len; };
struct ifnet { void *if_softc; int if_flags; };
struct ieee80211com { struct ifnet *ic_ifp; struct ifqueue ic_mgtq;
    void *ic_bss; int ic_opmode; enum ieee80211_state ic_state; };
struct iwx_tx_ring { int queued; };
struct iwx_softc { struct ieee80211com sc_ic; struct iwx_tx_ring txq[1];
    void *sc_dev; int first_data_qid, sc_flags, sc_generation, sc_leave_sent;
    int sc_systq, sc_nswq, newstate_task, mac_ctxt_task, phy_ctxt_task;
    int csa_task, scan_assoc_task, ns_arg;
    uint64_t sc_ns_sae_serial; enum ieee80211_state ns_nstate; };
static unsigned checks, failures;
#define CHECK(x) do { checks++; if (!(x)) { failures++; \
    fprintf(stderr, "%d: %s\n", __LINE__, #x); } } while (0)
static const char *device_xname(void *d) { (void)d; return "iwx0"; }
static struct ifnet ifp;
static struct iwx_softc sc;
/* The session, the frames, and what the task saw. */
static bool sae, retired;
static uint64_t serial;
static int sent, sent_retired, send_error, sleeps, drain_at, task_at;
static int tasks, run_stop_queued, cancelled;
static void run_task(void);
static bool ieee80211_sae_active(const struct ieee80211com *ic)
{ (void)ic; return sae; }
static uint64_t ieee80211_sae_serial(const struct ieee80211com *ic)
{ (void)ic; return serial; }
static void
ieee80211_sae_state_request(struct ieee80211com *ic, int next)
{
	(void)ic;
	if (sae && (next == IEEE80211_S_INIT || next == IEEE80211_S_SCAN)) {
		retired = true;
		serial++;
	}
}
static int
send_mgmt(struct ieee80211com *ic, void *ni, int type, int reason)
{
	CHECK(ni == ic->ic_bss && type == 0xc0 && reason == 3);
	if (send_error != 0)
		return send_error;
	if (retired) {
		sent_retired++;
		return 13;
	}
	sent++;
	sc.txq[0].queued++;
	return 0;
}
static int
tsleep_nsec(void *chan, int pri, const char *msg, int nsec)
{
	(void)chan; (void)pri; (void)msg; (void)nsec;
	sleeps++;
	if (drain_at != 0 && sleeps >= drain_at)
		sc.txq[0].queued = 0;
	if (task_at != 0 && sleeps == task_at && tasks != 0)
		run_task();
	return 0;
}
static void iwx_add_task(struct iwx_softc *s, int q, int *t)
{ (void)s; (void)q; (void)t; tasks++; }
static void iwx_del_task(struct iwx_softc *s, int q, int *t)
{ (void)s; (void)q; (void)t; }
static void iwx_csa_clear(struct iwx_softc *s) { (void)s; }
int iwx_leave_send(struct iwx_softc *, int);
void iwx_leave_notify(struct iwx_softc *, int);
void iwx_leave_finish(struct iwx_softc *);
int iwx_newstate(struct ieee80211com *, enum ieee80211_state, int);
'''

TESTS = r'''
/* iwx_newstate_task(), as far as leaving goes. */
static void
run_task(void)
{
	tasks = 0;
	if ((sc.sc_flags & IWX_FLAG_SHUTDOWN) ||
	    sc.sc_ns_sae_serial != serial) {
		cancelled++;
		return;
	}
	if (sc.sc_ic.ic_state == IEEE80211_S_RUN &&
	    sc.ns_nstate <= IEEE80211_S_RUN) {
		iwx_leave_notify(&sc, sc.ns_nstate == IEEE80211_S_INIT);
		run_stop_queued = sc.txq[0].queued;
	}
	sc.sc_ic.ic_state = sc.ns_nstate;
}

static void
setup(bool with_sae)
{
	memset(&sc, 0, sizeof(sc));
	ifp.if_softc = &sc;
	sc.sc_ic.ic_ifp = &ifp;
	sc.sc_ic.ic_bss = &sc;
	sc.sc_ic.ic_opmode = IEEE80211_M_STA;
	sc.sc_ic.ic_state = sc.ns_nstate = IEEE80211_S_RUN;
	sc.sc_flags = IWX_FLAG_STA_ACTIVE;
	sae = with_sae;
	retired = false;
	serial = 7;
	sent = sent_retired = send_error = sleeps = tasks = cancelled = 0;
	run_stop_queued = -1;
	drain_at = task_at = 0;
}

int
main(void)
{
	/* A request to leave a native SAE session, then SAE off. */
	setup(true);
	task_at = 1;
	drain_at = 4;
	CHECK(iwx_newstate(&sc.sc_ic, IEEE80211_S_INIT, 3) == 0);
	CHECK(sent == 1 && retired && sc.sc_leave_sent == 1 && tasks == 1);
	iwx_leave_finish(&sc);
	/* The frame left before the teardown, and only one was sent. */
	CHECK(sent == 1 && sent_retired == 0 && run_stop_queued == 0);
	CHECK(sc.sc_ic.ic_state == IEEE80211_S_INIT && cancelled == 0);
	CHECK(sc.sc_leave_sent == 0);
	serial++;			/* SAE off */
	iwx_leave_finish(&sc);
	CHECK(sleeps == drain_at);

	/* The request returns although the task never runs. */
	setup(true);
	(void)iwx_newstate(&sc.sc_ic, IEEE80211_S_INIT, 3);
	iwx_leave_finish(&sc);
	CHECK(sleeps == IWX_HT_LEAVE_WAIT_TRIES);

	/* A repeated request changes nothing. */
	setup(true);
	(void)iwx_newstate(&sc.sc_ic, IEEE80211_S_INIT, 3);
	(void)iwx_newstate(&sc.sc_ic, IEEE80211_S_INIT, 3);
	CHECK(sent == 1 && sc.sc_leave_sent == 1 && tasks == 1);

	CHECK(sent_retired == 0);

	/* A scan request after it: the task still lets the frame go out. */
	drain_at = 2;
	(void)iwx_newstate(&sc.sc_ic, IEEE80211_S_SCAN, -1);
	CHECK(sc.sc_leave_sent == 1 && sent == 1);
	run_task();
	CHECK(run_stop_queued == 0 && sc.sc_leave_sent == 0);

	/* A cancelled leave does not speak for the next association. */
	setup(true);
	(void)iwx_newstate(&sc.sc_ic, IEEE80211_S_INIT, 3);
	(void)iwx_newstate(&sc.sc_ic, IEEE80211_S_RUN, -1);
	CHECK(sc.sc_leave_sent == 0);

	/* The AP ended the session, or the BSS was lost: no frame. */
	setup(true);
	(void)iwx_newstate(&sc.sc_ic, IEEE80211_S_SCAN, 0);
	run_task();
	CHECK(sent == 0 && retired && sleeps == 0);
	iwx_leave_finish(&sc);
	CHECK(sleeps == 0);

	/* A frame that cannot be queued does not stop the leave. */
	setup(true);
	send_error = 55;
	task_at = 1;
	(void)iwx_newstate(&sc.sc_ic, IEEE80211_S_INIT, 3);
	CHECK(sent == 0 && sc.sc_leave_sent == 0);
	iwx_leave_finish(&sc);
	CHECK(sc.sc_ic.ic_state == IEEE80211_S_INIT && sleeps == 1);

	/* Firmware without the station, or dead: nothing is sent. */
	setup(true);
	sc.sc_flags = 0;
	(void)iwx_newstate(&sc.sc_ic, IEEE80211_S_INIT, 3);
	CHECK(sent == 0);
	setup(true);
	sc.sc_flags |= IWX_FLAG_HW_ERR;
	(void)iwx_newstate(&sc.sc_ic, IEEE80211_S_INIT, 3);
	CHECK(sent == 0);

	/* A change that cannot finish is not waited for. */
	for (unsigned f = IWX_FLAG_HW_ERR; f <= IWX_FLAG_SHUTDOWN; f <<= 1) {
		setup(true);
		(void)iwx_newstate(&sc.sc_ic, IEEE80211_S_INIT, 3);
		sc.sc_flags |= f;
		iwx_leave_finish(&sc);
		CHECK(sleeps == 0);
	}
	setup(true);
	(void)iwx_newstate(&sc.sc_ic, IEEE80211_S_INIT, 3);
	serial++;		/* the task is cancelled */
	iwx_leave_finish(&sc);
	CHECK(sleeps == 0);

	/* The firmware dies after the frame was queued: no wait for it. */
	setup(true);
	(void)iwx_newstate(&sc.sc_ic, IEEE80211_S_INIT, 3);
	sc.sc_flags |= IWX_FLAG_HW_ERR;
	iwx_leave_notify(&sc, 1);
	CHECK(sleeps == 0 && sc.sc_leave_sent == 0);

	/* Without native SAE the task sends the frame, and nothing waits. */
	setup(false);
	drain_at = 2;
	(void)iwx_newstate(&sc.sc_ic, IEEE80211_S_INIT, 3);
	CHECK(sent == 0);
	iwx_leave_finish(&sc);
	CHECK(sleeps == 0 && sc.sc_ic.ic_state == IEEE80211_S_RUN);
	run_task();
	CHECK(sent == 1 && run_stop_queued == 0);
	CHECK(sc.sc_ic.ic_state == IEEE80211_S_INIT);
#undef printf
	printf("iwx leave: %u checks, %u failures\n", checks, failures);
	return failures != 0;
}
'''


def ordered(text, *parts):
    """The parts must occur in this order."""
    at = 0
    for part in parts:
        found = text.find(part, at)
        if found < 0:
            raise SystemExit(f"missing or out of order: {part}")
        at = found + len(part)


def check_callers(source):
    """The callers that this fixture does not run."""
    ioctl = re.search(r"(?ms)^int\niwx_ioctl\(.*?^}\n", source)[0]
    ordered(ioctl, "case SIOCS80211:", "nstate = sc->ns_nstate;",
            "ieee80211_ioctl(ic, cmd, data);",
            "if (nstate != IEEE80211_S_INIT)", "iwx_leave_finish(sc);",
            "break;")
    stop = re.search(r"(?ms)^void\niwx_stop\(.*?^}\n", source)[0]
    ordered(stop, "iwx_leave_send(sc, 1)", "sc->sc_leave_sent = 1;",
            "ieee80211_sae_retire(ic);", "iwx_leave_notify(sc, 1);",
            "sc->ns_nstate = IEEE80211_S_INIT;", "sc->sc_leave_sent = 0;")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("CC", "cc"))
    parser.add_argument("--cflags", default="")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    driver = root / "ember/development/iwx-be200/src"
    source = (driver / "if_iwx.c").read_text()
    bodies = []
    for kind, name in NAMES:
        found = re.search(rf"(?ms)^{kind}\n{name}\(.*?^}}\n", source)
        if found is None:
            raise SystemExit(f"not found: {name}")
        bodies.append(found[0])
    check_callers(source)
    with tempfile.TemporaryDirectory(prefix="iwx-leave-") as work:
        text = Path(work) / "contract.c"
        test = Path(work) / "test"
        text.write_text(PRELUDE + "\n".join(bodies) + TESTS)
        subprocess.run([*shlex.split(args.cc), "-std=gnu11", "-Wall",
                        "-Wextra", "-Werror", *shlex.split(args.cflags),
                        f"-I{driver}", str(text), "-o", str(test)], check=True)
        runner = os.environ.get("TEST_RUNNER")
        subprocess.run([*([runner] if runner else []), str(test)], check=True)


if __name__ == "__main__":
    main()
