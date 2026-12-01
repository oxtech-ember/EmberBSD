/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the uses of the names in dist618/drm/i915 (i915_timer_util.[ch],
 * gt/intel_breadcrumbs.c, gt/intel_execlists_submission.c, i915_active.c, intel_wakeref.c,
 * i915_perf.c), the layer headers linux/tasklet.h, linux/irq_work.h, linux/timer.h and
 * i915drm618_compat.h, and the shared linux_irq_work.c of NetBSD (BSD) for the pattern of a softint
 * that drains a queue; the GPL original was not read.
 *
 * Deferred work of the Linux 6.18 sources:
 *
 *   - the expiry of a timer (drm618_timer_expires, drm618_timer_clear_expires): the member is in
 *     the structure of linux/timer.h;
 *   - the queues of variables (drm618_var_waitqueue): a fixed pool of wait queues, one picked by the
 *     address of the variable;
 *   - tasklets: one queue and one serial softint.  A softint runs on the CPU that scheduled it: different
 *     tasklets may run at the same time on different CPUs, as in Linux, one tasklet never does (TASKLET_STATE_RUN);
 *     the high priority queue is the same queue.  A disabled
 *     tasklet stays queued and is looked at again on the next tick, so tasklet_enable needs no
 *     wake-up;
 *   - irq_work_queue and irq_work_sync: a queue and a serial softint of their own; the flag word of
 *     the work says "pending" and "running";
 *   - ratelimit_state_get_miss;
 *   - kfree_rcu: the free after a grace period, by the kfree of the layer (the records of locks in
 *     the object are dropped then: drm618/include/linux/slab.h).
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/callout.h>
#include <sys/cpu.h>
#include <sys/intr.h>
#include <sys/kernel.h>
#include <sys/mutex.h>
#include <sys/queue.h>
#include <sys/systm.h>

#include <linux/bitops.h>
#include <linux/errno.h>
#include <linux/irq_work.h>
#include <linux/ratelimit.h>
#include <linux/rcupdate.h>
#include <linux/slab.h>
#include <linux/tasklet.h>
#include <linux/timer.h>
#include <linux/wait.h>

#include <drm618_deferred.h>
#include <drm618_refused.h>

/* declared in i915drm618_compat.h and i915drm618_dev.h for the sources of the driver */
unsigned long	drm618_timer_expires(const struct timer_list *);
void		drm618_timer_clear_expires(struct timer_list *);
wait_queue_head_t *drm618_var_waitqueue(void *);
int		ratelimit_state_get_miss(struct ratelimit_state *);

enum {
	IW_PENDING	= 1,	/* queued, the callback has not begun (the value of the shared queue) */
	IW_BUSY		= 2,	/* the callback is running */
};

#define	VARQ_BITS	6
static wait_queue_head_t varq[1 << VARQ_BITS];

static kmutex_t deferred_lock;			/* spin mutex: queued from interrupt handlers */
static struct tasklet_struct *tk_head, **tk_tailp = &tk_head;
static void *tk_sih;
static struct callout tk_retry;
static SIMPLEQ_HEAD(, irq_work) iw_todo = SIMPLEQ_HEAD_INITIALIZER(iw_todo);
static void *iw_sih;
static volatile unsigned deferred_up;

unsigned long
drm618_timer_expires(const struct timer_list *timer)
{

	return atomic_load_relaxed(&timer->expires);
}

void
drm618_timer_clear_expires(struct timer_list *timer)
{

	atomic_store_relaxed(&timer->expires, 0);
}

wait_queue_head_t *
drm618_var_waitqueue(void *var)
{
	uint64_t h = (uint64_t)(uintptr_t)var * 0x9e3779b97f4a7c15ULL;

	return &varq[h >> (64 - VARQ_BITS)];
}

int
ratelimit_state_get_miss(struct ratelimit_state *rs)
{

	/* the shared rate limit keeps a flag, not a count: 0 or 1 */
	return atomic_load_relaxed(&rs->missed);
}

