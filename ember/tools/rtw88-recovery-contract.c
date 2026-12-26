/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD native Wi-Fi contract tests, AI-assisted. */
/*
 * The driver bodies are real.  The model supplies one thread: a test step
 * runs a work item, a callout, an ioctl or one pass of the hardware owner,
 * so every interleaving below is explicit and repeatable.
 */
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KASSERT(x)	assert(x)
#define device_xname(d)	((d)->name)
#ifndef __unused
#define __unused	__attribute__((unused))
#endif
#ifndef __arraycount
#define __arraycount(a)	(sizeof(a) / sizeof((a)[0]))
#endif
#ifndef MIN
#define MIN(a, b)	((a) < (b) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b)	((a) > (b) ? (a) : (b))
#endif
#define RTW88_NET_RECOVER_MAX 60U
#define RTW88_NET_QUIET_CALM 120
#define RTW88_NET_PASSIVE_TICKS 100U
#define RTW88_NET_RX_LIMIT 4
#define RTW88_EXEC_STOP 1U
#define RTW88_EXEC_CONTROL 2U
#define RTW88_EXEC_TX 4U
#define IFF_UP 0x1
#define IFF_RUNNING 0x40
#define IFF_OACTIVE 0x400
#define SIOCSIFFLAGS 1
#define SIOCADDMULTI 2
#define SIOCDELMULTI 3
#ifndef ENETRESET
#define ENETRESET 1000
#endif
#define IEEE80211_M_STA 1
#define IEEE80211_CHAN_MAX 14
#define IEEE80211_CHAN_ANYC ((struct channel *)-1)
#define isclr(a, n) (((a)[(n) / 8] & (1U << ((n) % 8))) == 0)
#define isset(a, n) (!isclr(a, n))
#define KERNEL_LOCK(a, b)	((void)(a))
#define KERNEL_UNLOCK_ALL(a, p)	((void)(p))
#define KERNEL_UNLOCK_ONE(a)	((void)0)
#define splnet()	0
#define splx(s)		((void)(s))
#define mstohz(ms)	((int)(ms))
#define getticks()	0

enum ieee80211_state {
	IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_AUTH,
	IEEE80211_S_ASSOC, IEEE80211_S_RUN
};
enum rtw88_control_kind {
	RTW88_CTL_INIT = 1, RTW88_CTL_RECOVER, RTW88_CTL_STATE,
	RTW88_CTL_KEY_FENCE, RTW88_CTL_STOP, RTW88_CTL_QUIET
};
#define RTW88_NET_STAGE_CORE 3U
#define RTW88_NET_STAGE_RESTART 6U

struct timeval_model { uint64_t last; bool seen; };
typedef struct { bool locked; } kmutex_t;
typedef struct { const char *name; } *device_t;
typedef struct {
	void (*func)(void *);
	void *arg;
	int ticks;
	bool pending, alive;
} callout_t;
struct work { int unused; };
struct workqueue {
	void (*func)(struct work *, void *);
	void *arg;
	struct work *queued;
	bool alive;
};
struct rtw88_async_epoch { uint32_t generation; uint64_t epoch, key_epoch; };
struct channel_tuple { unsigned primary, center, width_mhz; };
struct rtw88_control_snapshot {
	enum rtw88_control_kind kind;
	struct rtw88_async_epoch id;
	uint64_t sae_serial;
	enum ieee80211_state state;
	int arg;
	struct channel_tuple channel;
};
struct rtw88_control_result { struct rtw88_async_epoch id; int error; };
struct rtw88_net_state_diag {
	int state, channel, error;
	unsigned stage, aid, basic, slot;
};
struct rtw88_net_hw_snapshot {
	uint32_t generation;
	int started, running, linked, stop_requested, power_ready;
};
struct ifnet { unsigned if_flags; int if_timer; void *if_softc; };
struct channel { unsigned ic_freq, ic_flags; };
struct ieee80211com {
	int ic_opmode, ic_state;
	struct channel ic_channels[IEEE80211_CHAN_MAX + 1], *ic_curchan;
	uint8_t ic_chan_active[4];
	int ic_mgtq;
	void *ic_bss;
	struct ifnet *ic_ifp;
};
struct rtw88_softc;
struct rtw88_hci_ops { int (*status)(struct rtw88_softc *); };
struct rtw88_softc {
	const struct rtw88_hci_ops *sc_hci;
	void *sc_executor, *sc_bootstrap_wait;
	void *sc_rx_frame, *sc_tx_complete, *sc_net_cookie, *sc_net;
};
struct rtw88_net_policy { uint64_t epoch; int dying, accepting; };

