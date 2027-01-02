#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD, AI-assisted.
"""Run the watchdog handoff and the actual boot health loop on a virtual clock."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
state = (root / "usr.sbin/ember-update/health.c").read_text()
driver = (root / "sys/dev/sysmon/sysmon_wdog.c").read_text()


def function(text, name):
    start = text.index("\n" + name + "(")
    return text[text.rindex("\n", 0, start):text.index("\n}", start) + 2]


query = driver[driver.index("\tcase WDOGIOC_SBOOTGRACE:"):driver.index("\tcase WDOGIOC_TICKLE:")]
health = "\n".join(function(state, name) for name in
                   ("health_timeout", "health_budget_ms", "trial_health"))
kernel = "\n".join(function(driver, name) for name in
                   ("sysmon_wdog_setmode", "sysmon_wdog_boot_handoff", "sysmon_wdog_ktickle"))

source = r"""
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <stdlib.h>
#include <sys/wdog.h>
typedef unsigned int u_int;

#ifndef FWRITE
#define FWRITE 2
#endif
#define HEALTH "unused"
static struct wdog_mode mode = {"wdt0", WDOG_MODE_ETICKLE, 60};
static int stopping, attempts, result, descriptors, feeds;
static int64_t now_ms, ready_ms;
static time_t sysmon_wdog_boot_deadline;
static unsigned int sysmon_wdog_boot_grace;
static jmp_buf trap;
static const char *failure;
#define mutex_enter(m) ((void)0)
#define mutex_exit(m) ((void)0)
#define time_uptime ((time_t)(now_ms / 1000))
#define callout_reset(c,t,f,a) ((void)0)
#define callout_stop(c) ((void)0)
#define sysmon_wdog_ref(w) ((void)0)
#define sysmon_wdog_release(w) ((void)0)
struct sysmon_wdog {
    unsigned int smw_period;
    int smw_mode, smw_tickler;
    const char *smw_name;
    int (*smw_setmode)(struct sysmon_wdog *);
    int (*smw_tickle)(struct sysmon_wdog *);
};
static struct sysmon_wdog *sysmon_armed_wdog;
static int setmode_ok(struct sysmon_wdog *w) { assert(w->smw_period == 60); return 0; }
static int feed(struct sysmon_wdog *w) { feeds++; return setmode_ok(w); }
static struct sysmon_wdog timer = {60, 0, 0, "wdt0", setmode_ok, feed};
WATCHDOG_FUNCTIONS
static int query(unsigned long cmd, void *data, int flag)
{
    int error = 0;
    switch (cmd) {
QUERY
    default: assert(0);
    }
    return error;
}
static int wdopen(const char *path, int flags)
{
    assert(!strcmp(path, "/dev/watchdog") && flags == (O_RDWR | O_CLOEXEC));
    descriptors++;
    return 7;
}
static int wdclose(int fd) { assert(fd == 7); descriptors--; return 0; }
static int wdio(int fd, unsigned long cmd, void *data)
{
    assert(fd == 7);
    if (cmd == WDOGIOC_WHICH) { memcpy(data, &mode, sizeof(mode)); return 0; }
    return query(cmd, data, FWRITE) == 0 ? 0 : -1;
}
#define open wdopen
#define close wdclose
#define ioctl wdio
static _Noreturn void fail(const char *why) { failure = why; longjmp(trap, 1); }
static void checkpoint(void) { }
static void trusted(const char *f, bool d) { (void)f; assert(!d); }
static int64_t monotonic_ms(void) { return now_ms; }
static int child_live;
static void reap_probe(pid_t p) { assert(p == 8 && child_live); child_live = 0; }
static int create_probe(void)
{
    assert(!child_live); child_live = 1; attempts++; return 8;
}
static int probe_status(siginfo_t *out)
{
    assert(child_live);
    if (result == -1) return 0; /* stalled probe */
    out->si_pid = 8; out->si_code = CLD_EXITED;
    out->si_status = now_ms < ready_ms ? 1 : result;
    return 0;
}
#define waitid(kind,pid,info,options) probe_status(info)
#define fork create_probe
#define nanosleep(t,r) (now_ms += (t)->tv_nsec / 1000000)
ORDERED_HEALTH
static void run(int seconds, int start, int ready, int code, const char *why)
{
    now_ms = start; ready_ms = ready; attempts = 0; failure = NULL; result = code;
    if (setjmp(trap) == 0) trial_health(seconds == 30 ? NULL : "wdt0", seconds);
    assert(why ? (failure && strstr(failure, why)) : !failure);
    assert(!child_live && descriptors == 0);
}
static void invalid(const char *text)
{
    if (setjmp(trap) == 0) { (void)health_timeout(text); assert(0); }
}
static void handoff(int start)
{
    sysmon_armed_wdog = NULL;
    now_ms = start;
    assert(!sysmon_wdog_boot_handoff(&timer));
    assert(sysmon_wdog_boot_deadline == start / 1000 + 120);
}
int main(void)
{
    assert(health_timeout("30") == 30 && health_timeout("480") == 480);
    invalid(NULL); invalid(""); invalid("-1"); invalid("29"); invalid("481");
    invalid("60s"); invalid(" 60"); invalid("9999999999999");
    run(30, 15000, 352000, 0, "timed out"); assert(now_ms == 45000);
    run(480, 15000, 352000, 0, "cannot verify");
    handoff(1000);
    unsigned int grace = 540;
    assert(query(WDOGIOC_SBOOTGRACE, &grace, 0) == EPERM);
    grace = 119; assert(query(WDOGIOC_SBOOTGRACE, &grace, FWRITE) == EINVAL);
    grace = 541; assert(query(WDOGIOC_SBOOTGRACE, &grace, FWRITE) == EINVAL);
    mode.wm_mode = WDOG_MODE_KTICKLE;
    run(480, 2000, 0, 0, "cannot verify");
    mode.wm_mode = WDOG_MODE_ETICKLE;
    mode.wm_name[0] = 'x'; run(480, 3000, 0, 0, "cannot verify");
    mode.wm_name[0] = 'w';
    mode.wm_period = 0; run(480, 4000, 0, 0, "cannot verify");
    mode.wm_period = 60;
    assert(sysmon_wdog_boot_deadline == 121 && feeds == 1);
    run(480, 15000, 352000, 0, NULL);
    assert(now_ms < 354000 && attempts > 10 && sysmon_wdog_boot_deadline == 541);
    assert(feeds == 1); /* The ioctl never feeds the timer. */
    grace = 120; assert(query(WDOGIOC_SBOOTGRACE, &grace, FWRITE) == EBUSY);
    run(480, 440000, 900000, 0, "timed out"); assert(now_ms == 481000);
    run(480, 481000, 0, 0, "timed out"); assert(!attempts);
    now_ms = 540000; sysmon_wdog_ktickle(NULL); assert(feeds == 2);
    now_ms = 541000; sysmon_wdog_ktickle(NULL); assert(feeds == 2);
    grace = 540; assert(query(WDOGIOC_SBOOTGRACE, &grace, FWRITE) == ETIMEDOUT);
    assert(sysmon_wdog_setmode(&timer, WDOG_MODE_DISARMED, 60) == ETIMEDOUT);
    handoff(0);
    run(90, 10000, 0, 2, "check failed");
    run(90, 20000, 0, -1, "timed out"); assert(attempts == 1 && now_ms == 90000);
    assert(sysmon_wdog_boot_deadline == 150);
    assert(!sysmon_wdog_setmode(&timer, WDOG_MODE_DISARMED, 60));
    assert(!sysmon_wdog_boot_deadline && !sysmon_wdog_boot_grace);
    assert(query(WDOGIOC_SBOOTGRACE, &grace, FWRITE) == ESRCH);
    handoff(0);
    run(31, 10000, 60000, 0, "timed out");
    assert(now_ms == 31000 && sysmon_wdog_boot_deadline == 120);
    handoff(0);
    run(480, 120000, 0, 0, "cannot verify");
    assert(sysmon_wdog_boot_deadline == 120);
    puts("boot health clock and watchdog handoff: passed");
    return 0;
}
"""
source = source.replace("WATCHDOG_FUNCTIONS", kernel).replace("QUERY", query).replace("ORDERED_HEALTH", health)
with tempfile.TemporaryDirectory() as d:
    test = Path(d) / "health"
    (Path(d) / "sys").mkdir()
    for name in ("wdog.h", "ioccom.h"):
        (Path(d) / "sys" / name).write_bytes((root / "sys/sys" / name).read_bytes())
    subprocess.run([*shlex.split(os.environ.get("CC", "cc")), "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter",
                    *shlex.split(os.environ.get("CFLAGS", "")), "-I", d, "-x", "c",
                    "-o", test, "-"], input=source, text=True, check=True)
    subprocess.run([test], check=True, timeout=10)