/* A call before the module has set up: say so once, do nothing. */
static bool
deferred_ready(const char *fn)
{
	static volatile unsigned said;

	if (atomic_load_acquire(&deferred_up) != 0)
		return true;
	if (atomic_swap_uint(&said, 1) == 0)
		printf("drm618: %s called before the core module is initialised, ignored\n", fn);
	return false;
}

/* softint_schedule needs preemption disabled (it uses the CPU it runs on) unless it is called from an interrupt */
static void
deferred_kick(void *sih)
{

	kpreempt_disable();
	softint_schedule(sih);
	kpreempt_enable();
}

/* a wait of a tick in thread context, a short delay where sleeping is not allowed */
static void
deferred_pause(void)
{

	if (cpu_intr_p() || cpu_softintr_p())
		delay(100);
	else
		(void)kpause("lnxdefer", false, 1, NULL);
}

/*
 * Tasklets.
 */

/* the tasklet is on the list when TASKLET_STATE_SCHED is set */
static void
tasklet_enqueue(struct tasklet_struct *t)
{

	t->next = NULL;
	mutex_spin_enter(&deferred_lock);
	*tk_tailp = t;
	tk_tailp = &t->next;
	mutex_spin_exit(&deferred_lock);
}

static void
tasklet_softint(void *cookie __unused)
{
	struct tasklet_struct *list, *t, *next;
	bool again = false;

	mutex_spin_enter(&deferred_lock);
	list = tk_head;
	tk_head = NULL;
	tk_tailp = &tk_head;
	mutex_spin_exit(&deferred_lock);

	for (t = list; t != NULL; t = next) {
		next = t->next;		/* the callback may queue the tasklet again */
		if (!tasklet_trylock(t)) {
			tasklet_enqueue(t);
			again = true;
			continue;
		}
		if (atomic_read(&t->count) != 0) {
			/* disabled: it keeps its place in the queue */
			tasklet_unlock(t);
			tasklet_enqueue(t);
			again = true;
			continue;
		}
		clear_bit(TASKLET_STATE_SCHED, &t->state);
		if (t->use_callback)
			(*t->callback)(t);
		else
			(*t->func)(t->data);
		tasklet_unlock(t);
	}
	if (again)
		callout_schedule(&tk_retry, 1);
}

static void
tasklet_retry(void *cookie __unused)
{

	deferred_kick(tk_sih);
}

void
drm618_tasklet_setup(struct tasklet_struct *t, void (*callback)(struct tasklet_struct *))
{

	t->next = NULL;
	t->state = 0;
	atomic_set(&t->count, 0);
	t->use_callback = true;
	t->callback = callback;
	t->data = 0;
}

void
drm618_tasklet_init(struct tasklet_struct *t, void (*func)(unsigned long), unsigned long data)
{

	t->next = NULL;
	t->state = 0;
	atomic_set(&t->count, 0);
	t->use_callback = false;
	t->func = func;
	t->data = data;
}

void
drm618_tasklet_schedule(struct tasklet_struct *t)
{

	if (!deferred_ready(__func__))
		return;
	if (test_and_set_bit(TASKLET_STATE_SCHED, &t->state))
		return;
	tasklet_enqueue(t);
	deferred_kick(tk_sih);
}

void
drm618_tasklet_hi_schedule(struct tasklet_struct *t)
{

	drm618_tasklet_schedule(t);
}

void
drm618_tasklet_kill(struct tasklet_struct *t)
{
	unsigned waited = 0;
	bool said = false;

	while (test_bit(TASKLET_STATE_SCHED, &t->state) ||
	    test_bit(TASKLET_STATE_RUN, &t->state)) {
		deferred_pause();
		if (!said && ++waited > 10 * (unsigned)hz) {
			printf("drm618: tasklet_kill waits for a tasklet that is disabled or does not return\n");
			said = true;
		}
	}
}