struct rtw88_net {
	struct { struct ifnet ec_if; } ec;
	struct ieee80211com ic;
	struct rtw88_softc *core;
	device_t dev;
	kmutex_t *lock;
	struct workqueue *wq;
	struct workqueue *recover_wq;
	struct work recover_work, state_work;
	callout_t recover_timer;
	struct sysctllog *sysctllog;
	struct timeval_model recover_said;
	const char *fault_op;
	int fault_error;
	unsigned faults, restarts, unsaid, recover_delay;
	int recover_queued, recover_armed, recover_due, recover_say;
	int recover_active, latch_said;
	int quiet_retry, quiet_passive, quiet_pending;
	unsigned quiet_delay, scan_passive;
	long quiet_last;
	void *softint;
	callout_t scan, tx_retry;
	struct rtw88_net_policy policy;
	struct { struct rtw88_async_epoch id; int closed, error; } async;
	uint64_t key_epoch, state_sae_serial, async_failed, stop_epoch;
	int key_error, key_depth, stack_detached;
	unsigned tx_producers, tx_timer;
	int io_active, prep_granted, prep_requested, stop_pending, stop_hold;
	int state_enqueued, state_running, state_again;
	struct rtw88_net_hw_snapshot hw;
	struct rtw88_control_snapshot control_pending, control_owner;
	struct rtw88_control_result control_result;
	struct rtw88_net_state_diag control_pending_diag, control_result_diag;
	int control_pending_valid, control_active, control_ready;
	int control_result_wme, wme_pending, init_requested;
	int async_fault, init_failed, parent_init_failed, work_pending;
	int reset_required, tx_quiet, quiet_error, quiet_delivered;
	int stop_error, stop_pause, csa_pending, run_pending, state_arg;
	enum ieee80211_state requested;
	unsigned channel;
	struct channel_tuple pending_channel;
	int (*parent_state)(struct ieee80211com *, enum ieee80211_state, int);
	struct { int init_pending, init_error; uint32_t init_generation; } stats;
	struct {
		unsigned run_passes, run_published, run_fails;
		int run_error;
		uint8_t run_stage;
	} neg;
	struct { void *m; } rx[RTW88_NET_RX_LIMIT];
};

/* ----- kernel model ----- */
static uint64_t now_s;
#define time_uptime	((long)now_s)
static int state_error;		/* result of the next state changes */
static bool ifnet_locked;
static int lines, latched_lines, transport;
static unsigned stops_posted;
static char last_line[160];
static struct workqueue workqueues[4];

static void mutex_enter(kmutex_t *m) { assert(!m->locked); m->locked = true; }
static void mutex_exit(kmutex_t *m) { assert(m->locked); m->locked = false; }
static int mutex_owned(kmutex_t *m) { return m->locked; }
#define IFNET_LOCK(i)	do { assert(!ifnet_locked); ifnet_locked = true; } while (0)
#define IFNET_UNLOCK(i)	do { assert(ifnet_locked); ifnet_locked = false; } while (0)

static void
workqueue_enqueue(struct workqueue *wq, struct work *wk, void *ci)
{
	assert(wq != NULL && wq->alive);
	assert(wq->queued == NULL);	/* never queue a queued item */
	wq->queued = wk;
}
static void workqueue_destroy(struct workqueue *wq)
{
	assert(wq->alive && wq->queued == NULL);
	wq->alive = false;
}

static void callout_init(callout_t *c, int f)
{ memset(c, 0, sizeof(*c)); c->alive = true; }
static void callout_setfunc(callout_t *c, void (*f)(void *), void *a)
{ c->func = f; c->arg = a; }
static void callout_schedule(callout_t *c, int t)
{ c->ticks = t; c->pending = true; }
static void callout_stop(callout_t *c) { c->pending = false; }
static void callout_halt(callout_t *c, void *l) { c->pending = false; }
static bool callout_pending(callout_t *c) { return c->pending; }
static void callout_destroy(callout_t *c)
{ assert(!c->pending); c->alive = false; }
#define CALLOUT_MPSAFE 1

static int
ratecheck(struct timeval_model *last, const void *interval)
{
	if (last->seen && now_s - last->last < 60)
		return 0;
	last->seen = true;
	last->last = now_s;
	return 1;
}

static void
aprint_error_dev(device_t dev, const char *fmt, ...)
{
	char line[sizeof(last_line)];
	va_list ap;

	va_start(ap, fmt);
	(void)vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (strncmp(line, "fault:", 6) != 0)
		return;
	lines++;
	if (strstr(line, "latched") != NULL)
		latched_lines++;
	memcpy(last_line, line, sizeof(line));
}

/* ----- stack and core services the bodies call ----- */
static void rtw88_executor_schedule(struct rtw88_softc *sc, uint32_t why)
{ if ((why & RTW88_EXEC_STOP) != 0) stops_posted++; }
static int rtw88_executor_owned(struct rtw88_softc *sc) { return 0; }
static int rtw88_executor_drain(struct rtw88_softc *sc) { return 0; }
static int rtw88_executor_destroy(struct rtw88_softc *sc) { return 0; }
static unsigned rtw88_net_request(struct rtw88_net_policy *p)
{ p->epoch++; p->accepting = 0; return 0; }
static void rtw88_net_close(struct rtw88_net_policy *p)
{ p->dying = 1; p->epoch++; p->accepting = 0; }
static int rtw88_net_commit(struct rtw88_net_policy *p, uint64_t e, int err,
    int accept)
{
	if (e != p->epoch)
		return ESTALE;
	p->accepting = err == 0 && accept;
	return err;
}
static int rtw88_net_beacon_start(struct rtw88_net_policy *p, uint64_t e,
    uint32_t t) { return 0; }
