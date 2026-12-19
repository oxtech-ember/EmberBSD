#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted), starting a stopped interface again.
"""Run the actual restart path of iwx with a model of the clock and tasks.

An interface that is up must not stay stopped: after a failed start or a
hardware error the driver tries again by itself, less and less often.
"""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

NAMES = (("static bool", "iwx_errlog_valid"), ("void", "iwx_fw_err_report"),
         ("void", "iwx_init_abort"), ("int", "iwx_init"),
         ("void", "iwx_restart_later"), ("void", "iwx_restart_timeout"),
         ("void", "iwx_restart_task"), ("void", "iwx_init_task"))
STRUCTS = ("iwx_error_event_table", "iwx_umac_error_event_table")

PRELUDE = r'''
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#define IFF_UP 1
#define IFF_RUNNING 2
#define IFF_OACTIVE 4
#define IWX_FLAG_RFKILL 0x02
#define IWX_FLAG_HW_ERR 0x80
#define IWX_FLAG_SHUTDOWN 0x100
#define IWX_DEVICE_FAMILY_BZ 9
#define EWOULDBLOCK_ 35
#define ENXIO 6
#define PCATCH 0x100
#define SEC_TO_NSEC(n) (n)
#define __packed __attribute__((__packed__))
#define nitems(a) (sizeof(a) / sizeof((a)[0]))
#define IC2IFP(ic) ((ic)->ic_ifp)
#define rw_assert_wrlock(l) CHECK(*(l) == 1)
enum { IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_RUN };
enum { IEEE80211_M_STA = 1, IEEE80211_M_MONITOR };
struct task { int pending; };
struct refcnt { unsigned int r_refs; };
struct timeout { time_t at; };
struct ifnet { void *if_softc; int if_flags; };
struct node { int ni_chan; };
struct ieee80211com { struct ifnet *ic_ifp; struct node *ic_bss;
    int ic_opmode, ic_state, ic_ibss_chan; };
struct iwx_softc { struct ieee80211com sc_ic;
    struct { struct ifnet ec_if; } sc_ec; void *sc_dev; int sc_flags;
    int sc_generation, ioctl_rwl, sc_initq, sc_restart_tries;
    struct { uint32_t uc_lmac_error_event_table[2], uc_umac_error_event_table; }
    sc_uc; int sc_device_family; struct refcnt task_refs;
    struct task init_task, restart_task; struct timeout sc_restart_to;
    time_t sc_restart_at; bool sc_fw_err, sc_hot; };
static unsigned checks, failures;
#define CHECK(x) do { checks++; if (!(x)) { failures++; \
    fprintf(stderr, "%d: %s\n", __LINE__, #x); } } while (0)
static struct iwx_softc sc;
static struct ifnet *ifp = &sc.sc_ec.ec_if;
static struct node bss;
static time_t time_uptime;
static const int hz = 100;
static int inits, stops, reads, device_stops, fail, crash, notify, stale,
    drained;
static bool device_on;
static uint32_t log_valid;
static enum { PREINIT, START_HW, INIT_HW, SCAN } fail_at;
static char logged[4096];
static void
log_printf(const char *fmt, ...)
{
	size_t used = strlen(logged);
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(logged + used, sizeof(logged) - used, fmt, ap);
	va_end(ap);
}
#define printf log_printf
static const char *device_xname(void *d) { (void)d; return "iwx0"; }
static const char *iwx_desc_lookup(uint32_t n)
{ return n == 0x35 ? "SYSASSERT" : "OTHER"; }
static int splnet(void) { return 0; }
static void splx(int s) { (void)s; }
static void
rw_enter_write(int *l)
{
	CHECK(*l == 0);
	*l = 1;
	if (stale) {	/* an ioctl had the lock and restarted it all */
		stale = 0;
		sc.sc_generation++;
	}
}
static void rw_exit(int *l) { CHECK(*l == 1); *l = 0; }
static void task_add(int q, struct task *t) { (void)q; t->pending = 1; }
static void timeout_add_sec(struct timeout *t, int s)
{ t->at = time_uptime + s; }
static void timeout_del(struct timeout *t) { t->at = 0; }
static bool timeout_pending(struct timeout *t) { return t->at != 0; }
static void refcnt_init(struct refcnt *r) { r->r_refs = 1; }
/* The counted tasks finish when someone waits for them. */
static void
refcnt_finalize(struct refcnt *r, const char *msg)
{
	(void)msg;
	CHECK(r->r_refs == 1u + (unsigned)notify);
	CHECK(sc.sc_flags & IWX_FLAG_SHUTDOWN);
	notify = 0;
	r->r_refs = 0;
}
static int
tsleep(void *chan, int pri, const char *msg, int ticks)
{
	(void)pri; (void)msg; (void)ticks;
	CHECK(chan == &sc.task_refs && !device_on);
	CHECK(sc.sc_flags & IWX_FLAG_SHUTDOWN);
	sc.task_refs.r_refs--;
	drained++;
	return 0;
}
static int
iwx_read_mem(struct iwx_softc *s, uint32_t addr, void *buf, int dwords)
{
	uint32_t *v = buf;

	(void)s;
	CHECK(device_on && addr >= 0x400000);
	memset(buf, 0, (size_t)dwords * 4);
	v[0] = log_valid;
	v[1] = addr == 0x400000 ? 0x35 : 0x2000;
	reads++;
	return 0;
}
void iwx_fw_err_report(struct iwx_softc *);
static void iwx_stop_device(struct iwx_softc *s)
{ (void)s; device_on = false; device_stops++; }
static void
iwx_stop(struct ifnet *i, int disable)
{
	(void)disable;
	CHECK(sc.ioctl_rwl == 1 && (i->if_flags & IFF_RUNNING));
	stops++;
	iwx_fw_err_report(&sc);
	sc.sc_flags |= IWX_FLAG_SHUTDOWN;
	refcnt_finalize(&sc.task_refs, "stop");
	iwx_stop_device(&sc);
	sc.sc_generation++;
	i->if_flags &= ~IFF_RUNNING;
	sc.sc_ic.ic_state = IEEE80211_S_INIT;
	sc.sc_flags &= ~(IWX_FLAG_HW_ERR | IWX_FLAG_SHUTDOWN);
	sc.sc_hot = false;
}
/* One step of a start; the firmware may die in it, or say something. */
static int
step(int at)
{
	if (at == INIT_HW && crash >= 0) {
		for (int n = crash; n > 0; n--) {
			notify++;
			sc.task_refs.r_refs++;
		}
	}
	if (fail == 0 || (int)fail_at != at)
		return 0;
	fail--;
	if (crash < 0) {
		sc.sc_fw_err = true;
		task_add(sc.sc_initq, &sc.init_task);
	}
	return 5;
}
static int iwx_preinit(struct iwx_softc *s)
{ (void)s; CHECK(!(ifp->if_flags & IFF_RUNNING)); inits++;
  return step(PREINIT); }
static void iwx_sae_select(struct iwx_softc *s) { (void)s; }
static int iwx_start_hw(struct iwx_softc *s)
{ (void)s; CHECK(!(sc.sc_flags & IWX_FLAG_SHUTDOWN)); device_on = true;
  return step(START_HW); }
static int iwx_init_hw(struct iwx_softc *s) { (void)s; return step(INIT_HW); }
static void ieee80211_new_state(struct ieee80211com *ic, int state, int arg)
{ (void)arg; ic->ic_state = state; }
static void ieee80211_begin_scan(struct ieee80211com *ic, int reset)
{ (void)ic; (void)reset; CHECK(ifp->if_flags & IFF_RUNNING); }
static int
tsleep_nsec(void *chan, int pri, const char *msg, int nsec)
{
	(void)pri; (void)msg; (void)nsec;
	CHECK(chan == &sc.sc_ic.ic_state);
	if (step(SCAN) != 0)
		return EWOULDBLOCK_;
	sc.sc_ic.ic_state = IEEE80211_S_SCAN;
	return 0;
}
int iwx_init(struct ifnet *);
void iwx_init_abort(struct iwx_softc *);
void iwx_restart_later(struct iwx_softc *, int, int);
void iwx_restart_timeout(void *);
void iwx_restart_task(void *);
void iwx_init_task(void *);
'''