void
drm618_tasklet_disable(struct tasklet_struct *t)
{

	atomic_inc(&t->count);
	/* a callback that is running ends: it is not a sleeping wait, the caller may hold a spin lock */
	while (test_bit(TASKLET_STATE_RUN, &t->state))
		delay(1);
}

/*
 * irq_work.
 */

static void
irq_work_softint(void *cookie __unused)
{
	SIMPLEQ_HEAD(, irq_work) todo = SIMPLEQ_HEAD_INITIALIZER(todo);
	struct irq_work *iw, *next;
	unsigned old;

	mutex_spin_enter(&deferred_lock);
	SIMPLEQ_CONCAT(&todo, &iw_todo);
	mutex_spin_exit(&deferred_lock);

	SIMPLEQ_FOREACH_SAFE(iw, &todo, iw_entry, next) {
		do {
			old = atomic_load_relaxed(&iw->iw_flags);
		} while (atomic_cas_uint(&iw->iw_flags, old, (old & ~IW_PENDING) | IW_BUSY) != old);
		(*iw->func)(iw);
		/* the callback may have queued the work again: only the running state goes */
		membar_release();
		atomic_and_uint(&iw->iw_flags, ~IW_BUSY);
	}
}

bool
drm618_irq_work_queue(struct irq_work *iw)
{
	unsigned old;

	if (!deferred_ready(__func__))
		return false;
	do {
		old = atomic_load_relaxed(&iw->iw_flags);
		if ((old & IW_PENDING) != 0)
			return false;
	} while (atomic_cas_uint(&iw->iw_flags, old, old | IW_PENDING) != old);
	mutex_spin_enter(&deferred_lock);
	SIMPLEQ_INSERT_TAIL(&iw_todo, iw, iw_entry);
	mutex_spin_exit(&deferred_lock);
	deferred_kick(iw_sih);
	return true;
}

void
irq_work_sync(struct irq_work *iw)
{

	while ((atomic_load_acquire(&iw->iw_flags) & (IW_PENDING | IW_BUSY)) != 0)
		deferred_pause();
}

/*
 * Set up and tear down.
 */

int
drm618_deferred_init(void)
{
	unsigned i;

	mutex_init(&deferred_lock, MUTEX_DEFAULT, IPL_HIGH);
	for (i = 0; i < __arraycount(varq); i++)
		init_waitqueue_head(&varq[i]);
	tk_head = NULL;
	tk_tailp = &tk_head;
	SIMPLEQ_INIT(&iw_todo);
	callout_init(&tk_retry, CALLOUT_MPSAFE);
	callout_setfunc(&tk_retry, tasklet_retry, NULL);
	tk_sih = softint_establish(SOFTINT_SERIAL | SOFTINT_MPSAFE, tasklet_softint, NULL);
	iw_sih = softint_establish(SOFTINT_SERIAL | SOFTINT_MPSAFE, irq_work_softint, NULL);
	if (tk_sih == NULL || iw_sih == NULL) {
		if (tk_sih != NULL)
			softint_disestablish(tk_sih);
		if (iw_sih != NULL)
			softint_disestablish(iw_sih);
		callout_destroy(&tk_retry);
		for (i = 0; i < __arraycount(varq); i++)
			destroy_waitqueue_head(&varq[i]);
		mutex_destroy(&deferred_lock);
		return -ENOMEM;
	}
	atomic_store_release(&deferred_up, 1);
	return 0;
}

int
drm618_deferred_busy(void)
{
	struct tasklet_struct *t;
	int busy = 0;

	mutex_spin_enter(&deferred_lock);
	for (t = tk_head; t != NULL; t = t->next)
		if (atomic_read(&t->count) != 0)
			busy = EBUSY;
	mutex_spin_exit(&deferred_lock);
	return busy;
}