static unsigned rtw88_net_tx_queued(const struct rtw88_net *n) { return 0; }
static void rtw88_async_withdraw(void *a, const struct rtw88_async_epoch *id)
{ }
static void rtw88_net_schedule_softint(struct rtw88_net *n) { }
static void rtw88_net_tx_pending_discard(struct rtw88_net *n) { }
static void rtw88_net_ht20_publish(struct rtw88_net *n, void *p) { }
static void rtw88_net_rxba_quiesce(struct rtw88_net *n) { }
static void rtw88_net_rxba_detach(struct rtw88_net *n) { }
static int rtw88_net_shutdown_check(struct rtw88_net *n) { return 0; }
static uint32_t rtw88_net_now_ms(void) { return 0; }
static int kpause(const char *w, bool i, int t, void *l) { return 0; }
static void softint_disestablish(void *s) { }
static void m_freem(void *m) { }
static void if_detach(struct ifnet *i) { }
static void ieee80211_ifdetach(struct ieee80211com *ic) { }
static void ieee80211_rxba_reset(struct ieee80211com *ic, void *ni) { }
static void ieee80211_sae_retire(struct ieee80211com *ic) { }
static uint64_t ieee80211_sae_serial(struct ieee80211com *ic) { return 1; }
static void ieee80211_drain_ifq(int *q) { }
static int ieee80211_new_state(struct ieee80211com *ic,
    enum ieee80211_state s, int a) { ic->ic_state = s; return 0; }
static int ieee80211_ht20_state_request(struct ieee80211com *ic, int s)
{ return 0; }
static unsigned ieee80211_chan2ieee(struct ieee80211com *ic,
    struct channel *c) { return (unsigned)(c - ic->ic_channels); }
static int ifioctl_common(struct ifnet *i, unsigned long c, void *d)
{ return 0; }
static int ieee80211_ioctl(struct ieee80211com *ic, unsigned long c, void *d)
{ return 0; }
static void rtw88_net_hw_get_locked(struct rtw88_net *n,
    struct rtw88_net_hw_snapshot *hw) { *hw = n->hw; }
static void rtw88_stop(void *c) { }
static int rtw88_tx_quiet(struct rtw88_softc *sc) { return 0; }
static int ieee80211_next_scan(struct ieee80211com *ic) { return 0; }
static int rtw88_start(void *c) { assert(!"synchronous path"); return 0; }
static int rtw88_net_state_snapshot(struct rtw88_net *n,
    struct rtw88_control_snapshot *r, struct rtw88_net_state_diag *d, int w)
{
	memset(r, 0, sizeof(*r));
	/* The driver's snapshot clears the diagnostics too. */
	memset(d, 0, sizeof(*d));
	r->kind = RTW88_CTL_STATE;
	r->state = n->requested;
	r->sae_serial = n->state_sae_serial;
	r->id.generation = n->hw.generation;
	r->id.epoch = n->policy.epoch;
	r->id.key_epoch = n->key_epoch;
	return 0;
}
static int rtw88_net_request_control(struct rtw88_net *n,
    const struct rtw88_control_snapshot *r)
{
	mutex_enter(n->lock);
	n->control_pending = *r;
	n->control_pending_valid = 1;
	mutex_exit(n->lock);
	return 0;
}
static int rtw88_net_state_format(char *b, size_t n,
    const struct rtw88_net_state_diag *d)
{ return snprintf(b, n, "state failed: stage %u error %d\n", d->stage, d->error); }

/* The synchronous (PCI) branches are compiled but never taken. */
static void workqueue_wait(struct workqueue *, struct work *);
static void rtw88_net_state_async(struct rtw88_net *);
static int rtw88_net_init(struct ifnet *);