TESTS = r'''
static bool running(void) { return (ifp->if_flags & IFF_RUNNING) != 0; }

static void
run_tasks(void)
{
	while (sc.init_task.pending || sc.restart_task.pending) {
		if (sc.init_task.pending) {
			sc.init_task.pending = 0;
			iwx_init_task(&sc);
		} else {
			sc.restart_task.pending = 0;
			iwx_restart_task(&sc);
		}
		CHECK(sc.ioctl_rwl == 0);
		CHECK(sc.task_refs.r_refs ==
		    (running() ? 1u + (unsigned)notify : 0));
	}
}

/* Let the pending timer fire; its delay, or -1 without one. */
static int
fire(void)
{
	int wait;

	if (sc.sc_restart_to.at == 0)
		return -1;
	wait = (int)(sc.sc_restart_to.at - time_uptime);
	time_uptime = sc.sc_restart_to.at;
	sc.sc_restart_to.at = 0;
	iwx_restart_timeout(&sc);
	run_tasks();
	return wait;
}

static void
setup(void)
{
	memset(&sc, 0, sizeof(sc));
	ifp->if_softc = &sc;
	sc.sc_ic.ic_ifp = ifp;
	sc.sc_ic.ic_bss = &bss;
	sc.sc_ic.ic_opmode = IEEE80211_M_STA;
	sc.sc_uc.uc_lmac_error_event_table[0] = 0x400000;
	sc.sc_uc.uc_umac_error_event_table = 0x500000;
	sc.task_refs.r_refs = 1;
	ifp->if_flags = IFF_UP | IFF_RUNNING;
	device_on = true;
	log_valid = 1;
	fail_at = INIT_HW;
	logged[0] = '\0';
	inits = stops = reads = device_stops = fail = crash = notify = 0;
	stale = drained = 0;
	time_uptime = 1000;
}

static void
fault(int flag)
{
	sc.sc_flags |= flag;
	task_add(sc.sc_initq, &sc.init_task);
	run_tasks();
}

int
main(void)
{
	static const int waits[] = { 5, 10, 30, 60, 120, 300, 300, 300 };
	unsigned i;

	/* A firmware error: one restart at once, and its cause. */
	setup();
	sc.sc_fw_err = true;
	fault(0);
	CHECK(stops == 1 && inits == 1 && !sc.sc_fw_err && running());
	CHECK(strstr(logged, "firmware error 0x00000035 (SYSASSERT)") != NULL);
	CHECK(strstr(logged, "UMAC error 0x00002000") != NULL);
	CHECK(fire() == -1);
	/* Another reason to restart: no report. */
	reads = 0;
	fault(0);
	CHECK(stops == 2 && reads == 0 && running());

	/* A log that is empty, or read from a dead device. */
	for (i = 0; i < 3; i++) {
		setup();
		log_valid = (const uint32_t[]){ 0, ~0u, 0xa5a5a5a2 }[i];
		sc.sc_fw_err = true;
		fault(0);
		CHECK(reads == 2 && logged[0] == '\0');
	}

	/* The start fails, at any step: again, later and later. */
	for (fail_at = PREINIT; fail_at <= SCAN; fail_at++) {
		int at = fail_at;

		setup();
		fail_at = at;
		fail = nitems(waits);
		fault(0);
		for (i = 0; i < nitems(waits); i++) {
			CHECK(!running());
			CHECK(fire() == waits[i]);
		}
		CHECK(running() && fire() == -1);
		CHECK(inits == 1 + (int)nitems(waits));
		CHECK(strstr(logged, "started again") != NULL);
	}

	/* A failure soon after goes on from there, a late one starts over. */
	setup();
	fail = 6;
	fault(0);
	while (!running() && fire() != -1)
		continue;
	time_uptime += 10;
	fail = 1;
	fault(0);
	CHECK(fire() == 300 && running());
	time_uptime += 3600;
	fail = 1;
	fault(0);
	CHECK(fire() == 5 && running());

	/* A firmware error during the start: its cause, the same delays. */
	for (fail_at = START_HW; fail_at <= SCAN; fail_at++) {
		int at = fail_at;

		setup();
		fail_at = at;
		fail = 3;
		crash = -1;
		fault(0);
		CHECK(reads == 2 && strstr(logged, "SYSASSERT") != NULL);
		CHECK(inits == 1 && fire() == 5);
		CHECK(inits == 2 && fire() == 10);
		CHECK(inits == 3 && reads == 6);
		CHECK(fire() == 30 && running());
	}

	/* Tasks of notifications during the start, and those before it. */
	for (fail = 0; fail < 2; fail++) {
		int n = fail;

		setup();
		fail = n;
		crash = 2;
		fault(0);
		CHECK(sc.task_refs.r_refs == (n ? 0 : 3));
		fail = n;
	}
	setup();
	iwx_stop_device(&sc);
	ifp->if_flags = IFF_UP;
	sc.task_refs.r_refs = 2;
	fault(0);
	CHECK(running() && drained == 2);

	/* A hardware error: not at once, but again. */
	setup();
	fault(IWX_FLAG_HW_ERR);
	CHECK(stops == 1 && inits == 0 && !(sc.sc_flags & IWX_FLAG_HW_ERR));
	CHECK(fire() == 5 && inits == 1 && running());
	/* Reported by the start that failed: still one step. */
	setup();
	fail = 1;
	fault(0);
	fault(IWX_FLAG_HW_ERR);
	CHECK(sc.sc_restart_tries == 1 && fire() == 5 && running());

	/* Critical temperature: time to cool down. */
	setup();
	sc.sc_hot = true;
	fault(IWX_FLAG_HW_ERR);
	CHECK(inits == 0 && !sc.sc_hot && fire() == 120 && inits == 1);

	/* The kill switch: no tries; its release starts the interface. */
	setup();
	fault(IWX_FLAG_RFKILL);
	CHECK(stops == 1 && inits == 0 && fire() == -1);
	sc.sc_flags &= ~IWX_FLAG_RFKILL;
	fault(0);
	CHECK(inits == 1 && running());
	/* Also when a try was pending. */
	setup();
	fail = 1;
	fault(0);
	fault(IWX_FLAG_RFKILL);
	sc.sc_flags &= ~IWX_FLAG_RFKILL;
	fault(0);
	CHECK(inits == 2 && running() && fire() == -1);

	/* Taken down, or started by hand, while a try was on its way. */
	setup();
	fail = 1;
	fault(0);
	ifp->if_flags = 0;
	CHECK(fire() == 5 && inits == 1);
	setup();
	iwx_restart_later(&sc, 5, 0);
	CHECK(fire() == -1);
	iwx_restart_timeout(&sc);
	run_tasks();
	CHECK(inits == 0 && stops == 0 && running());

	/* An ioctl restarted it while the task waited for the lock. */
	setup();
	stale = 1;
	fault(0);
	CHECK(inits == 0 && stops == 0 && running());

	/* Nothing is planned for an interface that is down. */
	setup();
	ifp->if_flags = 0;
	iwx_restart_later(&sc, 5, 0);
	CHECK(fire() == -1);
#undef printf
	printf("iwx restart: %u checks, %u failures\n", checks, failures);
	return failures != 0;
}
'''