void
drm618_deferred_fini(void)
{
	unsigned i, waited = 0;
	bool busy, said = false;

	/* Nothing queues any more (the drivers are gone); let what is queued run. */
	atomic_store_release(&deferred_up, 0);
	for (;;) {
		mutex_spin_enter(&deferred_lock);
		busy = (tk_head != NULL) || !SIMPLEQ_EMPTY(&iw_todo);
		mutex_spin_exit(&deferred_lock);
		if (!busy)
			break;
		deferred_kick(tk_sih);
		deferred_kick(iw_sih);
		(void)kpause("lnxdrain", false, 1, NULL);
		if (!said && ++waited > 10 * (unsigned)hz) {
			printf("drm618: tasklets or works are still queued (a disabled tasklet?), waiting\n");
			said = true;
		}
	}
	callout_halt(&tk_retry, NULL);
	callout_destroy(&tk_retry);
	softint_disestablish(tk_sih);
	softint_disestablish(iw_sih);
	for (i = 0; i < __arraycount(varq); i++)
		destroy_waitqueue_head(&varq[i]);
	mutex_destroy(&deferred_lock);
}

/* ---- kfree_rcu -------------------------------------------------------------------- */

/*
 * The shared layer frees such an object with its own kfree, which knows nothing of lock records.
 * The object is queued here as an ordinary RCU callback that frees it with the kfree of this
 * layer; the callback gets the node, not the object, so the node holds the pointer (the head in
 * the object cannot hold both the callback and the pointer).  When the module goes the callbacks must have run
 * (drm618_kfree_rcu_wait: rcu_barrier), because they are code of this module.  When there is no memory for
 * the node the object goes through the shared deferred free (the callback of the shared layer), after its lock
 * records are dropped.
 */
struct kfree_rcu_node {
	struct rcu_head	kn_head;
	void		*kn_obj;
};

/* the deferred frees that are queued with a node of this layer: the callback is code of this module */
volatile unsigned drm618_kfree_rcu_pending;

static void
kfree_rcu_free(struct rcu_head *head)
{
	struct kfree_rcu_node *kn = container_of(head, struct kfree_rcu_node, kn_head);

	kfree(kn->kn_obj);
	kmem_intr_free(kn, sizeof(*kn));
	atomic_dec_uint(&drm618_kfree_rcu_pending);
}

/* the free of an object when there is no memory for a node (a function of its own so that a check can run it) */
void
drm618_kfree_rcu_nonode(struct rcu_head *head, void *obj)
{

	struct linux_malloc *lm = (struct linux_malloc *)obj - 1;

	/*
	 * The shared deferred free stops a kernel with LOCKDEBUG at memory that holds lock records, so the records go first
	 * (as kfree does): the object has been given up, nothing is to use its locks any more.  The callback is code of the
	 * shared layer, which stays loaded.
	 */
	lockdebug_mem_forget(__func__, __LINE__, lm, sizeof(*lm) + lm->lm_size);
	_kfree_rcu(head, obj);
}

/* before the module goes: the callbacks that are queued are code of this module */
void
drm618_kfree_rcu_wait(void)
{
	unsigned n = drm618_kfree_rcu_pending;

	/* the callbacks that are queued with a node run code of this module: they must have run before it goes */
	rcu_barrier();
	if (n != 0)
		printf("drmkms618: %u deferred frees were queued, waited for them\n", n);
	KASSERTMSG(drm618_kfree_rcu_pending == 0, "deferred frees left: %u", drm618_kfree_rcu_pending);
}

void
drm618_kfree_rcu(struct rcu_head *head, void *obj)
{
	struct kfree_rcu_node *kn;

	if (obj == NULL)
		return;
	/* not kmem_alloc: callers include the callback of an irq_work, which runs in a softint (i915_sw_fence.c) */
	kn = kmem_intr_alloc(sizeof(*kn), KM_NOSLEEP);
	if (kn == NULL) {
		DRM618_NOTE("no memory for the node of a deferred free: the shared deferred free is used");
		drm618_kfree_rcu_nonode(head, obj);
		return;
	}
	kn->kn_obj = obj;
	atomic_inc_uint(&drm618_kfree_rcu_pending);
	call_rcu(&kn->kn_head, kfree_rcu_free);
}