/* ----- sysctl ----- */
#ifndef OLD_CODE
struct sysctllog { int live; };
struct sysctlnode { const char *sysctl_name; void *sysctl_data; };
static struct sysctlnode nodes[4];
static int (*handlers[4])(const struct sysctlnode *, int *);
static unsigned nnodes;
#define CTLTYPE_NODE 1
#define CTLTYPE_INT 2
#define CTLFLAG_READONLY 1
#define CTL_HW 6
#define CTL_CREATE -1
#define CTL_EOL -2
#define SYSCTL_DESCR(s) (s)
#define SYSCTLFN_ARGS const struct sysctlnode *rnode, int *result
#define SYSCTLFN_CALL(n) (n), result
static int
sysctl_lookup(const struct sysctlnode *node, int *result)
{
	*result = *(const int *)node->sysctl_data;
	return 0;
}
static int
sysctl_createv(struct sysctllog **log, int f, const struct sysctlnode **parent,
    const struct sysctlnode **out, int flags, int type, const char *name,
    const char *descr, int (*fn)(const struct sysctlnode *, int *), int q,
    void *data, size_t len, ...)
{
	static struct sysctllog l;
	static struct sysctlnode top;

	*log = &l;
	l.live = 1;
	if (type == CTLTYPE_NODE) {
		top.sysctl_name = name;
		*out = &top;
		return 0;
	}
	assert(nnodes < __arraycount(nodes) && (flags & CTLFLAG_READONLY));
	nodes[nnodes].sysctl_name = name;
	nodes[nnodes].sysctl_data = data;
	handlers[nnodes++] = fn;
	return 0;
}
static void sysctl_teardown(struct sysctllog **log)
{ (*log)->live = 0; nnodes = 0; }
#define IPL_NET 1
#define PRI_NONE 0
static int
workqueue_create(struct workqueue **out, const char *name,
    void (*func)(struct work *, void *), void *arg, int pri, int ipl, int flags)
{
	unsigned i;

	assert(flags == 0);	/* the start path needs the big lock */
	for (i = 0; i < __arraycount(workqueues); i++)
		if (!workqueues[i].alive)
			break;
	assert(i < __arraycount(workqueues));
	workqueues[i] = (struct workqueue){ .func = func, .arg = arg,
	    .alive = true };
	*out = &workqueues[i];
	return 0;
}
/* The real HCI status body over a two-field model of its context. */
struct hci_model_bus { bool fifo_failed; };
struct hci_model_parent {
	int (*status)(void *);
	void *cookie;
};
struct rtw88_sdio_hci {
	struct hci_model_bus *bus;
	struct hci_model_parent parent;
};
static struct rtw88_sdio_hci *hci_context;
#define rtw88_sdio_hci_context(sc)	hci_context
#include "hci-status.inc"
static int
hci_parent_status(void *cookie)
{
	return *(const int *)cookie;
}
static int
hci_status_model(bool fifo, int host)
{
	struct hci_model_bus bus = { fifo };
	struct rtw88_sdio_hci ctx = { &bus, { hci_parent_status, &host } };

	int error;

	hci_context = &ctx;
	error = rtw88_sdio_hci_status(NULL);
	hci_context = NULL;
	return error;
}
#endif

static void kmem_free(void *p, size_t n) { free(p); }

#ifdef OLD_CODE
#define rtw88_net_fault_locked_op(n, o, e)	rtw88_net_fault_locked(n, e)
#define rtw88_net_fault_op(n, o, e)		rtw88_net_fault(n, e)
#else
#define rtw88_net_fault_locked_op(n, o, e)	rtw88_net_fault_locked(n, o, e)
#define rtw88_net_fault_op(n, o, e)		rtw88_net_fault(n, o, e)
static void rtw88_net_recover_fault_locked(struct rtw88_net *, const char *,
    int);
static void rtw88_net_recover_kick_locked(struct rtw88_net *);
static void rtw88_net_recover_end_locked(struct rtw88_net *);
static void rtw88_net_recover_quiet_locked(struct rtw88_net *);
static void rtw88_net_recover_drain(struct rtw88_net *);
static void rtw88_net_recover_detach(struct rtw88_net *);
#endif

#define timeval timeval_model
#include "driver.inc"
#include "recovery.inc"

static void
workqueue_wait(struct workqueue *wq, struct work *wk)
{
	if (wq->queued == NULL)
		return;
	wq->queued = NULL;
	if (wq->func != NULL)
		wq->func(wk, wq->arg);
}

/* ----- scenarios ----- */
static struct rtw88_softc core;
static struct rtw88_hci_ops hci;
static struct rtw88_net *net;
static struct workqueue state_wq;
static kmutex_t child;
static struct { const char *name; } device = { "rtwsdio0" };
static int start_error;		/* result of the next hardware starts */

/* Run an operation, then check it: assert() holds no call with an effect. */
#define EXPECT(call, value)	do {					\
	const int got_ = (call);					\
	assert(got_ == (value));					\
} while (0)
#define UP()	((net->ec.ec_if.if_flags & IFF_UP) != 0)
#define RUNNING()	((net->ec.ec_if.if_flags & IFF_RUNNING) != 0)

static int
parent_state(struct ieee80211com *ic, enum ieee80211_state s, int arg)
{
	ic->ic_state = s;
	return 0;
}

#ifndef OLD_CODE
static int
status_op(struct rtw88_softc *sc)
{
	return transport;
}
#endif

static void
create(void)
{
	unsigned i;

	memset(workqueues, 0, sizeof(workqueues));
	memset(&core, 0, sizeof(core));
	transport = start_error = state_error = lines = latched_lines = 0;
	stops_posted = 0;
	now_s = 1000;
	net = calloc(1, sizeof(*net));
	assert(net != NULL);
	net->lock = &child;
	net->dev = (void *)&device;
	net->core = &core;
	core.sc_executor = &core;
	core.sc_hci = &hci;
#ifndef OLD_CODE
	hci.status = status_op;
#endif
	state_wq = (struct workqueue){ .alive = true };
	net->wq = &state_wq;
	net->key_epoch = 1;
	net->parent_state = parent_state;
	net->ec.ec_if.if_softc = net;
	net->ic.ic_ifp = &net->ec.ec_if;
	net->ic.ic_opmode = IEEE80211_M_STA;
	for (i = 1; i <= 13; i++) {
		net->ic.ic_channels[i].ic_freq = 2407 + 5 * i;
		net->ic.ic_channels[i].ic_flags = 1;
		net->ic.ic_chan_active[i / 8] |= 1U << (i % 8);
	}
	net->ic.ic_curchan = &net->ic.ic_channels[1];
	callout_init(&net->scan, 0);
	callout_init(&net->tx_retry, 0);
#ifndef OLD_CODE
	EXPECT(rtw88_net_recover_attach(net), 0);
#endif
}