def function(source, kind, name):
    found = re.search(rf"(?ms)^{kind}\n{name}\(.*?^}}\n", source)
    if found is None:
        raise SystemExit(f"not found: {name}")
    return found[0]


def require(body, pattern, error):
    if re.search(pattern, body) is None:
        raise SystemExit(error)


def check_callers(source):
    """The parts that this fixture does not run."""
    again = (r"err = iwx_init\(ifp\);\s+(?:/\*.*\*/\s+)?if \(err"
             r"(?: && !timeout_pending\(&sc->sc_restart_to\))?\)\s+"
             r"iwx_restart_later\(sc, err, 0\);")
    ioctl = function(source, "int", "iwx_ioctl")
    media = function(source, "int", "iwx_media_change")
    for body in (ioctl, media):
        if len(re.findall(r"= iwx_init\(", body)) != len(
                re.findall(again, body)):
            raise SystemExit("a start that fails has no second try")
    require(ioctl, r"\} else \{\s+timeout_del\(&sc->sc_restart_to\);\s+"
            r"sc->sc_restart_tries = 0;\s+if \(ifp->if_flags & IFF_RUNNING\)"
            r"\s+iwx_stop\(ifp, 1\);", "down does not cancel the next try")
    for name in ("iwx_intr_soft", "iwx_intr_msix_soft"):
        require(function(source, "int", name),
                r"fatal firmware error.*\n.*IWX_FLAG_SHUTDOWN\) == 0\) \{\s+"
                r"sc->sc_fw_err = true;\s+task_add\(",
                f"{name} does not keep the firmware error")
    require(function(source, "void", "iwx_rx_pkt"),
            r"\|= IWX_FLAG_HW_ERR;\s+sc->sc_hot = true;\s+task_add\(",
            "a critical temperature looks like any hardware error")
    stop = function(source, "void", "iwx_stop")
    at = [stop.find(part) for part in (
        "iwx_fw_err_report(sc);", "|= IWX_FLAG_SHUTDOWN;",
        "refcnt_finalize(", "iwx_stop_device(sc);", "sc->sc_hot = false;")]
    if -1 in at or at != sorted(at):
        raise SystemExit("iwx_stop() loses the cause")
    require(function(source, "int", "iwx_preinit"),
            r"if \(err\)\s+iwx_fw_err_report\(sc\);\s+iwx_stop_device\(sc\);",
            "the first firmware load loses the cause")
    # iwx_stop() waits for the tasks on the other queues.
    queues = re.findall(r"task_add\(sc->(\w+),\s*&sc->(?:init|restart)_task\)",
                        source)
    if len(queues) < 2 or set(queues) != {"sc_initq"}:
        raise SystemExit("a restart task shares a queue")
    if re.search(r"iwx_add_task\(sc, sc->sc_initq", source):
        raise SystemExit("a counted task is on the restart queue")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("CC", "cc"))
    parser.add_argument("--cflags", default="")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    source = (root / "ember/development/iwx-be200/src/if_iwx.c").read_text()
    defines = re.findall(r"(?m)^#define IWX_RESTART_\w+.*\n", source)
    defines += [re.search(rf"(?ms)^struct {name} \{{.*?^\}}[^;]*;\n",
                          source)[0] for name in STRUCTS]
    bodies = [function(source, kind, name) for kind, name in NAMES]
    check_callers(source)
    with tempfile.TemporaryDirectory(prefix="iwx-restart-") as work:
        text = Path(work) / "contract.c"
        test = Path(work) / "test"
        text.write_text(PRELUDE + "".join(defines) + "\n".join(bodies) + TESTS)
        subprocess.run([*shlex.split(args.cc), "-std=gnu11", "-Wall",
                        "-Wextra", "-Werror", *shlex.split(args.cflags),
                        str(text), "-o", str(test)], check=True)
        runner = os.environ.get("TEST_RUNNER")
        subprocess.run([*([runner] if runner else []), str(test)], check=True)


if __name__ == "__main__":
    main()