/* One pass of the hardware owner and of the state worker. */
static void
owner(void)
{
	mutex_enter(net->lock);
	if (net->stop_pending) {
		net->stop_pending = 0;
		net->hw.started = net->hw.running = 0;
		net->hw.generation++;
		/* The stop service asks for the state worker again. */
		net->prep_requested = 1;
	}
	if (net->prep_requested) {
		net->prep_requested = 0;
		net->prep_granted = 1;
		/* The grant wakes the state worker, as in the driver. */
		rtw88_net_state_schedule_locked(net);
	}
	if (net->control_pending_valid) {
		net->control_pending_valid = 0;
		net->control_owner = net->control_pending;
		net->control_result.id = net->control_pending.id;
		net->control_result.error = 0;
		if (net->control_owner.kind == RTW88_CTL_INIT ||
		    net->control_owner.kind == RTW88_CTL_RECOVER) {
			net->control_result.error = start_error;
			if (start_error == 0 && transport == 0)
				net->hw.started = net->hw.running = 1;
			else if (start_error == 0)
				net->control_result.error = transport;
		} else
			net->control_result.error = state_error;
		net->control_ready = 1;
		rtw88_net_state_schedule_locked(net);
	}
	mutex_exit(net->lock);
	if (state_wq.queued != NULL) {
		state_wq.queued = NULL;
		rtw88_net_state_async(net);
	}
}

/* Run everything that is queued, but no callout. */
static void
settle(void)
{
	unsigned n;

	for (n = 0; n < 32; n++) {
		if (state_wq.queued == NULL && !net->control_pending_valid &&
		    !net->stop_pending && !net->prep_requested
#ifndef OLD_CODE
		    && net->recover_wq->queued == NULL
#endif
		    )
			return;
		owner();
#ifndef OLD_CODE
		if (net->recover_wq->queued != NULL) {
			struct work *wk = net->recover_wq->queued;

			net->recover_wq->queued = NULL;
			net->recover_wq->func(wk, net->recover_wq->arg);
		}
#endif
	}
}

/* Let the armed pause elapse; report its length in seconds. */
static int
elapse(void)
{
	callout_t *c = &net->recover_timer;
	int ms;

	if (!c->pending)
		return 0;
	ms = c->ticks;
	c->pending = false;
	now_s += ms / 1000;
	c->func(c->arg);
	return ms / 1000;
}

static void
ifconfig(bool up)
{
	int flags = SIOCSIFFLAGS;

	IFNET_LOCK(&net->ec.ec_if);
	if (up)
		net->ec.ec_if.if_flags |= IFF_UP;
	else
		net->ec.ec_if.if_flags &= ~IFF_UP;
	(void)rtw88_net_ioctl(&net->ec.ec_if, flags, NULL);
	IFNET_UNLOCK(&net->ec.ec_if);
}

/* The stack reaches RUN: what "connected" means to the driver. */
static void
associate(void)
{
	struct rtw88_control_snapshot r;
	struct rtw88_net_state_diag d;

	mutex_enter(net->lock);
	net->requested = IEEE80211_S_RUN;
	(void)rtw88_net_state_snapshot(net, &r, &d, 0);
	mutex_exit(net->lock);
	EXPECT(rtw88_net_state_complete(net, &r, &d, 0), 0);
	net->requested = IEEE80211_S_SCAN;
}

static void
connected(void)
{
	ifconfig(true);
	settle();
	assert(RUNNING());
	associate();
	settle();
}

static void
inject(const char *op, int error)
{
	mutex_enter(net->lock);
	if (strcmp(op, "tx") == 0)
		rtw88_net_fault_locked_op(net, "tx", error);
	else
		rtw88_net_fault_op(net, op, error);
	mutex_exit(net->lock);
}

static void
destroy(void)
{
	EXPECT(rtw88_net_detach_async(net), 0);
	assert(!ifnet_locked && !child.locked);
	net = NULL;
}

#define NEED(cond, what) do {						\
	if (!(cond)) {							\
		fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, what); \
		exit(1);						\
	}								\
} while (0)

static unsigned
every_path_returns(void)
{
	static const char *const ops[] = { "interrupt", "rx-retry",
	    "irq-mask", "poll", "reopen", "transport", "tx", "control",
	    "state" };
	unsigned i, failed = 0;

	/* Try every path, so that an old driver shows each one. */
	for (i = 0; i < __arraycount(ops); i++) {
		create();
		connected();
		inject(ops[i], EIO);
		settle();
		assert(!RUNNING() && UP());
		/* The TX owner stops the hardware itself. */
		assert(stops_posted > 0 || strcmp(ops[i], "tx") == 0);
		(void)elapse();
		settle();
		if (!RUNNING()) {
			fprintf(stderr, "path %s: interface did not come back\n",
			    ops[i]);
			failed++;
			destroy();
			continue;
		}
#ifndef OLD_CODE
		NEED(lines == 1 && strstr(last_line, ops[i]) != NULL &&
		    strstr(last_line, "usable") != NULL, "first fault line");
		assert(net->restarts == 1 && net->faults == 1);
#endif
		destroy();
	}
	return failed;
}

/* net80211 asks for INIT after it calls the announcement hook. */
static void
announce(bool valid_switch)
{
	if (valid_switch)
		rtw88_net_sta_csa(&net->ic);
	else
		rtw88_net_sta_quiet(&net->ic);
	mutex_enter(net->lock);
	if (net->csa_pending == 1)
		net->csa_pending = 2;
	net->requested = IEEE80211_S_INIT;
	net->state_arg = -1;
	net->work_pending = 1;
	rtw88_net_state_schedule_locked(net);
	mutex_exit(net->lock);
	net->ic.ic_state = IEEE80211_S_INIT;
}

/* A state change that the stack asks of a running interface. */
static void
transition(enum ieee80211_state state)
{
	mutex_enter(net->lock);
	net->requested = state;
	net->work_pending = 1;
	rtw88_net_state_schedule_locked(net);
	mutex_exit(net->lock);
}

static void
key_fence(void)
{
	struct rtw88_control_snapshot r;
	struct rtw88_net_state_diag d;

	mutex_enter(net->lock);
	(void)rtw88_net_state_snapshot(net, &r, &d, 0);
	mutex_exit(net->lock);
	r.kind = RTW88_CTL_KEY_FENCE;
	EXPECT(rtw88_net_request_control(net, &r), 0);
}

/* Let pauses elapse, with nobody at the console. */
static bool
returns(void)
{
	unsigned i;

	for (i = 0; i < 8 && !RUNNING(); i++) {
		(void)elapse();
		settle();
	}
	return RUNNING();
}

enum event {
	CSA, CSA_FAULT_EARLY, CSA_FAULT_LATE, FIRST_START, RUN_REFUSED,
	KEY_REFUSED, QUIET, CSA_DOWN_UP, QUIET_DOWN_UP, CSA_UP_AGAIN, EVENTS
};

static unsigned
closed_paths_return(void)
{
	static const char *const names[EVENTS] = { "csa",
	    "csa, fault before stop", "csa, fault after stop",
	    "first start refused", "run transition refused",
	    "key fence refused", "quiet or damaged beacon",
	    "csa, then down and up", "quiet, then down and up",
	    "csa, then up again" };
	unsigned e, failed = 0;
	bool back;

	for (e = 0; e < EVENTS; e++) {
		create();
		if (e == FIRST_START) {
			start_error = EIO;
			ifconfig(true);
			settle();
			assert(!RUNNING() && UP());
			start_error = 0;
			back = returns();
		} else {
			connected();
			switch (e) {
			case RUN_REFUSED:
				state_error = EIO;
				transition(IEEE80211_S_RUN);
				break;
			case KEY_REFUSED:
				state_error = EIO;
				key_fence();
				break;
			default:
				announce(e != QUIET && e != QUIET_DOWN_UP);
				break;
			}
			if (e == CSA_FAULT_EARLY)
				inject("interrupt", EIO);
			settle();
			if (e == CSA_FAULT_LATE) {
				inject("interrupt", EIO);
				settle();
			}
			assert(!RUNNING() && UP());
			state_error = 0;
			if (e == CSA_DOWN_UP || e == QUIET_DOWN_UP) {
				ifconfig(false);
				settle();
				ifconfig(true);
				settle();
				back = RUNNING();
			} else if (e == CSA_UP_AGAIN) {
				ifconfig(true);
				settle();
				back = RUNNING();
			} else
				back = returns();
		}
		fprintf(stderr, "%-26s %s\n", names[e],
		    back ? "returns" : "stays down");
		if (!back)
			failed++;
#ifndef OLD_CODE
		if (e == FIRST_START)
			NEED(strstr(last_line, "op init") != NULL, "op init");
		if (e == RUN_REFUSED)
			NEED(strstr(last_line, "op state") != NULL, "op state");
		if (e == KEY_REFUSED)
			NEED(strstr(last_line, "op key") != NULL, "op key");
		if (e == CSA)
			NEED(strstr(last_line, "op csa") != NULL &&
			    rtw88_net_scan_probe_admit(&net->ic) == 0,
			    "a switch may probe");
#endif
		destroy();
	}
	return failed;
}

#ifndef OLD_CODE
static int
node(const char *name)
{
	unsigned i;
	int v = -1;

	for (i = 0; i < nnodes; i++)
		if (strcmp(nodes[i].sysctl_name, name) == 0)
			EXPECT(handlers[i](&nodes[i], &v), 0);
	return v;
}

static void
pauses_grow(void)
{
	static const int want[] = { 1, 2, 4, 8, 16, 32, 60, 60, 60 };
	unsigned i;

	create();
	connected();
	start_error = ETIMEDOUT;
	inject("poll", EIO);
	settle();
	for (i = 0; i < __arraycount(want); i++) {
		EXPECT(elapse(), want[i]);
		settle();
		assert(!RUNNING());
	}
	start_error = 0;
	EXPECT(elapse(), 60);
	settle();
	assert(RUNNING());
	/* Started is not connected: the pause keeps its length. */
	inject("poll", EIO);
	settle();
	EXPECT(elapse(), 60);
	settle();
	assert(RUNNING());
	associate();
	settle();
	inject("poll", EIO);
	settle();
	EXPECT(elapse(), 1);
	settle();
	assert(RUNNING());
	destroy();
}

static void
lines_are_bounded(void)
{
	unsigned i;

	create();
	connected();
	for (i = 0; i < 25; i++) {
		inject("poll", EIO);
		settle();
		(void)elapse();
		settle();
		assert(RUNNING());
		associate();
		settle();
	}
	assert(lines == 1);
	now_s += 60;
	inject("tx", ENOBUFS);
	settle();
	assert(lines == 2 && strstr(last_line, "(24 not shown)") != NULL);
	assert(node("faults") == 26 && node("restarts") == 25);
	assert(node("transport_error") == 0);
	destroy();
}

static void
latched_is_reported_only(void)
{
	unsigned i;

	create();
	connected();
	transport = EIO;
	inject("poll", EIO);
	settle();
	assert(!RUNNING() && !net->recover_timer.pending);
	assert(lines == 1 && latched_lines == 1);
	assert(node("transport_error") == EIO && node("restarts") == 0);
	for (i = 0; i < 8; i++) {
		inject("transport", EIO);
		settle();
	}
	assert(lines == 1 && !net->recover_timer.pending && !RUNNING());
	destroy();

	/* The latch appears during a restart, after the first line. */
	create();
	connected();
	inject("poll", ETIMEDOUT);
	settle();
	assert(lines == 1 && latched_lines == 0);
	(void)elapse();
	{
		struct work *wk = net->recover_wq->queued;

		assert(wk != NULL);
		net->recover_wq->queued = NULL;
		net->recover_wq->func(wk, net->recover_wq->arg);
	}
	transport = EIO;	/* the bus dies under the new start */
	settle();
	assert(!RUNNING() && !net->recover_timer.pending);
	assert(latched_lines == 1 && node("restarts") == 1);
	destroy();

	/* The latch is already there when the pause elapses. */
	create();
	connected();
	inject("poll", ETIMEDOUT);
	settle();
	transport = EIO;
	(void)elapse();
	settle();
	assert(!RUNNING() && latched_lines == 1 && node("restarts") == 0);
	destroy();

	/* A closed queue identity cannot start either. */
	create();
	connected();
	net->async.closed = 1;
	net->async.error = EOVERFLOW;
	inject("state", EOVERFLOW);
	settle();
	assert(!RUNNING() && !net->recover_timer.pending && lines == 1);
	assert(strstr(last_line, "impossible") != NULL);
	destroy();
}

static void
down_cancels(void)
{
	/* before the report work runs */
	create();
	connected();
	inject("poll", EIO);
	ifconfig(false);
	settle();
	assert(!net->recover_timer.pending && !RUNNING());
	destroy();

	/* while the pause runs, and a callout that was already firing */
	create();
	connected();
	inject("poll", EIO);
	settle();
	assert(net->recover_timer.pending);
	ifconfig(false);
	assert(!net->recover_timer.pending);
	net->recover_timer.func(net->recover_timer.arg);
	settle();
	assert(!RUNNING() && net->restarts == 0);
	/* and a later "up" starts from a clean state */
	ifconfig(true);
	settle();
	assert(RUNNING());
	inject("poll", EIO);
	settle();
	EXPECT(elapse(), 1);
	settle();
	assert(RUNNING());
	destroy();

	/* after the pause elapsed, with the start work still queued */
	create();
	connected();
	inject("poll", EIO);
	settle();
	EXPECT(elapse(), 1);
	assert(net->recover_wq->queued != NULL);
	ifconfig(false);
	settle();
	assert(!RUNNING() && net->restarts == 0);
	destroy();
}

static void
quiet_holds(void)
{
	create();
	connected();
	inject("poll", EIO);
	settle();
	/* Radar or channel switch: the driver must stay off the air. */
	mutex_enter(net->lock);
	net->tx_quiet = 1;
	mutex_exit(net->lock);
	(void)elapse();
	settle();
	assert(!RUNNING() && net->restarts == 0 &&
	    !net->recover_timer.pending);
	destroy();
}

static void
detach_cancels(void)
{
	/* armed, queued work, and due work */
	unsigned stage;

	for (stage = 0; stage < 3; stage++) {
		create();
		connected();
		inject("poll", EIO);
		if (stage > 0)
			settle();
		if (stage > 1)
			(void)elapse();
		destroy();
		assert(nnodes == 0);
		assert(!workqueues[0].alive && workqueues[0].queued == NULL);
	}
}

/* Random order of every event, then the link must still come back. */
static void
storm(unsigned seed)
{
	static const char *const ops[] = { "poll", "tx", "control", "state",
	    "reopen", "transport" };
	unsigned i, n, before;

	srand(seed);
	create();
	connected();
	for (i = 0; i < 4000; i++) {
		before = net->restarts;
		switch (rand() % 9) {
		case 0:
			inject(ops[rand() % __arraycount(ops)], EIO);
			break;
		case 1:
			ifconfig(rand() % 4 != 0);
			break;
		case 2:
			(void)elapse();
			break;
		case 3:
			start_error = rand() % 3 == 0 ? ETIMEDOUT : 0;
			break;
		case 4:
			owner();
			break;
		case 5:
			if (RUNNING() && net->async_fault == 0 &&
			    !net->stop_pending &&
			    !net->control_pending_valid)
				associate();
			break;
		case 8:
			/* The hook runs for an associated station only. */
			if (RUNNING() && !net->tx_quiet)
				announce(rand() % 2 == 0);
			break;
		default:
			if (net->recover_wq->queued != NULL) {
				struct work *wk = net->recover_wq->queued;
				bool up = UP();

				net->recover_wq->queued = NULL;
				net->recover_wq->func(wk,
				    net->recover_wq->arg);
				assert(up || net->restarts == before);
			}
			break;
		}
		assert(net->recover_delay <= RTW88_NET_RECOVER_MAX);
		assert(!net->recover_timer.pending ||
		    (net->recover_timer.ticks >= 1000 &&
		    net->recover_timer.ticks <= 60000));
		assert(!ifnet_locked && !child.locked);
	}
	start_error = 0;
	ifconfig(true);
	for (n = 0; n < 8 && !RUNNING(); n++) {
		settle();
		(void)elapse();
		settle();
	}
	NEED(RUNNING(), "no return after random events");
	destroy();
}

static void
quiet_listens_first(void)
{
	unsigned i;

	create();
	connected();
	announce(false);
	settle();
	NEED(strstr(last_line, "op quiet") != NULL, "op quiet");
	assert(node("quiet") == 1);
	NEED(returns(), "no return after Quiet");
	assert(node("quiet") == 0);
	/* No probe until a beacon can have been heard. */
	net->ic.ic_state = IEEE80211_S_SCAN;
	for (i = 0; i < RTW88_NET_PASSIVE_TICKS; i++) {
		assert(rtw88_net_scan_probe_admit(&net->ic) == EACCES);
		rtw88_net_scan(net);
	}
	assert(rtw88_net_scan_probe_admit(&net->ic) == 0);
	/* An association ends it earlier. */
	announce(false);
	settle();
	NEED(returns(), "no return after the second Quiet");
	assert(rtw88_net_scan_probe_admit(&net->ic) == EACCES);
	associate();
	settle();
	assert(rtw88_net_scan_probe_admit(&net->ic) == 0);
	destroy();
}

static void
repeated_announcements_slow_down(void)
{
	static const int want[] = { 1, 2, 4, 8 };
	unsigned i;

	create();
	connected();
	for (i = 0; i < __arraycount(want); i++) {
		announce(i % 2 == 0);
		settle();
		EXPECT(elapse(), want[i]);
		settle();
		assert(RUNNING());
		associate();
		settle();
	}
	now_s += RTW88_NET_QUIET_CALM + 1;
	announce(true);
	settle();
	EXPECT(elapse(), 1);
	settle();
	assert(RUNNING());
	destroy();
}

static void
other_bands_stay_quiet(void)
{
	create();
	connected();
	net->channel = 36;
	announce(false);
	settle();
	EXPECT(returns(), 0);
	assert(!net->recover_timer.pending);
	assert(node("quiet") == 1);
	NEED(strstr(last_line, "impossible") != NULL, "quiet line");
	ifconfig(false);
	settle();
	ifconfig(true);
	settle();
	EXPECT(returns(), 0);
	assert(node("quiet") == 1);
	destroy();
}

/* A cancelled request or a lowered interface asks for nothing. */
static void
cancel_is_not_a_fault(void)
{
	create();
	connected();
	state_error = ECANCELED;
	transition(IEEE80211_S_RUN);
	settle();
	assert(!net->recover_active && !net->recover_timer.pending &&
	    lines == 0 && net->faults == 0);
	destroy();
}

static void
hci_reports_both_latches(void)
{
	EXPECT(hci_status_model(false, 0), 0);
	EXPECT(hci_status_model(false, ETIMEDOUT), ETIMEDOUT);
	EXPECT(hci_status_model(true, 0), EIO);
}
#endif

int
main(void)
{
	unsigned failed = every_path_returns();

	failed += closed_paths_return();
	NEED(failed == 0, "not every closed interface returns");
#ifndef OLD_CODE
	quiet_listens_first();
	repeated_announcements_slow_down();
	other_bands_stay_quiet();
	cancel_is_not_a_fault();
	pauses_grow();
	lines_are_bounded();
	latched_is_reported_only();
	down_cancels();
	quiet_holds();
	detach_cancels();
	for (unsigned seed = 1; seed <= 40; seed++)
		storm(seed);
	hci_reports_both_latches();
#endif
	return 0;
}
