/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the uses of the tested names in the MIT files of dist618/drm/i915, the
 * documented behaviour of the Linux interfaces, and the layer headers under test; the GPL original was not read.
 *
 * Kernel-side checks of the parts of the Linux layer that the second batch of
 * i915 files of Linux 6.18 needs and that have behaviour of their own: the
 * sleeping protocol with wait queue entries (prepare_to_wait, finish_wait,
 * schedule, wait on a variable), 64 bit compare and swap, castable_to_type
 * with the layer pgoff_t.  Run inside drmkms618_test after drm2-i915-layer.c.
 */

#include <sys/cdefs.h>
#include <sys/atomic.h>
#include <sys/callout.h>
#include <sys/intr.h>
#include <sys/param.h>
#include <sys/kernel.h>
#include <sys/kthread.h>
#include <sys/systm.h>

#include <asm/cpufeature.h>
#include <linux/dmi.h>
#include <linux/hdmi.h>
#include <linux/interrupt.h>
#include <linux/overflow.h>
#include <drm/drm_mipi_dsi.h>
#include <linux/ioport.h>
#include <linux/pci.h>
#include <linux/irq_work.h>
#include <linux/ratelimit.h>
#include <linux/tasklet.h>
#include <linux/timer.h>
#include <linux/shmem_fs.h>
#include <linux/slab.h>
#include <linux/xarray.h>
#include <linux/shrinker.h>
#include <linux/vmalloc.h>
#include <linux/fs_context.h>
#include <drm/ttm/ttm_bo.h>
#include <drm618_refused.h>
#include <drm618_deferred.h>
#include <drm618_pci.h>
#include <drm618_dma.h>
#include <drm/display/drm_hdcp_helper.h>
#include <drm618_kdev.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/mei_aux.h>
#include <linux/vgaarb.h>
#include <linux/pm_qos.h>
#include <drm618_fwpath.h>
#include <linux/firmware.h>
#include <drm/intel/i915_drm.h>
#include <sys/device.h>
#include <linux/io-mapping.h>
#include <uvm/uvm_extern.h>
#include <linux/sched.h>
#include <linux/wait.h>
#include <linux/workqueue.h>

#include <i915drm618_compat.h>
#include <i915drm618_dev.h>

/* a Linux interrupt handler takes the number and the cookie */
static unsigned long t_cnt(struct shrinker *s __unused, struct shrink_control *c __unused) { return 0; }
static int t_pset(const char *v __unused, const struct kernel_param *kp __unused) { return 0; }
static int t_pget(char *b __unused, const struct kernel_param *kp __unused) { return 0; }
static const struct kernel_param_ops t_pops = { .set = t_pset, .get = t_pget };
module_param_cb_unsafe(t618, &t_pops, NULL, 0600);
static_assert(__builtin_types_compatible_p(irq_handler_t, irqreturn_t (*)(int, void *)));

static int t_run, t_fail;

#define	CHECK(cond)	do {						\
	t_run++;							\
	if (!(cond)) {							\
		t_fail++;						\
		printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);	\
	}								\
} while (0)

/* the wait on a variable of the tests uses a queue of its own */
static wait_queue_head_t t_vq;
#undef	__var_waitqueue
#define	__var_waitqueue(var)	(&t_vq)

static wait_queue_head_t t_q;
static volatile int t_up, t_flag, t_done;
static volatile long t_left;
static int t_var;
static volatile long t_vret;

/* a kernel thread that waits for t_flag the way Linux does: prepare_to_wait, test, schedule */
static void
t_waiter(void *cookie __unused)
{
	DEFINE_WAIT(w);

	t_up = 1;
	for (;;) {
		prepare_to_wait(&t_q, &w, TASK_UNINTERRUPTIBLE);
		if (t_flag)
			break;
		t_left = schedule_timeout(10 * hz);
	}
	finish_wait(&t_q, &w);
	t_done = 1;
	kthread_exit(0);
}

/* the same with ___wait_var_event on t_var */
static void
t_var_waiter(void *cookie __unused)
{

	t_up = 1;
	t_vret = ___wait_var_event(&t_var, t_var != 0, TASK_UNINTERRUPTIBLE, 0, 0,
	    t_left = schedule_timeout(10 * hz));
	t_done = 1;
	kthread_exit(0);
}

static int
t_start(void (*fn)(void *), const char *name, struct lwp **lp)
{

	t_up = t_flag = t_done = 0;
	t_left = 0;
	if (kthread_create(PRI_NONE, KTHREAD_MPSAFE | KTHREAD_MUSTJOIN, NULL,
	    fn, NULL, lp, "%s", name) != 0)
		return -1;
	while (!t_up)
		kpause("t618w", false, 1, NULL);
	kpause("t618w", false, hz / 20 + 1, NULL);	/* let it get to the sleep */
	return 0;
}


/* wake the waiters of t_q from other contexts: under a spin lock of the layer, from a softint, from a callout */
static spinlock_t t_wsl;
static void *t_sih;
static struct callout t_co;

static void
t_softint(void *cookie __unused)
{

	t_flag = 1;
	wake_up(&t_q);
}

static void
t_timer_noop(struct timer_list *t __unused)
{
}

static void
t_callout(void *cookie __unused)
{

	t_flag = 1;
	wake_up_all(&t_q);
}

/* eight waiters of the same queue, many rounds: a wake-up that is lost makes a waiter sleep the full time */
#define	T_NW	8
static volatile int t_stop, t_ready[T_NW], t_woken[T_NW];

static void
t_racer(void *cookie)
{
	const int me = (int)(uintptr_t)cookie - 1;	/* the argument is the index plus one: kthread_create passes the lwp for a null argument */
	DEFINE_WAIT(w);
	long left = 0;

	t_ready[me] = 1;
	for (;;) {
		prepare_to_wait(&t_q, &w, TASK_UNINTERRUPTIBLE);
		if (t_flag || t_stop)
			break;
		left = schedule_timeout(3 * hz);
		if (left == 0)
			break;		/* slept the whole time: the wake-up was lost */
	}
	finish_wait(&t_q, &w);
	t_woken[me] = (left == 0 && !t_flag && !t_stop) ? -1 : 1;
	kthread_exit(0);
}

/* ---- deferred work: timers with an expiry, tasklets, irq_work, queues of variables, the ratelimit miss ---- */

/* wait up to N ticks for a condition that another context makes true */
#define	T_WAIT(cond, ticks)	do {					\
	int t_w_left = (ticks);						\
	while (!(cond) && t_w_left-- > 0)				\
		kpause("t618w", false, 1, NULL);			\
} while (0)

static volatile unsigned t_tm_runs;

static void
t_tm_fn(struct timer_list *t __unused)
{

	atomic_inc_uint(&t_tm_runs);
}

static volatile unsigned t_tk_runs, t_tk_soft, t_tk_started, t_tk_finished;
static volatile unsigned long t_tk_data;
static volatile int t_tk_again_left;

static void
t_tk_cb(struct tasklet_struct *t __unused)
{

	atomic_inc_uint(&t_tk_runs);
	if (cpu_softintr_p())
		atomic_inc_uint(&t_tk_soft);
}

static void
t_tk_data_fn(unsigned long d)
{

	t_tk_data = d;
	atomic_inc_uint(&t_tk_runs);
}

/* a tasklet that is still running when the caller of kill or disable arrives */
static void
t_tk_slow(struct tasklet_struct *t __unused)
{

	t_tk_started = 1;
	delay(50000);
	t_tk_finished = 1;
}

static void
t_tk_again(struct tasklet_struct *t)
{

	atomic_inc_uint(&t_tk_runs);
	if (t_tk_again_left-- > 0)
		tasklet_schedule(t);
}

static struct irq_work t_iw;
static volatile unsigned t_iw_runs, t_iw_started, t_iw_finished;
static volatile int t_iw_again_left;

static void
t_iw_fn(struct irq_work *iw)
{

	t_iw_started = 1;
	delay(50000);
	atomic_inc_uint(&t_iw_runs);
	if (t_iw_again_left-- > 0)
		irq_work_queue(iw);
	t_iw_finished = 1;
}

static int t_pv;

static void
t_pool_waiter(void *cookie __unused)
{

	t_up = 1;
	t_vret = wait_var_event_timeout(&t_pv, t_pv != 0, 10 * hz);
	t_done = 1;
	kthread_exit(0);
}

static void
t_deferred(void)
{
	struct timer_list tm;
	struct tasklet_struct tk;
	struct ratelimit_state rs;
	struct lwp *l;
	unsigned long then;
	unsigned start;
	int k;

	/* a timer: the expiry is "armed and not cancelled": set by mod_timer, kept when the timer has fired */
	timer_setup(&tm, t_tm_fn, 0);
	CHECK(drm618_timer_expires(&tm) == 0 && !timer_pending(&tm));
	t_tm_runs = 0;
	then = jiffies + 3;
	mod_timer(&tm, then);
	CHECK(drm618_timer_expires(&tm) == then && timer_pending(&tm));
	T_WAIT(t_tm_runs == 1, hz);
	CHECK(t_tm_runs == 1 && !timer_pending(&tm));
	CHECK(drm618_timer_expires(&tm) == then);	/* "expired": armed and no longer pending */
	drm618_timer_clear_expires(&tm);
	CHECK(drm618_timer_expires(&tm) == 0);
	/* del_timer stops a timer but keeps the mark; clearing zeroes it */
	mod_timer(&tm, jiffies + 1000);
	CHECK(timer_pending(&tm) && drm618_timer_expires(&tm) != 0);
	CHECK(del_timer(&tm) == 1 && !timer_pending(&tm));
	CHECK(drm618_timer_expires(&tm) != 0 && t_tm_runs == 1);
	drm618_timer_clear_expires(&tm);
	CHECK(drm618_timer_expires(&tm) == 0);
	/* an expiry of zero is the mark of a cancelled timer: a timer set for tick 0 is not one */
	mod_timer(&tm, 0);
	CHECK(drm618_timer_expires(&tm) != 0);
	T_WAIT(t_tm_runs == 2, hz);
	CHECK(t_tm_runs == 2 && !timer_pending(&tm));
	/* timer_setup starts over, mod_timer_pinned marks too */
	timer_setup(&tm, t_tm_fn, 0);
	CHECK(drm618_timer_expires(&tm) == 0);
	mod_timer_pinned(&tm, jiffies + 1000);
	CHECK(drm618_timer_expires(&tm) != 0);
	del_timer_sync(&tm);

	/* the queue of a variable: one queue per address, the addresses spread over several */
	{
		static int a, arr[256];
		wait_queue_head_t *q = drm618_var_waitqueue(&a);
		wait_queue_head_t *seen[256];
		int n = 0, j;

		CHECK(q != NULL && drm618_var_waitqueue(&a) == q);
		for (k = 0; k < 256; k++) {
			wait_queue_head_t *x = drm618_var_waitqueue(&arr[k]);

			for (j = 0; j < n; j++)
				if (seen[j] == x)
					break;
			if (j == n)
				seen[n++] = x;
		}
		CHECK(n >= 8);
	}
	/* a sleeper on a variable is woken by wake_up_var */
	t_pv = 0;
	CHECK(t_start(t_pool_waiter, "t618p", &l) == 0);
	t_pv = 1;
	start = getticks();
	wake_up_var(&t_pv);
	kthread_join(l);
	CHECK(t_done == 1 && t_vret > 8 * hz && getticks() - start < (unsigned)hz);

	/* tasklets: run from a softint, once for two schedules, not while disabled */
	tasklet_setup(&tk, t_tk_cb);
	CHECK(tk.state == 0 && atomic_read(&tk.count) == 0 && tk.use_callback);
	t_tk_runs = t_tk_soft = 0;
	tasklet_schedule(&tk);
	T_WAIT(t_tk_runs >= 1, hz);
	kpause("t618w", false, hz / 20 + 1, NULL);
	CHECK(t_tk_runs == 1 && t_tk_soft == 1);
	CHECK(!test_bit(TASKLET_STATE_SCHED, &tk.state) && !test_bit(TASKLET_STATE_RUN, &tk.state));
	tasklet_disable(&tk);
	CHECK(atomic_read(&tk.count) == 1);
	tasklet_schedule(&tk);
	tasklet_schedule(&tk);
	tasklet_hi_schedule(&tk);
	kpause("t618w", false, hz / 20 + 1, NULL);
	CHECK(t_tk_runs == 1 && test_bit(TASKLET_STATE_SCHED, &tk.state));
	tasklet_enable(&tk);
	T_WAIT(t_tk_runs >= 2, hz);
	kpause("t618w", false, hz / 20 + 1, NULL);
	CHECK(t_tk_runs == 2);					/* three schedules, one run */
	tasklet_kill(&tk);					/* nothing scheduled: returns */
	tasklet_hi_schedule(&tk);
	T_WAIT(t_tk_runs >= 3, hz);
	CHECK(t_tk_runs == 3);
	tasklet_kill(&tk);
	/* the old style setup passes the data */
	tasklet_init(&tk, t_tk_data_fn, 0x1234);
	t_tk_runs = 0;
	tasklet_schedule(&tk);
	T_WAIT(t_tk_runs >= 1, hz);
	CHECK(t_tk_runs == 1 && t_tk_data == 0x1234 && !tk.use_callback);
	tasklet_kill(&tk);
	/* a tasklet that schedules itself runs again */
	tasklet_setup(&tk, t_tk_again);
	t_tk_runs = 0;
	t_tk_again_left = 2;
	tasklet_schedule(&tk);
	T_WAIT(t_tk_runs >= 3, hz);
	kpause("t618w", false, hz / 20 + 1, NULL);
	CHECK(t_tk_runs == 3);
	tasklet_kill(&tk);
	/* kill waits for a tasklet that is running; so does disable */
	tasklet_setup(&tk, t_tk_slow);
	t_tk_started = t_tk_finished = 0;
	tasklet_schedule(&tk);
	T_WAIT(t_tk_started, hz);
	CHECK(t_tk_started == 1);
	tasklet_kill(&tk);
	CHECK(t_tk_finished == 1 && !test_bit(TASKLET_STATE_SCHED, &tk.state));
	t_tk_started = t_tk_finished = 0;
	tasklet_schedule(&tk);
	T_WAIT(t_tk_started, hz);
	CHECK(t_tk_started == 1);
	tasklet_disable(&tk);
	CHECK(t_tk_finished == 1 && atomic_read(&tk.count) == 1);
	tasklet_enable(&tk);
	tasklet_kill(&tk);

	/* a tasklet that is queued and disabled holds the core module: unloading is refused until it has run */
	tasklet_setup(&tk, t_tk_cb);
	t_tk_runs = 0;
	CHECK(drm618_deferred_busy() == 0);
	tasklet_disable(&tk);
	tasklet_schedule(&tk);
	kpause("t618w", false, 3, NULL);
	CHECK(t_tk_runs == 0 && drm618_deferred_busy() == EBUSY);
	tasklet_enable(&tk);
	T_WAIT(t_tk_runs >= 1, hz);
	kpause("t618w", false, 3, NULL);
	CHECK(t_tk_runs == 1 && drm618_deferred_busy() == 0);
	tasklet_kill(&tk);

	/* irq_work_sync waits for a callback that is running, and for one that the callback queued */
	init_irq_work(&t_iw, t_iw_fn);
	t_iw_runs = t_iw_started = t_iw_finished = 0;
	t_iw_again_left = 0;
	irq_work_sync(&t_iw);					/* idle: returns at once */
	CHECK(irq_work_queue(&t_iw));
	CHECK(!irq_work_queue(&t_iw) || t_iw_started);		/* still pending: refused (unless it has begun) */
	T_WAIT(t_iw_started, hz);
	CHECK(t_iw_started == 1);
	irq_work_sync(&t_iw);
	CHECK(t_iw_finished == 1 && t_iw_runs >= 1);
	t_iw_runs = t_iw_started = t_iw_finished = 0;
	t_iw_again_left = 1;
	CHECK(irq_work_queue(&t_iw));
	T_WAIT(t_iw_started, hz);
	irq_work_sync(&t_iw);
	CHECK(t_iw_runs == 2 && t_iw_finished == 1);

	/* the miss count of a rate limit: none, then a refusal is seen */
	ratelimit_state_init(&rs, hz, 1);
	CHECK(ratelimit_state_get_miss(&rs) == 0);
	CHECK(__ratelimit(&rs));
	CHECK(!__ratelimit(&rs));
	CHECK(ratelimit_state_get_miss(&rs) != 0);
}

/* ---- memory: pages of an order, a page as an address, the page of a frame, vmap_pfn, the FPU, shrinkers ---- */

static unsigned long t_sh_last_scan;
static volatile unsigned t_sh_counts, t_sh_scans;

static unsigned long
t_sh_count(struct shrinker *s, struct shrink_control *sc __unused)
{

	t_sh_counts++;
	return (unsigned long)(uintptr_t)s->private_data;
}

static unsigned long
t_sh_scan(struct shrinker *s __unused, struct shrink_control *sc)
{

	t_sh_scans++;
	t_sh_last_scan = sc->nr_to_scan;
	return sc->nr_to_scan;
}

static unsigned long
t_sh_stop(struct shrinker *s __unused, struct shrink_control *sc __unused)
{

	t_sh_scans++;
	return SHRINK_STOP;
}

/* a copy with SSE registers, inside the section of the kernel FPU */
static void
t_sse_copy(void *dst, const void *src, size_t len)
{
	size_t i;

	kernel_fpu_begin();
	for (i = 0; i + 16 <= len; i += 16)
		__asm volatile("movdqu (%0), %%xmm0\n\tmovdqu %%xmm0, (%1)"
		    :: "r" ((const char *)src + i), "r" ((char *)dst + i) : "memory");
	kernel_fpu_end();
}

static void
t_xmm0(uint8_t *out, int set)
{
	static const uint8_t pat[16] = { 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa,
	    0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa };

	kernel_fpu_begin();
	__asm volatile("movdqu %%xmm0, (%0)" :: "r" (out) : "memory");
	if (set)
		__asm volatile("movdqu (%0), %%xmm0" :: "r" (pat) : "memory", "xmm0");
	kernel_fpu_end();
}

static void
t_memory(void)
{
	unsigned o, k, cyc;
	int before, after;
	struct page *pg, *pa, *pb;
	unsigned long addr;
	unsigned long pfns[2];
	uint8_t x0[16], z[16];
	uint8_t *buf1, *buf2;

	/* blocks of 2^order pages: contiguous, aligned to their size, usable as a whole */
	for (o = 0; o <= 4; o++) {
		size_t size = (size_t)PAGE_SIZE << o;
		uint8_t *va;
		bool ok = true;

		pg = alloc_pages(GFP_KERNEL, o);
		CHECK(pg != NULL);
		if (pg == NULL)
			continue;
		CHECK((page_to_phys(pg) & (size - 1)) == 0);
		va = page_address(pg);
		memset(va, 0xa5, size);
		for (k = 0; k < (1u << o); k++) {
			struct page *n = drm618_nth_page(pg, k);

			if (page_to_phys(n) != page_to_phys(pg) + (paddr_t)k * PAGE_SIZE ||
			    page_address(n) != (void *)(va + (size_t)k * PAGE_SIZE) ||
			    ((uint8_t *)page_address(n))[7] != 0xa5)
				ok = false;
		}
		CHECK(ok);
		__free_pages(pg, o);
	}
	/* below 4 GiB on request, zeroed on request */
	pg = alloc_pages(GFP_KERNEL | __GFP_DMA32, 2);
	CHECK(pg != NULL && page_to_phys(pg) + 4 * PAGE_SIZE <= 0x100000000ULL);
	if (pg != NULL) {
		memset(page_address(pg), 0xff, 4 * PAGE_SIZE);
		__free_pages(pg, 2);
	}
	pg = alloc_pages(GFP_KERNEL | __GFP_ZERO, 2);
	CHECK(pg != NULL);
	if (pg != NULL) {
		const uint8_t *va = page_address(pg);

		for (k = 0; k < 4 * PAGE_SIZE && va[k] == 0; k++)
			;
		CHECK(k == 4 * PAGE_SIZE);
		__free_pages(pg, 2);
	}
	/* a block that cannot exist: no page, no panic */
	CHECK(alloc_pages(GFP_KERNEL | __GFP_NORETRY, 40 - PAGE_SHIFT) == NULL);
	/* the pages go back */
	before = uvm_availmem(false);
	for (cyc = 0; cyc < 200; cyc++) {
		pg = alloc_pages(GFP_KERNEL, 3);
		if (pg == NULL)
			break;
		__free_pages(pg, 3);
	}
	after = uvm_availmem(false);
	CHECK(cyc == 200 && before - after < 64);

	/* a page as an address */
	addr = __get_free_page(GFP_KERNEL | __GFP_ZERO);
	CHECK(addr != 0 && (addr & (PAGE_SIZE - 1)) == 0);
	if (addr != 0) {
		for (k = 0; k < PAGE_SIZE && ((uint8_t *)addr)[k] == 0; k++)
			;
		CHECK(k == PAGE_SIZE);
		memset((void *)addr, 0x5a, PAGE_SIZE);
		free_page(addr);
	}
	free_page(0);

	/* the page of a frame number: the page that has it, none for a frame that is no memory */
	pg = alloc_page(GFP_KERNEL);
	CHECK(pg != NULL);
	if (pg != NULL) {
		CHECK(pfn_to_page(page_to_phys(pg) >> PAGE_SHIFT) == pg);
		__free_page(pg);
	}
	CHECK(pfn_to_page(0xfee00) == NULL);		/* the local APIC page of the CPU */

	/* vmap_pfn: frames of memory that are not neighbours, mapped as one range */
	pa = alloc_page(GFP_KERNEL | __GFP_ZERO);
	pb = alloc_page(GFP_KERNEL | __GFP_ZERO);
	CHECK(pa != NULL && pb != NULL);
	if (pa != NULL && pb != NULL) {
		uint8_t *v;

		pfns[0] = page_to_phys(pa) >> PAGE_SHIFT;
		pfns[1] = page_to_phys(pb) >> PAGE_SHIFT;
		v = vmap_pfn(pfns, 2, PAGE_KERNEL_IO | PMAP_WRITE_BACK);
		CHECK(v != NULL);
		if (v != NULL) {
			v[5] = 0x11;
			v[PAGE_SIZE + 9] = 0x22;
			CHECK(((uint8_t *)page_address(pa))[5] == 0x11 && ((uint8_t *)page_address(pb))[9] == 0x22);
			((uint8_t *)page_address(pb))[100] = 0x33;
			CHECK(v[PAGE_SIZE + 100] == 0x33);
			vunmap(v);
		}
		v = vmap_pfn(pfns, 2, pgprot_writecombine(PAGE_KERNEL_IO));
		CHECK(v != NULL);
		if (v != NULL) {
			v[0] = 0x44;
			v[PAGE_SIZE] = 0x55;
			CHECK(v[0] == 0x44 && v[PAGE_SIZE] == 0x55);
			vunmap(v);
		}
	}
	if (pa != NULL)
		__free_page(pa);
	if (pb != NULL)
		__free_page(pb);

	/* the FPU: SSE copies inside the section, the registers are clean at each entry */
	buf1 = kmalloc(PAGE_SIZE, GFP_KERNEL);
	buf2 = kmalloc(PAGE_SIZE, GFP_KERNEL);
	CHECK(buf1 != NULL && buf2 != NULL);
	if (buf1 != NULL && buf2 != NULL) {
		bool same = true;

		for (cyc = 0; cyc < 100; cyc++) {
			for (k = 0; k < PAGE_SIZE; k++)
				buf1[k] = (uint8_t)(k * 7 + cyc);
			memset(buf2, 0, PAGE_SIZE);
			t_sse_copy(buf2, buf1, PAGE_SIZE);
			if (memcmp(buf1, buf2, PAGE_SIZE) != 0)
				same = false;
		}
		CHECK(same);
	}
	kfree(buf1);
	kfree(buf2);
	memset(z, 0, sizeof(z));
	t_xmm0(x0, 1);
	CHECK(memcmp(x0, z, sizeof(z)) == 0);
	t_xmm0(x0, 0);					/* what the section before left in xmm0 is gone */
	CHECK(memcmp(x0, z, sizeof(z)) == 0);

	/* Check registration, the page budget, and synchronous removal. */
	{
		struct shrinker *s1 = shrinker_alloc(0, "t618-%d", 7);
		struct shrinker *s2 = shrinker_alloc(0, "t618-stop");
		struct shrinker *s3 = shrinker_alloc(0, "t618-unregistered");

		CHECK(s1 != NULL && s2 != NULL && s3 != NULL);
		CHECK(strcmp(s1->name, "t618-7") == 0 && !s1->registered);
		s1->count_objects = t_sh_count;
		s1->scan_objects = t_sh_scan;
		s1->private_data = (void *)(uintptr_t)10;
		s2->count_objects = t_sh_count;
		s2->scan_objects = t_sh_stop;
		s2->private_data = (void *)(uintptr_t)3;
		t_sh_counts = t_sh_scans = 0;
		(void)uvm_reclaim_run(100);
		CHECK(t_sh_counts == 0);		/* not registered: not asked */
		shrinker_register(s1);
		shrinker_register(s1);						/* twice: once on the list */
		CHECK(s1->registered);
		(void)uvm_reclaim_run(4);
		CHECK(t_sh_counts == 1 && t_sh_scans == 1);
		CHECK(t_sh_last_scan > 0 && t_sh_last_scan <= 4);
		(void)uvm_reclaim_run(100);
		CHECK(t_sh_last_scan <= 10);	/* what it counts, at most */
		shrinker_register(s2);
		t_sh_scans = 0;
		(void)uvm_reclaim_run(100);
		CHECK(t_sh_scans == 2);		/* SHRINK_STOP frees nothing */
		shrinker_free(s2);
		shrinker_free(s1);
		t_sh_counts = t_sh_scans = 0;
		(void)uvm_reclaim_run(100);
		CHECK(t_sh_counts == 0);		/* gone from the list */
		shrinker_free(s3);						/* never registered */
		shrinker_free(NULL);
	}
}

/* ---- the paths of rendering that this system does not have: refused, and said once ---- */

/* the first call answers as declared and writes one record, the second answers the same and writes none */
#define	T_REFUSED(call, want) do {					\
	unsigned r0_ = drm618_refusals();				\
	CHECK((call) == (want));					\
	CHECK(drm618_refusals() == r0_ + 1);				\
	CHECK((call) == (want));					\
	CHECK(drm618_refusals() == r0_ + 1);				\
} while (0)
#define	T_REFUSED_VOID(call) do {					\
	unsigned r0_ = drm618_refusals();				\
	(call);								\
	CHECK(drm618_refusals() == r0_ + 1);				\
	(call);								\
	CHECK(drm618_refusals() == r0_ + 1);				\
} while (0)

static void
t_refused(void)
{
	char dst[16], src[16];
	struct vm_fault vmf;
	struct vma_iterator vmi = { .mm = NULL, .addr = 0 };
	struct writeback_control *wbc = NULL;
	int werr = 0;
	unsigned r0;

	memset(&vmf, 0, sizeof(vmf));
	drm618_refusals_reset();

	/* user memory in atomic context: nothing is copied, the whole length is left */
	T_REFUSED(__copy_from_user_inatomic(dst, src, 16), 16);
	T_REFUSED(__copy_to_user_inatomic(dst, src, 8), 8);
	T_REFUSED(copy_from_user_inatomic_nontemporal(dst, src, 4), 4);
	T_REFUSED(user_write_access_begin(src, 16), false);
	r0 = drm618_refusals();
	user_write_access_end();				/* nothing was begun: nothing to say */
	CHECK(drm618_refusals() == r0);
	T_REFUSED_VOID(pagefault_disable());
	pagefault_enable();

	/* vmas of a process, files of a mapping: no answer, an error */
	T_REFUSED(vma_find(&vmi, 0), NULL);
	T_REFUSED(get_file_active(&(struct file *){ NULL }), NULL);
	T_REFUSED_VOID(vma_set_file(NULL, NULL));
	T_REFUSED(vfs_mmap(NULL, NULL), -EOPNOTSUPP);
	T_REFUSED(remap_io_mapping(NULL, 0, 0, PAGE_SIZE, NULL), -EOPNOTSUPP);
	T_REFUSED(remap_io_sg(NULL, 0, PAGE_SIZE, NULL, 0, 0), -EOPNOTSUPP);

	/* writing pages out: nothing to iterate, the error says why */
	T_REFUSED(writeback_iter(NULL, wbc, NULL, &werr), NULL);
	CHECK(werr == -EOPNOTSUPP);
	T_REFUSED(shmem_writeout(NULL, NULL, NULL), -EOPNOTSUPP);
	T_REFUSED(folio_mapped(NULL), true);			/* taken as mapped: not written out */
	T_REFUSED_VOID(folio_redirty_for_writepage(wbc, NULL));
	T_REFUSED(kernel_write(NULL, src, 16, NULL), -EOPNOTSUPP);

	/* a private tmpfs: none is mounted, unmounting nothing is fine, a mount that is not ours is refused */
	r0 = drm618_refusals();
	kern_unmount(NULL);
	CHECK(drm618_refusals() == r0);
	T_REFUSED_VOID(kern_unmount((struct vfsmount *)src));

	/* a restriction of the place of the pages cannot be kept: said once; no restriction, nothing said */
	{
		struct file *f = shmem_file_setup("t618g", PAGE_SIZE, 0);

		CHECK(!IS_ERR(f));
		if (!IS_ERR(f)) {
			r0 = drm618_refusals();
			mapping_set_gfp_mask(f->f_mapping, GFP_KERNEL);
			CHECK(drm618_refusals() == r0);
			mapping_set_gfp_mask(f->f_mapping, GFP_KERNEL | __GFP_DMA32);
			CHECK(drm618_refusals() == r0 + 1);
			mapping_set_gfp_mask(f->f_mapping, GFP_KERNEL | __GFP_DMA32);
			CHECK(drm618_refusals() == r0 + 1);
			fput(f);
		}
	}

	/* The TTM pager still refuses dummy pages and direct access. */
	T_REFUSED(ttm_bo_vm_dummy_page(&vmf, 0), VM_FAULT_SIGBUS);
	T_REFUSED(ttm_bo_vm_access(NULL, 0, dst, 8, 0), -EOPNOTSUPP);

	/* the records are reset by the test */
	drm618_refusals_reset();
	r0 = drm618_refusals();
	(void)__copy_from_user_inatomic(dst, src, 1);
	CHECK(drm618_refusals() == r0 + 1);

	/* the lock of the address space is the real one: a writer cannot have it while a reader holds it (a reader must not take it twice: LOCKDEBUG stops the kernel for that) */
	{
		struct vmspace *vm = curproc->p_vmspace;
		struct mm_struct *mm = current->mm;

		CHECK((struct mm_struct *)vm == mm);
		mmap_read_lock(mm);
		CHECK(!vm_map_lock_try(&vm->vm_map));
		mmap_read_unlock(mm);
		CHECK(vm_map_lock_try(&vm->vm_map));
		vm_map_unlock(&vm->vm_map);
	}

	/* shmem_truncate_range releases whole pages of a file and keeps the others */
	{
		struct file *f = shmem_file_setup("t618t", 4 * PAGE_SIZE, 0);
		struct page *p[4];
		unsigned i;

		CHECK(!IS_ERR(f));
		if (!IS_ERR(f)) {
			for (i = 0; i < 4; i++) {
				p[i] = shmem_read_mapping_page(f->f_mapping, i);
				if (IS_ERR(p[i])) {
					CHECK(0);
					break;
				}
				memset(page_address(p[i]), 0x30 + i, PAGE_SIZE);
				put_page(p[i]);			/* unwired: it may be released */
			}
			if (i == 4) {
				/* pages 1 and 2 only: the range of a middle, the end of page 2 is its last byte */
				shmem_truncate_range(file_inode(f), PAGE_SIZE, 3 * PAGE_SIZE - 1);
				p[0] = shmem_read_mapping_page(f->f_mapping, 0);
				p[1] = shmem_read_mapping_page(f->f_mapping, 1);
				p[2] = shmem_read_mapping_page(f->f_mapping, 2);
				p[3] = shmem_read_mapping_page(f->f_mapping, 3);
				CHECK(!IS_ERR(p[0]) && ((uint8_t *)page_address(p[0]))[17] == 0x30);
				CHECK(!IS_ERR(p[1]) && ((uint8_t *)page_address(p[1]))[17] == 0);
				CHECK(!IS_ERR(p[2]) && ((uint8_t *)page_address(p[2]))[17] == 0);
				CHECK(!IS_ERR(p[3]) && ((uint8_t *)page_address(p[3]))[17] == 0x33);
				for (i = 0; i < 4; i++)
					if (!IS_ERR(p[i]))
						put_page(p[i]);
				/* everything, as the driver purges an object */
				shmem_truncate_range(file_inode(f), 0, (loff_t)-1);
				p[0] = shmem_read_mapping_page(f->f_mapping, 0);
				p[3] = shmem_read_mapping_page(f->f_mapping, 3);
				CHECK(!IS_ERR(p[0]) && ((uint8_t *)page_address(p[0]))[17] == 0);
				CHECK(!IS_ERR(p[3]) && ((uint8_t *)page_address(p[3]))[17] == 0);
				if (!IS_ERR(p[0]))
					put_page(p[0]);
				if (!IS_ERR(p[3]))
					put_page(p[3]);
				/* a range that holds no whole page frees nothing */
				p[1] = shmem_read_mapping_page(f->f_mapping, 1);
				if (!IS_ERR(p[1])) {
					memset(page_address(p[1]), 0x77, PAGE_SIZE);
					put_page(p[1]);
					shmem_truncate_range(file_inode(f), PAGE_SIZE + 10, 2 * PAGE_SIZE - 20);
					p[1] = shmem_read_mapping_page(f->f_mapping, 1);
					CHECK(!IS_ERR(p[1]) && ((uint8_t *)page_address(p[1]))[17] == 0x77);
					if (!IS_ERR(p[1]))
						put_page(p[1]);
				}
			}
			fput(f);
		}
	}
}

/* ---- PCI: the registry of drivers, a BAR from RAM, enable and disable, io_mapping, the root port, claimed regions ---- */

static int t_pci_probe(struct pci_dev *p __unused, const struct pci_device_id *id __unused) { return 0; }
static void t_pci_remove(struct pci_dev *p __unused) { }

static int
t_pci_any(const struct pci_attach_args *pa __unused)
{

	return 1;
}

static void
t_pci(void)
{
	static const struct pci_device_id ids_i915[] = {
		{ .vendor = 0x8086, .device = 0x7d67, .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID,
		  .class = 0x030000, .class_mask = 0xff0000, .driver_data = 11 },
		{ 0 }
	};
	static const struct pci_device_id ids_none[] = { { 0 } };
	static struct pci_driver d1 = { .name = "t618a", .id_table = ids_i915, .probe = t_pci_probe, .remove = t_pci_remove };
	static struct pci_driver d2 = { .name = "t618b", .id_table = ids_none, .probe = t_pci_probe, .remove = t_pci_remove };
	static struct pci_driver d3 = { .name = "t618c", .id_table = ids_none, .probe = t_pci_probe, .remove = t_pci_remove };
	static struct pci_driver d4 = { .name = "t618d", .id_table = ids_none, .probe = t_pci_probe, .remove = t_pci_remove };
	static struct pci_driver d5 = { .name = "t618e", .id_table = ids_none, .probe = t_pci_probe, .remove = t_pci_remove };
	const struct pci_device_id *id = NULL;
	struct pci_dev pd;
	struct page *pg;
	unsigned r0;

	/* the registry: a driver is found by the table, twice is refused, the table of four is full at five */
	memset(&pd, 0, sizeof(pd));
	pd.vendor = 0x8086;
	pd.device = 0x7d67;
	pd.class = 0x030000;
	CHECK(drm618_pci_find_driver(&pd, &id) == NULL);
	CHECK(pci_register_driver(&d1) == 0);
	CHECK(pci_register_driver(&d1) == -EEXIST);
	CHECK(drm618_pci_find_driver(&pd, &id) == &d1 && id != NULL && id->driver_data == 11);
	pd.device = 0x1234;
	CHECK(drm618_pci_find_driver(&pd, &id) == NULL);			/* a device that is not in the table */
	pd.device = 0x7d67;
	pd.vendor = 0x1002;
	CHECK(drm618_pci_find_driver(&pd, &id) == NULL);
	pd.vendor = 0x8086;
	pd.class = 0x020000;
	CHECK(drm618_pci_find_driver(&pd, &id) == NULL);			/* the class mask */
	pd.class = 0x030000;
	CHECK(pci_register_driver(&d2) == 0 && pci_register_driver(&d3) == 0 && pci_register_driver(&d4) == 0);
	CHECK(pci_register_driver(&d5) == -ENOSPC);
	pci_unregister_driver(&d1);
	CHECK(drm618_pci_find_driver(&pd, &id) == NULL);
	CHECK(pci_register_driver(&d5) == 0);					/* a place is free again */
	pci_unregister_driver(&d2);
	pci_unregister_driver(&d3);
	pci_unregister_driver(&d4);
	pci_unregister_driver(&d5);
	pci_unregister_driver(&d5);						/* not registered: nothing */

	/* a BAR that is a piece of RAM */
	pg = alloc_pages(GFP_KERNEL | __GFP_ZERO, 1);
	CHECK(pg != NULL);
	if (pg != NULL) {
		uint8_t *v, *w;

		memset(&pd, 0, sizeof(pd));
		pd.pd_resources[0].type = PCI_MAPREG_TYPE_MEM;
		pd.pd_resources[0].addr = page_to_phys(pg);
		pd.pd_resources[0].size = 2 * PAGE_SIZE;
		pd.pd_resources[2].type = PCI_MAPREG_TYPE_IO;
		pd.pd_resources[2].addr = 0x3f8;
		pd.pd_resources[2].size = 8;
		v = pci_iomap_range(&pd, 0, 16, 64);
		CHECK(v != NULL);
		if (v != NULL) {
			v[0] = 0xab;
			v[63] = 0xcd;
			CHECK(v[0] == 0xab && v[63] == 0xcd);
			pci_iounmap(&pd, v);
		}
		w = pci_iomap_range(&pd, 0, 0, 0);				/* the whole BAR */
		CHECK(w != NULL);
		if (w != NULL) {
			CHECK(w[16] == 0xab && w[16 + 63] == 0xcd);		/* the same memory at its offset */
			w[2 * PAGE_SIZE - 1] = 0x5a;
			CHECK(w[2 * PAGE_SIZE - 1] == 0x5a);
			pci_iounmap(&pd, w);
		}
		w = pci_iomap_range(&pd, 0, PAGE_SIZE, 0);			/* from an offset to the end */
		CHECK(w != NULL && w[PAGE_SIZE - 1] == 0x5a);
		if (w != NULL)
			pci_iounmap(&pd, w);
		/* refused: past the end, an I/O BAR, a BAR that does not exist, an empty one: NULL and one record each */
		r0 = drm618_refusals();
		CHECK(pci_iomap_range(&pd, 0, PAGE_SIZE, 2 * PAGE_SIZE) == NULL);
		CHECK(drm618_refusals() == r0 + 1);
		CHECK(pci_iomap_range(&pd, 0, 2 * PAGE_SIZE, 0) == NULL);
		CHECK(pci_iomap_range(&pd, 0, 8, ~0ul) == NULL);
		CHECK(drm618_refusals() == r0 + 1);
		CHECK(pci_iomap_range(&pd, 2, 0, 4) == NULL);
		CHECK(drm618_refusals() == r0 + 2);
		CHECK(pci_iomap_range(&pd, PCI_NUM_RESOURCES, 0, 4) == NULL);
		CHECK(pci_iomap_range(&pd, -1, 0, 4) == NULL);
		CHECK(drm618_refusals() == r0 + 3);
		CHECK(pci_iomap_range(&pd, 1, 0, 4) == NULL);			/* a BAR with no size */
		CHECK(drm618_refusals() == r0 + 4);

		/* io_mapping_init_wc: the record of a window; a size that is not whole pages is refused */
		{
			struct io_mapping im;
			paddr_t base = page_to_phys(pg);

			memset(&im, 0, sizeof(im));
			CHECK(io_mapping_init_wc(&im, base, 2 * PAGE_SIZE) == &im);
			CHECK(im.base == base && im.size == 2 * PAGE_SIZE);
			io_mapping_fini(&im);
			r0 = drm618_refusals();
			CHECK(io_mapping_init_wc(&im, base, PAGE_SIZE + 1) == NULL);
			CHECK(drm618_refusals() == r0 + 1);
			CHECK(io_mapping_init_wc(&im, base, 0) == NULL);
			CHECK(drm618_refusals() == r0 + 1);
		}
		__free_pages(pg, 1);
	}

	/* pci_enable_device and disable on a real device (the first one found): counted, the command register comes back */
	{
		struct pci_attach_args pa;

		if (pci_find_device(&pa, t_pci_any) != 0) {
			pcireg_t before, during, after;

			memset(&pd, 0, sizeof(pd));
			pd.pd_pa = pa;
			before = pci_conf_read(pa.pa_pc, pa.pa_tag, PCI_COMMAND_STATUS_REG);
			CHECK(pci_enable_device(&pd) == 0);
			CHECK(pd.pd_enablecnt >= 1);
			during = pci_conf_read(pa.pa_pc, pa.pa_tag, PCI_COMMAND_STATUS_REG);
			CHECK((during & PCI_COMMAND_MEM_ENABLE) != 0);
			pci_disable_device(&pd);
			CHECK(pd.pd_enablecnt == 0 || pd.pd_enablecnt == 1);
			after = pci_conf_read(pa.pa_pc, pa.pa_tag, PCI_COMMAND_STATUS_REG);
			pci_conf_write(pa.pa_pc, pa.pa_tag, PCI_COMMAND_STATUS_REG, before);	/* as it was */
			CHECK((before & PCI_COMMAND_MEM_ENABLE) == 0 || (after & PCI_COMMAND_MEM_ENABLE) != 0);
		} else
			CHECK(0);
	}

	/*
	 * A pci_dev of pci_get_domain_bus_and_slot and pci_get_class is in the registry of to_pci_dev while it is held and out of it
	 * after pci_dev_put (they have no device_t: to_pci_dev(NULL) finds them).  Left in, the freed memory stayed in the list, and the
	 * next insertion made a loop: the PCH lookup of the i915 probe (pci_get_class) and then the bridge of intel_gmch_bridge_setup.
	 */
	{
		struct pci_dev *b, *c, *base;
		unsigned n = 0;

		/* a driver that is loaded may hold one (i915 holds the host bridge): what was there stays the answer */
		base = linux_to_pci_dev(NULL);
		b = pci_get_domain_bus_and_slot(0, 0, PCI_DEVFN(0, 0));
		CHECK(b != NULL);
		if (b != NULL) {
			CHECK(linux_to_pci_dev(NULL) == b);	/* the newest is found first */
			pci_dev_put(b);
			CHECK(linux_to_pci_dev(NULL) == base);
		}
		/* the host bridges (class 06, subclass 00), one after another, each given back by the next call */
		for (c = pci_get_class(PCI_CLASS_BRIDGE << 16, NULL); c != NULL; c = pci_get_class(PCI_CLASS_BRIDGE << 16, c)) {
			CHECK(linux_to_pci_dev(NULL) == c);
			n++;
		}
		CHECK(n >= 1);
		CHECK(linux_to_pci_dev(NULL) == base);
		b = pci_get_domain_bus_and_slot(0, 0, PCI_DEVFN(0, 0));	/* an insertion after all of that */
		CHECK(b != NULL && linux_to_pci_dev(NULL) == b);
		pci_dev_put(b);
		CHECK(linux_to_pci_dev(NULL) == base);
	}

	/* the root port: the top bridge above the device; a device on the root bus has none */
	{
		struct pci_dev root, mid, dev;
		struct pci_bus b0, b1, b2;

		memset(&root, 0, sizeof(root));
		memset(&mid, 0, sizeof(mid));
		memset(&dev, 0, sizeof(dev));
		memset(&b0, 0, sizeof(b0));
		memset(&b1, 0, sizeof(b1));
		memset(&b2, 0, sizeof(b2));
		b0.self = NULL;		/* the root bus: no bridge above */
		root.bus = &b0;
		b1.self = &root;
		mid.bus = &b1;
		b2.self = &mid;
		dev.bus = &b2;
		CHECK(pcie_find_root_port(&dev) == &root);
		CHECK(pcie_find_root_port(&mid) == &root);
		CHECK(pcie_find_root_port(&root) == NULL);
		dev.bus = NULL;
		CHECK(pcie_find_root_port(&dev) == NULL);
	}

	/* the resource of the stolen memory that the early quirks of Linux fill in: empty here (the stolen memory
	 * of the platforms that are supported comes from the BARs and registers of the device) */
	CHECK(intel_graphics_stolen_res.start == 0 && resource_size(&intel_graphics_stolen_res) == 0);

	/* no IOMMU in this kernel */
	CHECK(!device_iommu_mapped(NULL));

	/* regions claimed by a device: a conflict is refused, the release gives them back */
	{
		char dvc1, dvc2;		/* a device is only an address here */
		struct device *dv1 = (struct device *)&dvc1, *dv2 = (struct device *)&dvc2;
		struct resource *r1, *r2;

		r1 = devm_request_mem_region(dv1, 0x100000, 0x1000, "t618a");
		CHECK(r1 != NULL && r1->start == 0x100000 && r1->end == 0x100fff && strcmp(r1->name, "t618a") == 0);
		CHECK(devm_request_mem_region(dv2, 0x100800, 0x100, "t618b") == NULL);	/* inside */
		CHECK(devm_request_mem_region(dv2, 0xfff00, 0x200, "t618b") == NULL);		/* overlaps the start */
		CHECK(devm_request_mem_region(dv1, 0x100000, 0x1000, "t618a") == NULL);	/* the same device too */
		r2 = devm_request_mem_region(dv2, 0x101000, 0x100, "t618b");			/* next to it */
		CHECK(r2 != NULL && r2->start == 0x101000 && r2->end == 0x1010ff);
		CHECK(devm_request_mem_region(dv2, 0x200000, 0, "t618b") == NULL);		/* empty */
		drm618_release_mem_regions(dv1);
		r1 = devm_request_mem_region(dv2, 0x100800, 0x100, "t618b");
		CHECK(r1 != NULL && r1->start == 0x100800);
		drm618_release_mem_regions(dv2);
		drm618_release_mem_regions(dv2);
		r1 = devm_request_mem_region(dv1, 0x101000, 0x100, "t618a");
		CHECK(r1 != NULL);
		drm618_release_mem_regions(dv1);
	}
}

/* ---- interrupts: the numbers of the layer, the adapter of a Linux handler, free_irq ---- */

static int t_irq_est, t_irq_dis, t_irq_fail;
static int (*t_irq_func)(void *);
static void *t_irq_arg;
static int t_irq_seen_irq;
static void *t_irq_seen_id;
static irqreturn_t t_irq_ret;
static char t_irq_cookie;

static irqreturn_t
t_irq_h(int irq, void *id)
{

	t_irq_seen_irq = irq;
	t_irq_seen_id = id;
	return t_irq_ret;
}

static int
t_irq_establish(struct pci_dev *pdev __unused, int (*func)(void *), void *arg,
    const char *name __unused, void **cookiep)
{

	if (t_irq_fail)
		return -EIO;
	t_irq_est++;
	t_irq_func = func;
	t_irq_arg = arg;
	*cookiep = &t_irq_cookie;
	return 0;
}

static void
t_irq_disestablish(struct pci_dev *pdev __unused, void *cookie)
{

	if (cookie == &t_irq_cookie)
		t_irq_dis++;
}

static const struct drm618_irq_ops t_irq_ops = {
	.establish = t_irq_establish,
	.disestablish = t_irq_disestablish,
};

/* the flags of a BAR as Linux has them, from the records that linux_pci_dev_init makes */
static void
t_resource_flags(void)
{
	struct pci_dev d;

	memset(&d, 0, sizeof(d));
	/* the registers of a display: 64 bit memory, not prefetchable (the flags of the mapping are 0) */
	d.pd_resources[0].type = PCI_MAPREG_TYPE_MEM | PCI_MAPREG_MEM_TYPE_64BIT;
	d.pd_resources[0].addr = 0x6202000000ULL;
	d.pd_resources[0].size = 16 << 20;
	d.pd_resources[0].flags = 0;
	/* the upper word of BAR 0 as the shared layer records it on a machine: a BAR of its own, with a size */
	d.pd_resources[1].type = PCI_MAPREG_TYPE_MEM;
	d.pd_resources[1].addr = 0x62;
	d.pd_resources[1].size = 0x100000;
	/* the aperture: prefetchable */
	d.pd_resources[2].type = PCI_MAPREG_TYPE_MEM | PCI_MAPREG_MEM_TYPE_64BIT;
	d.pd_resources[2].addr = 0x4000000000ULL;
	d.pd_resources[2].size = 256 << 20;
	d.pd_resources[2].flags = BUS_SPACE_MAP_PREFETCHABLE;
	/* I/O */
	d.pd_resources[4].type = PCI_MAPREG_TYPE_IO;
	d.pd_resources[4].addr = 0x5000;
	d.pd_resources[4].size = 64;
	/* a size and no address */
	d.pd_resources[5].type = PCI_MAPREG_TYPE_MEM;
	d.pd_resources[5].size = 4096;
	CHECK(pci_resource_flags(&d, 0) == IORESOURCE_MEM);
	CHECK(pci_resource_flags(&d, 2) == IORESOURCE_MEM);
	CHECK(pci_resource_flags(&d, 4) == IORESOURCE_IO);
	CHECK(pci_resource_flags(&d, 5) == (IORESOURCE_MEM | IORESOURCE_UNSET));
	CHECK(pci_resource_flags(&d, 1) == 0);	/* the upper half of BAR 0 */
	CHECK(pci_resource_flags(&d, PCI_NUM_RESOURCES) == 0);
}

/*
 * A work that ran keeps a pointer to its queue (linux_work.c).  Linux lets a work that is idle be flushed or
 * cancelled after its queue was destroyed: intel_dmc_fini flushes the work of the DMC after the display queues are
 * gone, at the unload of the driver.  Nothing is waited for and the queue is not touched.
 */
static int t_wq_ran;

static void
t_wq_fn(struct work_struct *w __unused)
{

	t_wq_ran++;
}

static void
t_work_after_destroy(void)
{
	struct workqueue_struct *wq;
	struct work_struct w;
	struct delayed_work dw;

	wq = alloc_ordered_workqueue("t618wq", 0);
	CHECK(wq != NULL);
	if (wq == NULL)
		return;
	t_wq_ran = 0;
	INIT_WORK(&w, t_wq_fn);
	INIT_DELAYED_WORK(&dw, t_wq_fn);
	CHECK(queue_work(wq, &w));
	CHECK(flush_work(&w));
	CHECK(t_wq_ran == 1);
	CHECK(queue_delayed_work(wq, &dw, 0));
	(void)flush_delayed_work(&dw);
	CHECK(t_wq_ran == 2);
	destroy_workqueue(wq);

	CHECK(!flush_work(&w));
	CHECK(!cancel_work(&w));
	CHECK(!cancel_work_sync(&w));
	CHECK(!flush_delayed_work(&dw));
	CHECK(!cancel_delayed_work(&dw));
	CHECK(!cancel_delayed_work_sync(&dw));
	CHECK(t_wq_ran == 2);
}

static void
t_irq(void)
{
	const struct drm618_irq_ops *old;
	struct pci_dev pa, pb, pc[4];
	char ida, idb, idx;
	int ia, ib, k;
	unsigned r0;

	memset(&pa, 0, sizeof(pa));
	memset(&pb, 0, sizeof(pb));
	memset(pc, 0, sizeof(pc));
	t_irq_est = t_irq_dis = t_irq_fail = 0;

	/* a number for each device, the same each time, none left when the table is full */
	ia = drm618_pci_irq(&pa);
	ib = drm618_pci_irq(&pb);
	CHECK(ia > 0 && ib > 0 && ia != ib && drm618_pci_irq(&pa) == ia && drm618_pci_irq(&pb) == ib);
	for (k = 0; k < 2; k++)
		CHECK(drm618_pci_irq(&pc[k]) > 0);
	CHECK(drm618_pci_irq(&pc[2]) < 0);			/* four places: pa, pb, pc[0], pc[1] */
	drm618_pci_irq_release(&pc[0]);
	drm618_pci_irq_release(&pc[1]);
	CHECK(drm618_pci_irq(&pc[2]) > 0);
	drm618_pci_irq_release(&pc[2]);

	old = drm618_irq_set_ops(&t_irq_ops);
	/* the adapter: the handler gets the number and its cookie, its answer becomes the answer of the interrupt */
	CHECK(request_irq(ia, t_irq_h, IRQF_SHARED, "t618", &ida) == 0);
	CHECK(t_irq_est == 1 && t_irq_func != NULL && t_irq_arg != NULL);
	t_irq_ret = IRQ_HANDLED;
	CHECK(t_irq_func != NULL && t_irq_arg != NULL &&
	    t_irq_func(t_irq_arg) != 0 && t_irq_seen_irq == ia &&
	    t_irq_seen_id == &ida);
	t_irq_ret = IRQ_NONE;
	t_irq_seen_irq = 0;
	CHECK(t_irq_func != NULL && t_irq_arg != NULL &&
	    t_irq_func(t_irq_arg) == 0 && t_irq_seen_irq == ia);
	/* errors: a second user of the line, a number that is none, no handler, a refusal of the hardware */
	CHECK(request_irq(ia, t_irq_h, IRQF_SHARED, "t618", &idx) == -EBUSY);
	CHECK(request_irq(9999, t_irq_h, 0, "t618", &idx) == -EINVAL);
	CHECK(request_irq(ia + 0u, NULL, 0, "t618", &idx) == -EINVAL);
	t_irq_fail = 1;
	CHECK(request_irq(ib, t_irq_h, 0, "t618", &idb) == -EIO);
	t_irq_fail = 0;
	CHECK(request_irq(ib, t_irq_h, 0, "t618", &idb) == 0);		/* the failure left nothing behind */
	/* free_irq: by number and cookie; the name comes back; a wrong cookie and a second free are refused and said once */
	r0 = drm618_refusals();
	CHECK(free_irq(ia, &idx) == NULL);
	CHECK(drm618_refusals() == r0 + 1 && t_irq_dis == 0);
	CHECK(free_irq(ia, &ida) != NULL && strcmp(free_irq(ib, &idb), "t618") == 0);
	CHECK(t_irq_dis == 2);
	CHECK(free_irq(ia, &ida) == NULL && drm618_refusals() == r0 + 1);
	/* after the release of the device its number goes and a new one is given */
	drm618_pci_irq_release(&pa);
	drm618_pci_irq_release(&pb);
	CHECK(request_irq(ia, t_irq_h, 0, "t618", &ida) == -EINVAL || drm618_pci_irq(&pa) > 0);
	drm618_pci_irq_release(&pa);
	drm618_irq_set_ops(old);
}

/* ---- DMA through the bus_dma tag of the device ---- */

static void
t_dma(void)
{
	struct pci_attach_args pa;
	char dvc;
	struct device *dv = (struct device *)&dvc;	/* a device is only an address here */
	struct page *pages[3];
	struct sg_table tbl;
	struct scatterlist one;
	dma_addr_t h = 0;
	unsigned r0, i;
	void *va;
	char *kbuf;
	int n;

	if (pci_find_device(&pa, t_pci_any) == 0) {
		CHECK(0);
		return;
	}
	/* a device that has no tags yet: every call says no, and says it once */
	r0 = drm618_refusals();
	CHECK(dma_set_mask(dv, DMA_BIT_MASK(39)) == -EIO);
	CHECK(dma_set_coherent_mask(dv, DMA_BIT_MASK(39)) == -EIO);
	CHECK(drm618_refusals() > r0);
	CHECK(dma_alloc_coherent(dv, PAGE_SIZE, &h, GFP_KERNEL) == NULL);
	CHECK(dma_map_sg_attrs(dv, &one, 1, DMA_BIDIRECTIONAL, 0) == 0);

	drm618_dma_set_tags(dv, pa.pa_dmat64, pa.pa_dmat);
	CHECK(dma_set_mask(dv, DMA_BIT_MASK(39)) == 0);
	CHECK(dma_set_coherent_mask(dv, DMA_BIT_MASK(39)) == 0);
	CHECK(dma_set_mask(dv, 0) == -EIO && dma_set_coherent_mask(dv, 0) == -EIO);

	/* a table of pages: mapped, the mapped entries come first and the rest has no length, unmapped */
	memset(&tbl, 0, sizeof(tbl));
	for (i = 0; i < 3; i++) {
		pages[i] = alloc_page(GFP_KERNEL | __GFP_ZERO);
		CHECK(pages[i] != NULL);
	}
	if (pages[0] != NULL && pages[1] != NULL && pages[2] != NULL) {
		struct scatterlist *sg;
		uint64_t total = 0;
		unsigned k;

		CHECK(sg_alloc_table_from_pages(&tbl, pages, 3, 0, 3 * PAGE_SIZE, GFP_KERNEL) == 0);
		n = dma_map_sg_attrs(dv, tbl.sgl, tbl.nents, DMA_BIDIRECTIONAL, 0);
		CHECK(n >= 1 && n <= (int)tbl.nents);
		for (k = 0, sg = tbl.sgl; k < tbl.nents; k++, sg = sg_next(sg)) {
			if ((int)k < n)
				total += sg_dma_len(sg);
			else
				CHECK(sg_dma_len(sg) == 0);
		}
		CHECK(total == 3 * PAGE_SIZE);
		/* this machine has no IOMMU: the bus address of the memory is its physical address (what bus_dma says; not assumed by the code) */
		CHECK(sg_dma_address(tbl.sgl) == page_to_phys(pages[0]));
		dma_unmap_sg(dv, tbl.sgl, tbl.nents, DMA_BIDIRECTIONAL);
		r0 = drm618_refusals();
		dma_unmap_sg(dv, tbl.sgl, tbl.nents, DMA_BIDIRECTIONAL);	/* never mapped (any more): said once */
		CHECK(drm618_refusals() == r0 + 1);
		dma_unmap_sg(dv, tbl.sgl, tbl.nents, DMA_BIDIRECTIONAL);
		CHECK(drm618_refusals() == r0 + 1);

		/* an address above the mask: no mapping, visibly (0 entries and a console line) */
		CHECK(dma_set_mask(dv, DMA_BIT_MASK(12)) == 0);
		r0 = drm618_refusals();
		CHECK(dma_map_sg_attrs(dv, tbl.sgl, tbl.nents, DMA_BIDIRECTIONAL, 0) == 0);
		CHECK(drm618_refusals() == r0 + 1);
		CHECK(dma_map_sg_attrs(dv, tbl.sgl, tbl.nents, DMA_BIDIRECTIONAL, 0) == 0);
		CHECK(drm618_refusals() == r0 + 1);
		CHECK(dma_set_mask(dv, DMA_BIT_MASK(39)) == 0);
		/* an entry of kernel heap memory has its page too: mapped by its physical segment, with its length */
		kbuf = kmalloc(PAGE_SIZE, GFP_KERNEL);
		if (kbuf != NULL) {
			sg_init_one(&one, kbuf, 100);
			CHECK(dma_map_sg_attrs(dv, &one, 1, DMA_BIDIRECTIONAL, 0) == 1 && sg_dma_len(&one) == 100);
			dma_unmap_sg(dv, &one, 1, DMA_BIDIRECTIONAL);
			kfree(kbuf);
		}
		sg_free_table(&tbl);
	}
	for (i = 0; i < 3; i++)
		if (pages[i] != NULL)
			__free_page(pages[i]);

	/* coherent memory: below the coherent mask, zeroed, mapped, given back; nothing is found below a mask of 12 bits */
	CHECK(dma_set_coherent_mask(dv, DMA_BIT_MASK(32)) == 0);
	va = dma_alloc_coherent(dv, 2 * PAGE_SIZE, &h, GFP_KERNEL);
	CHECK(va != NULL);
	if (va != NULL) {
		const uint8_t *b = va;

		for (i = 0; i < 2 * PAGE_SIZE && b[i] == 0; i++)
			;
		CHECK(i == 2 * PAGE_SIZE);
		CHECK(h != 0 && h + 2 * PAGE_SIZE <= 0x100000000ULL);
		memset(va, 0x6b, 2 * PAGE_SIZE);
		dma_free_coherent(dv, 2 * PAGE_SIZE, va, h);
		r0 = drm618_refusals();
		dma_free_coherent(dv, 2 * PAGE_SIZE, va, h);		/* not allocated (any more): said once */
		CHECK(drm618_refusals() == r0 + 1);
	}
	CHECK(dma_set_coherent_mask(dv, DMA_BIT_MASK(12)) == 0);
	r0 = drm618_refusals();
	CHECK(dma_alloc_coherent(dv, 2 * PAGE_SIZE, &h, GFP_KERNEL) == NULL);
	CHECK(drm618_refusals() == r0 + 1);

	/* a mask beyond what the tags reach: with a 32 bit tag only, 39 bits are refused */
	drm618_dma_set_tags(dv, NULL, pa.pa_dmat);
	CHECK(dma_set_mask(dv, DMA_BIT_MASK(39)) == -EIO);
	CHECK(dma_set_mask(dv, DMA_BIT_MASK(32)) == 0);
	drm618_dma_release(dv);
	CHECK(dma_set_mask(dv, DMA_BIT_MASK(32)) == -EIO);
}

/* ---- firmware: <driver>/<image> below hw.firmware.path, a miss is said ---- */

/*
 * The fixture: the file t618fw.bin of 14 bytes ("t618 firmware\n") in the directory of the cfdriver pci below the
 * firmware path (/libdata/firmware/pci/), put there by the script that runs the group (a test file of our own, not a
 * firmware of anybody); there is no file named t618-missing.bin.
 */
static void
t_firmware(void)
{
	device_t pci0 = device_find_by_driver_unit("pci", 0);
	struct device *dv = (struct device *)pci0;
	const struct firmware *fw = NULL;
	unsigned m0, m1;

	CHECK(pci0 != NULL);
	m0 = drm618_firmware_misses();
	CHECK(request_firmware(&fw, "t618fw.bin", dv) == 0);
	CHECK(fw != NULL && fw->size == 14 && memcmp(fw->data, "t618 firmware\n", 14) == 0);
	release_firmware(fw);
	fw = NULL;
	CHECK(request_firmware(&fw, "pci/t618fw.bin", dv) == 0);		/* the driver's name in front goes */
	CHECK(fw != NULL && fw->size == 14);
	release_firmware(fw);
	CHECK(drm618_firmware_misses() == m0);
	fw = (const struct firmware *)(uintptr_t)1;
	CHECK(request_firmware(&fw, "t618-missing.bin", dv) == -ENOENT && fw == NULL);
	CHECK(drm618_firmware_misses() == m0 + 1);
	fw = (const struct firmware *)(uintptr_t)1;
	CHECK(request_firmware(&fw, "../t618fw.bin", dv) == -EINVAL && fw == NULL);	/* out of the directory: not even tried */
	CHECK(drm618_firmware_misses() == m0 + 2);
	fw = (const struct firmware *)(uintptr_t)1;
	CHECK(request_firmware(&fw, "t618fw.bin", NULL) == -EINVAL && fw == NULL);
	CHECK(drm618_firmware_misses() == m0 + 3);

	/* firmware_request_nowarn goes through the layer too: the name is checked, a miss is counted and not said */
	m1 = drm618_firmware_misses();
	CHECK(firmware_request_nowarn(&fw, "t618fw.bin", dv) == 0 && fw != NULL);
	release_firmware(fw);
	fw = NULL;
	CHECK(firmware_request_nowarn(&fw, "t618-missing.bin", dv) != 0 && fw == NULL);
	CHECK(drm618_firmware_misses() == m1 + 1);
	CHECK(firmware_request_nowarn(&fw, "../t618fw.bin", dv) != 0 && fw == NULL);	/* a name that leaves the directory: refused without a try */
	CHECK(drm618_firmware_misses() == m1 + 2);
}

/* ---- __xa_store and __xa_erase: the caller holds the lock ---- */

extern unsigned linux_xa_unheld_said;

static void
t_xa_locked(void)
{
	struct xarray xa, plain;
	uint32_t id = 99;
	int a = 1, b = 2;

	xa_init_flags(&xa, XA_FLAGS_ALLOC);
	xa_init_flags(&plain, 0);

	xa_lock(&xa);
	CHECK(__xa_store(&xa, 5, &a, GFP_ATOMIC) == NULL);
	CHECK(__xa_store(&xa, 5, &b, GFP_ATOMIC) == &a);		/* the entry that was there comes back */
	CHECK(xa_load(&xa, 5) == &b);				/* a read under the held lock */
	CHECK(__xa_store(&xa, 6, NULL, GFP_ATOMIC) == NULL);	/* NULL in an allocating array keeps the index taken */
	CHECK(xa_load(&xa, 6) == NULL);
	CHECK(__xa_erase(&xa, 5) == &b);
	CHECK(__xa_erase(&xa, 5) == NULL);
	CHECK(!xa_empty(&xa));					/* index 6 is reserved */
	xa_unlock(&xa);
	CHECK(xa_alloc(&xa, &id, &a, XA_LIMIT(6, 7), GFP_KERNEL) == 0 && id == 7);	/* 6 is not handed out */
	CHECK(xa_alloc(&xa, &id, &a, XA_LIMIT(6, 7), GFP_KERNEL) == -EBUSY);
	xa_lock(&xa);
	CHECK(__xa_erase(&xa, 6) == NULL);			/* the reserved index goes: no entry to give back */
	CHECK(__xa_erase(&xa, 7) == &a);
	/*
	 * Without the lock: each of the two says so once, on its own (the one that spoke first does not silence the other);
	 * the first call of each may already have been made in an earlier run of the checks, so the test only needs the second
	 * function to speak when it is called after the first one has spoken.
	 */
	{
		unsigned said0 = linux_xa_unheld_said;
		struct xarray xb;

		xa_init_flags(&xb, 0);
		(void)__xa_erase(&xb, 1);
		(void)__xa_store(&xb, 1, &a, GFP_ATOMIC);
		(void)__xa_erase(&xb, 1);
		(void)__xa_store(&xb, 1, &a, GFP_ATOMIC);
		CHECK(linux_xa_unheld_said - said0 <= 2);
		CHECK(linux_xa_unheld_said >= 2);			/* both have spoken by now */
		CHECK(__xa_store(&xb, 1, &a, GFP_ATOMIC) != NULL);	/* refused: an error pointer, nothing stored */
		xa_destroy(&xb);
	}
	CHECK(xa_empty(&xa));
	xa_unlock(&xa);

	/* in an array that does not allocate NULL erases */
	xa_lock(&plain);
	CHECK(__xa_store(&plain, 3, &a, GFP_ATOMIC) == NULL);
	CHECK(__xa_store(&plain, 3, NULL, GFP_ATOMIC) == &a);
	CHECK(xa_empty(&plain));
	/* an entry with a low bit set is not an entry: an error, nothing stored */
	CHECK(xa_is_err(__xa_store(&plain, 4, (void *)(uintptr_t)1, GFP_ATOMIC)) &&
	    xa_err(__xa_store(&plain, 4, (void *)(uintptr_t)1, GFP_ATOMIC)) == -EINVAL);
	CHECK(xa_empty(&plain));
	xa_unlock(&plain);

	/* without the lock: refused (an error, or NULL) and nothing changed */
	CHECK(xa_is_err(__xa_store(&plain, 3, &a, GFP_ATOMIC)) && xa_empty(&plain));
	xa_lock(&plain);
	(void)__xa_store(&plain, 9, &b, GFP_ATOMIC);
	xa_unlock(&plain);
	CHECK(__xa_erase(&plain, 9) == NULL && xa_load(&plain, 9) == &b);
	xa_destroy(&plain);
	xa_destroy(&xa);
}

/* ---- calls with no counterpart here: VGA arbitration, components, device links, CEC, CPU latency, PCI power ---- */

static void
t_unavail1(void)
{
	struct pci_dev pd;
	struct pci_attach_args pa;
	struct pm_qos_request rq;
	struct component_ops cops;
	unsigned r0;

	memset(&pd, 0, sizeof(pd));
	memset(&rq, 0, sizeof(rq));
	memset(&cops, 0, sizeof(cops));
	drm618_refusals_reset();

	/* VGA arbitration: no arbiter (a secondary controller, as Linux says -ENODEV, which the driver reads as "none"), the
	 * resources are taken without a competitor (said once), no second GPU takes part in the switching */
	T_REFUSED(vga_client_register(&pd, NULL), -ENODEV);
	r0 = drm618_refusals();
	vga_client_unregister(&pd);			/* nothing was registered: nothing to say */
	CHECK(drm618_refusals() == r0);
	T_REFUSED(vga_get_uninterruptible(&pd, VGA_RSRC_LEGACY_IO), 0);
	T_REFUSED(vga_switcheroo_client_probe_defer(&pd), 0);
	T_REFUSED(vga_switcheroo_register_client(&pd, NULL, false), -ENODEV);
	r0 = drm618_refusals();
	vga_switcheroo_unregister_client(&pd);
	CHECK(drm618_refusals() == r0);

	/* components of the audio and HDCP firmware, device links to the audio device */
	T_REFUSED(component_add_typed(NULL, &cops, 1), -ENODEV);
	T_REFUSED_VOID(component_del(NULL, &cops));
	T_REFUSED(device_link_add(NULL, NULL, 0), NULL);
	r0 = drm618_refusals();
	device_link_remove(NULL, NULL);
	CHECK(drm618_refusals() == r0);

	/* the CEC notifier of an HDMI connector: none is made, so a call with none is nothing; a call with one is not expected */
	cec_notifier_set_phys_addr(NULL, 0x1000);
	CHECK(drm618_refusals() == r0);
	T_REFUSED_VOID(cec_notifier_set_phys_addr((struct cec_notifier *)&pd, 0x1000));

	/* CPU latency requests are kept, the latency of the C states is not limited (said once) */
	CHECK(!cpu_latency_qos_request_active(&rq));
	T_REFUSED_VOID(cpu_latency_qos_add_request(&rq, 20));
	CHECK(cpu_latency_qos_request_active(&rq));
	r0 = drm618_refusals();
	cpu_latency_qos_update_request(&rq, 10);
	CHECK(drm618_refusals() == r0 && cpu_latency_qos_request_active(&rq));
	cpu_latency_qos_remove_request(&rq);
	CHECK(!cpu_latency_qos_request_active(&rq));
	T_REFUSED_VOID(cpu_latency_qos_update_request(&rq, 10));	/* of a request that is not there */
	T_REFUSED_VOID(cpu_latency_qos_remove_request(&rq));
	CHECK(!cpu_latency_qos_request_active(&rq));

	/* the control of D3cold is not done (said once); the PCI power state of a device is set through the PCI code */
	T_REFUSED_VOID(pci_d3cold_disable(&pd));
	T_REFUSED_VOID(pci_d3cold_enable(&pd));
	if (pci_find_device(&pa, t_pci_any) != 0) {
		struct pci_dev rd;

		memset(&rd, 0, sizeof(rd));
		rd.pd_pa = pa;
		CHECK(pci_set_power_state(&rd, PCI_D0) == 0);
		CHECK(pci_set_power_state(&rd, 9) == -EINVAL);
		CHECK(pci_set_power_state(&rd, PCI_D3cold) == -EINVAL);	/* not a state of the PCI power management register */
	} else
		CHECK(0);
}

/* ---- no sysfs, no sysctl, no relay, no bus notifiers: kobjects are counted, nothing is registered ---- */

static int t_ko_released;

static void
t_ko_release(struct kobject *ko __unused)
{

	t_ko_released++;
}

static const struct kobj_type t_ko_type = {
	.release = t_ko_release,
	.sysfs_ops = &kobj_sysfs_ops,
};

/*
 * The pairs of register and unregister that the driver runs, call for call (gt/intel_gt_sysfs.c, gt/sysfs_engines.c,
 * i915_sysfs.c, i915_perf.c): a kobject that the driver puts after a failed add and once more at the unregister must
 * not be released twice, and an object that the driver puts once must be released once.  The count is read, not only
 * the release: a count that went below zero on a kernel without DIAGNOSTIC is not seen by anything else.
 */
extern unsigned drm618_kobject_live;

static void
t_ko_pairs(void)
{
	struct kobject gtk, *defaults, *dir, *gt_dir, *metrics;
	struct kobject *eng;
	const struct attribute *ats[2];
	struct attribute at;
	unsigned live0 = drm618_kobject_live;
	int failed;

	memset(&gtk, 0, sizeof(gtk));
	memset(&at, 0, sizeof(at));
	ats[0] = &at;
	ats[1] = NULL;

	/* intel_gt_sysfs_register / intel_gt_sysfs_unregister: the object is part of the gt, the defaults are made */
	t_ko_released = 0;
	failed = 0;
	defaults = NULL;
	if (kobject_init_and_add(&gtk, &t_ko_type, NULL, "gt%d", 0))
		failed = 1;
	else {
		defaults = kobject_create_and_add(".defaults", &gtk);
		if (defaults == NULL)
			failed = 1;
		else
			CHECK(strcmp(defaults->name, ".defaults") == 0 && defaults->parent == &gtk);
	}
	if (failed)
		kobject_put(&gtk);			/* exit_fail */
	if (!failed)
		CHECK(sysfs_create_files(defaults, ats) != 0);	/* the files are refused, the driver warns and goes on */
	kobject_put(defaults);				/* intel_gt_sysfs_unregister */
	kobject_put(&gtk);
	CHECK(t_ko_released == 1);
	CHECK(gtk.kref.kr_count == 0);
	CHECK(drm618_kobject_live == live0);

	/* the engines: kobj_engine puts after a failed add, the files that are refused put the object once */
	t_ko_released = 0;
	dir = kobject_create_and_add("engine", NULL);
	eng = kzalloc(sizeof(*eng), GFP_KERNEL);
	CHECK(eng != NULL);
	if (eng != NULL) {
		kobject_init(eng, &t_ko_type);
		if (kobject_add(eng, dir, "%s", "rcs0"))
			kobject_put(eng);
		else if (sysfs_create_files(eng, ats))
			kobject_put(eng);		/* err_object */
		CHECK(t_ko_released == 1);
		CHECK(eng->kref.kr_count == 0);
		kfree(eng);
	}
	kobject_put(dir);

	/* i915_setup_sysfs / i915_teardown_sysfs and the metrics of perf: the objects are made, put once */
	gt_dir = kobject_create_and_add("gt", NULL);
	metrics = kobject_create_and_add("metrics", NULL);
	CHECK(gt_dir == NULL || gt_dir->kref.kr_count == 1);
	kobject_put(gt_dir);
	kobject_put(metrics);
	CHECK(drm618_kobject_live == live0);
}

static void
t_unavail2(void)
{
	struct kobject ko, ko2;
	struct attribute at;
	const struct attribute *ats[2] = { &at, NULL };
	struct attribute *atsw[2] = { &at, NULL };
	struct attribute_group grp = { .name = "g", .attrs = atsw };
	struct bin_attribute ba;
	struct ctl_table tbl[2];
	char dvc;
	struct device *dv = (struct device *)&dvc;
	struct device *kd;
	unsigned r0;

	memset(&at, 0, sizeof(at));
	memset(&ba, 0, sizeof(ba));
	memset(tbl, 0, sizeof(tbl));
	memset(&ko, 0, sizeof(ko));
	memset(&ko2, 0, sizeof(ko2));
	drm618_refusals_reset();
	t_ko_released = 0;

	/* a kobject has a count and a release; an add succeeds (said once: no node), the put releases once */
	kobject_init(&ko, &t_ko_type);
	CHECK(kobject_add(&ko, NULL, "x%d", 1) == 0);
	CHECK(ko.kref.kr_count == 1);
	CHECK(ko.name != NULL && strcmp(ko.name, "x1") == 0);	/* the name of the format, as in Linux */
	kobject_put(&ko);
	CHECK(t_ko_released == 1 && ko.kref.kr_count == 0);
	CHECK(kobject_init_and_add(&ko2, &t_ko_type, NULL, "gt%d", 0) == 0);
	CHECK(ko2.kref.kr_count == 1);
	CHECK(ko2.name != NULL && strncmp(ko2.name, "gt", 2) == 0);	/* is_object_gt of gt/intel_gt_sysfs.c reads it */
	kobject_put(&ko2);
	CHECK(t_ko_released == 2 && ko2.kref.kr_count == 0);
	{
		unsigned live = drm618_kobject_live;
		struct kobject *dk = kobject_create_and_add("gt", NULL);

		CHECK(dk != NULL && dk->kref.kr_count == 1 && drm618_kobject_live == live + 1);
		kobject_put(dk);
		CHECK(drm618_kobject_live == live);
	}
	r0 = drm618_refusals();
	kobject_put(NULL);
	CHECK(drm618_refusals() == r0);
	T_REFUSED(kobject_uevent_env(&ko2, KOBJ_CHANGE, NULL), -ENODEV);

	/* no nodes: every creation is refused (said once for each call), the removal of what was never made is nothing */
	T_REFUSED(sysfs_create_file(&ko2, &at), -ENODEV);
	T_REFUSED(sysfs_create_files(&ko2, ats), -ENODEV);
	T_REFUSED(sysfs_create_group(&ko2, &grp), -ENODEV);
	T_REFUSED(sysfs_merge_group(&ko2, &grp), -ENODEV);
	T_REFUSED(device_create_bin_file(dv, &ba), -ENODEV);
	r0 = drm618_refusals();
	sysfs_remove_group(&ko2, &grp);
	device_remove_bin_file(dv, &ba);
	CHECK(drm618_refusals() == r0);
	CHECK(strcmp(power_group_name, "power") == 0);
	CHECK(kobj_sysfs_ops.show != NULL && kobj_sysfs_ops.store != NULL);
	CHECK(kobj_sysfs_ops.show != NULL && kobj_sysfs_ops.store != NULL &&
	    kobj_sysfs_ops.show(&ko2, &at, NULL) == -EIO &&
	    kobj_sysfs_ops.store(&ko2, &at, "x", 1) == -EIO);

	/* the kobject of a class device and back */
	kd = drm618_kdev_create(0, NULL, "t618k%d", 1);
	CHECK(kd != NULL);
	if (kd != NULL) {
		struct kobject *k = drm618_kdev_kobj(kd);

		CHECK(k != NULL && drm618_kobj_to_dev(k) == kd && drm618_kdev_kobj(kd) == k);
		/* the node of the device has the name of the device, not that of a gt directory (is_object_gt) */
		CHECK(k != NULL && k->name != NULL && strcmp(k->name, "t618k1") == 0 && strncmp(k->name, "gt", 2) != 0);
		drm618_kdev_put(kd);
	}

	/* sysctl: no table is made (NULL, said), the removal of none is nothing; the handler is never reached and says so */
	T_REFUSED(register_sysctl("dev/i915", tbl), NULL);
	r0 = drm618_refusals();
	unregister_sysctl_table(NULL);
	CHECK(drm618_refusals() == r0);
	CHECK(drm618_sysctl_zero == 0 && drm618_sysctl_one == 1);
	T_REFUSED(proc_dointvec_minmax(tbl, 0, NULL, NULL, NULL), -EOPNOTSUPP);
	T_REFUSED(anon_inode_getfd("t618", NULL, NULL, 0), -EOPNOTSUPP);

	/* relay: the channel is not opened (NULL, said); what takes the NULL is nothing */
	T_REFUSED(relay_open("t618", NULL, 64, 4, NULL, NULL), NULL);
	r0 = drm618_refusals();
	relay_close(NULL);
	relay_flush(NULL);
	CHECK(relay_reserve(NULL, 8) == NULL && !relay_buf_full(NULL));
	CHECK(drm618_refusals() == r0);

	/* bus notifiers: none, said */
	T_REFUSED(bus_register_notifier(NULL, NULL), -ENODEV);
	T_REFUSED(bus_unregister_notifier(NULL, NULL), -ENOENT);
}

/* ---- MIPI DSI hosts, the HDCP helpers of the DRM core, the right to the performance counters ---- */

static void
t_unavail3(void)
{
	char buf[8];
	unsigned r0;

	drm618_refusals_reset();
	T_REFUSED(mipi_dsi_compression_mode(NULL, true), -ENODEV);
	T_REFUSED(mipi_dsi_dcs_nop(NULL), -ENODEV);
	T_REFUSED(mipi_dsi_set_maximum_return_packet_size(NULL, 4), -ENODEV);
	T_REFUSED(mipi_dsi_picture_parameter_set(NULL, NULL), -ENODEV);
	T_REFUSED(mipi_dsi_dcs_read(NULL, 0x51, buf, sizeof(buf)), -ENODEV);
	T_REFUSED(mipi_dsi_dcs_write(NULL, 0x51, buf, sizeof(buf)), -ENODEV);

	/* HDCP: no content protection property, no list of revoked keys (answered as Linux does without the file, and said), no state to update */
	T_REFUSED(drm_connector_attach_content_protection_property(NULL, false), -EOPNOTSUPP);
	T_REFUSED(drm_hdcp_check_ksvs_revoked(NULL, NULL, 0), 0);
	T_REFUSED_VOID(drm_hdcp_update_content_protection(NULL, 0));

	/* the performance counters are for the privileged: refused, the caller's error is its own */
	r0 = drm618_refusals();
	CHECK(!perfmon_capable());
	CHECK(drm618_refusals() == r0);
}

int	drm2_i915_glue_run(void);
int	drm2_i915_layer_c_run(void);

int
drm2_i915_layer_c_run(void)
{
	wait_queue_head_t q1;
	struct lwp *l;
	unsigned start;
	long r;
	unsigned long long ull = 5;
	int i = 5;
	long lg = 5;
	uint64_t v;
	uint64_t o;

	t_run = t_fail = 0;
	init_waitqueue_head(&t_q);
	init_waitqueue_head(&t_vq);
	init_waitqueue_head(&q1);

	/* schedule and io_schedule_timeout: a wake before the sleep means no sleep */
	set_current_state(TASK_INTERRUPTIBLE);
	wake_up_process(current);
	start = getticks();
	schedule();
	CHECK(getticks() - start < (unsigned)hz);
	set_current_state(TASK_INTERRUPTIBLE);
	wake_up_process(current);
	r = io_schedule_timeout(5 * hz);
	CHECK(r > 4 * hz && getticks() - start < (unsigned)hz);
	/* state running: no sleep either */
	set_current_state(TASK_RUNNING);
	schedule();
	r = io_schedule_timeout(3 * hz);
	CHECK(r > 2 * hz);

	/* signal_pending_state: nothing pending, in any state */
	CHECK(!signal_pending_state(TASK_UNINTERRUPTIBLE, current));
	CHECK(!signal_pending_state(TASK_INTERRUPTIBLE, current));

	/* prepare_to_wait puts the entry on the queue once and sets the state */
	{
		DEFINE_WAIT(w);
		int n = 0;
		struct wait_queue_entry *e;

		CHECK(w.private == (void *)current && list_empty(&w.entry));
		prepare_to_wait(&q1, &w, TASK_UNINTERRUPTIBLE);
		prepare_to_wait(&q1, &w, TASK_UNINTERRUPTIBLE);
		list_for_each_entry(e, &q1.head, entry)
			n++;
		CHECK(n == 1);
		/* a wake-up wakes the task (the state goes back to running) and autoremove takes the entry off */
		wake_up(&q1);
		CHECK(list_empty(&q1.head));
		start = getticks();
		r = schedule_timeout(5 * hz);
		CHECK(r > 4 * hz && getticks() - start < (unsigned)hz);
		finish_wait(&q1, &w);
		CHECK(list_empty(&w.entry));
		/* finish_wait removes an entry that is still queued */
		prepare_to_wait(&q1, &w, TASK_INTERRUPTIBLE);
		CHECK(!list_empty(&q1.head));
		finish_wait(&q1, &w);
		CHECK(list_empty(&q1.head) && list_empty(&w.entry));
		/* an entry that is not on a queue: finish_wait does nothing more */
		finish_wait(&q1, &w);
		CHECK(list_empty(&q1.head));
		/* init_wait names the current task and autoremoves */
		init_wait(&w);
		CHECK(w.private == (void *)current && w.func == autoremove_wake_function);
	}

	/* another thread in prepare_to_wait + schedule_timeout is woken by wake_up on the queue */
	CHECK(t_start(t_waiter, "t618a", &l) == 0);
	t_flag = 1;
	start = getticks();
	wake_up(&t_q);
	kthread_join(l);
	CHECK(t_done == 1 && t_left > 8 * hz && getticks() - start < (unsigned)hz);
	CHECK(list_empty(&t_q.head));

	/* ___wait_var_event: condition already true: no sleep, the given result */
	{
		long rr;

		t_var = 1;
		start = getticks();
		rr = ___wait_var_event(&t_var, t_var != 0, TASK_UNINTERRUPTIBLE, 0, 0,
		    schedule_timeout(hz));
		CHECK(rr == 0 && getticks() - start < (unsigned)(hz / 2));
		rr = ___wait_var_event(&t_var, t_var != 0, TASK_UNINTERRUPTIBLE, 0, 7,
		    schedule_timeout(hz));
		CHECK(rr == 7);
	}
	/* and woken by wake_up_all on the queue the variable maps to */
	t_var = 0;
	CHECK(t_start(t_var_waiter, "t618v", &l) == 0);
	t_var = 1;
	start = getticks();
	wake_up_all(&t_vq);
	kthread_join(l);
	CHECK(t_done == 1 && t_vret == 0 && t_left > 8 * hz && getticks() - start < (unsigned)hz);
	CHECK(list_empty(&t_vq.head));

	/* a wake-up from under a spin lock of the layer reaches a sleeper */
	CHECK(t_start(t_waiter, "t618b", &l) == 0);
	spin_lock_init(&t_wsl);
	t_flag = 1;
	start = getticks();
	spin_lock(&t_wsl);
	wake_up(&t_q);
	spin_unlock(&t_wsl);
	kthread_join(l);
	CHECK(t_done == 1 && t_left > 8 * hz && getticks() - start < (unsigned)hz);
	spin_lock_destroy(&t_wsl);

	/* from a softint */
	t_sih = softint_establish(SOFTINT_CLOCK | SOFTINT_MPSAFE, t_softint, NULL);
	CHECK(t_sih != NULL);
	CHECK(t_start(t_waiter, "t618c", &l) == 0);
	start = getticks();
	kpreempt_disable();		/* softint_schedule needs it (the layer has it through percpu_getref) */
	softint_schedule(t_sih);
	kpreempt_enable();
	kthread_join(l);
	CHECK(t_done == 1 && t_left > 8 * hz && getticks() - start < (unsigned)hz);
	softint_disestablish(t_sih);

	/* from a callout (runs in a softint) */
	callout_init(&t_co, CALLOUT_MPSAFE);
	callout_setfunc(&t_co, t_callout, NULL);
	CHECK(t_start(t_waiter, "t618d", &l) == 0);
	start = getticks();
	callout_schedule(&t_co, 1);
	kthread_join(l);
	CHECK(t_done == 1 && t_left > 8 * hz && getticks() - start < (unsigned)hz);
	callout_halt(&t_co, NULL);
	callout_destroy(&t_co);

	/* the race: 8 waiters, 100 rounds, the wake-up comes while they may be on the way to sleep */
	{
		struct lwp *lw[T_NW];
		int round, k, lost = 0, started = 0;

		start = getticks();
		for (round = 0; round < 100; round++) {
			t_flag = 0;
			t_stop = 0;
			for (k = 0; k < T_NW; k++) {
				t_ready[k] = 0;
				t_woken[k] = 0;
				if (kthread_create(PRI_NONE, KTHREAD_MPSAFE | KTHREAD_MUSTJOIN, NULL,
				    t_racer, (void *)(uintptr_t)(k + 1), &lw[k], "t618r%d", k) != 0)
					break;
			}
			started += k;
			if (round % 2)
				kpause("t618x", false, 1, NULL);
			t_flag = 1;
			wake_up_all(&t_q);
			while (k-- > 0) {
				kthread_join(lw[k]);
				if (t_woken[k] < 0)
					lost++;
			}
		}
		CHECK(started == 100 * T_NW);
		CHECK(lost == 0);
		CHECK(getticks() - start < (unsigned)(30 * hz));
		t_flag = 0;
	}

	/* try_cmpxchg64: stores when equal, else reports what it found */
	v = 10;
	o = 10;
	CHECK(try_cmpxchg64(&v, &o, 11) && v == 11 && o == 10);
	o = 10;
	CHECK(!try_cmpxchg64(&v, &o, 12) && v == 11 && o == 11);
	v = 0x100000000ull;
	o = 0x100000000ull;
	CHECK(try_cmpxchg64(&v, &o, 0xffffffff00000001ull) && v == 0xffffffff00000001ull);
	CHECK(cmpxchg64(&v, 0xffffffff00000001ull, 3) == 0xffffffff00000001ull && v == 3);

	/* wait_event_timeout evaluates its time once; overflows_type counts pgoff_t as unsigned long */
	{
		static int calls;
		wait_queue_head_t wq2;
		long rr;

		init_waitqueue_head(&wq2);
		rr = wait_event_timeout(wq2, 1, (calls++, 5));
		CHECK(calls == 1 && rr >= 1);
		rr = wait_event_interruptible_timeout(wq2, 1, (calls++, 5));
		CHECK(calls == 2 && rr >= 1);
		destroy_waitqueue_head(&wq2);
		CHECK(overflows_type(-1, pgoff_t) && !overflows_type(0x8000000000000000ull, pgoff_t));
		CHECK(!overflows_type((unsigned long)5, pgoff_t) && overflows_type((long)-5, pgoff_t));
	}

	/* castable_to_type with pgoff_t: unsigned long wide, as Linux's pgoff_t */
	CHECK(castable_to_type(5, pgoff_t) && !castable_to_type(-1, pgoff_t));
	CHECK(castable_to_type((unsigned long)i, pgoff_t));
	CHECK(castable_to_type(ull, pgoff_t));
	/* an int is too narrow; a long is the very type of the layer's pgoff_t (off_t), so it passes, which Linux's would not allow */
	CHECK(!castable_to_type(i, pgoff_t) && castable_to_type(lg, pgoff_t));
	CHECK(castable_to_type(i, int) && !castable_to_type(lg, int));


	/* static_cpu_has: the two features of the 6.18 sources are the CPUID bits, the old ones are kept, others are absent */
	CHECK(static_cpu_has(X86_FEATURE_XMM4_1) == ((cpu_info_primary.ci_feat_val[1] & CPUID2_SSE41) != 0));
	CHECK(boot_cpu_has(X86_FEATURE_HYPERVISOR) == ((cpu_info_primary.ci_feat_val[1] & CPUID2_RAZ) != 0));
	CHECK(static_cpu_has(X86_FEATURE_CLFLUSH) == cpu_has_clflush && static_cpu_has(X86_FEATURE_PAT) == cpu_has_pat);
	CHECK(!static_cpu_has(1000));

	/* static_branch_enable / disable switch a layer key */
	{
		bool key = false;

		static_branch_enable(&key);
		CHECK(key && static_branch_likely(&key));
		static_branch_disable(&key);
		CHECK(!key && !static_branch_likely(&key));
	}

	/* pci_match_id: first entry that matches, any-id entries, the class under its mask, the end of the table */
	{
		struct pci_dev pd;
		static const struct pci_device_id ids[] = {
			{ .vendor = 0x8086, .device = 0x1234, .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID },
			{ .vendor = 0x8086, .device = PCI_ANY_ID, .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID,
			  .class = 0x030000, .class_mask = 0xff0000, .driver_data = 7 },
			{ .vendor = 0x1002, .device = 0x7d67, .subvendor = 0x17aa, .subdevice = 0x5001, .driver_data = 9 },
			{ 0 }
		};

		memset(&pd, 0, sizeof(pd));
		pd.vendor = 0x8086;
		pd.device = 0x7d67;
		pd.class = 0x030000;
		CHECK(pci_match_id(ids, &pd) == &ids[1] && pci_match_id(ids, &pd)->driver_data == 7);
		pd.device = 0x1234;
		CHECK(pci_match_id(ids, &pd) == &ids[0]);
		pd.class = 0x020000;			/* a network device: the class mask rejects entry 1 */
		pd.device = 0x7d67;
		CHECK(pci_match_id(ids, &pd) == NULL);
		pd.vendor = 0x1002;
		CHECK(pci_match_id(ids, &pd) == NULL);	/* the subsystem ids differ */
		pd.subsystem_vendor = 0x17aa;
		pd.subsystem_device = 0x5001;
		CHECK(pci_match_id(ids, &pd) == &ids[2]);
		CHECK(pci_match_id(NULL, &pd) == NULL);
	}
	CHECK(PCI_COMMAND == 4 && PCI_COMMAND_MEMORY == 2);

	/* hdmi_drm_infoframe_unpack_only reads what hdmi_drm_infoframe_pack_only wrote */
	{
		struct hdmi_drm_infoframe a, b;
		uint8_t buf[HDMI_INFOFRAME_HEADER_SIZE + HDMI_DRM_INFOFRAME_SIZE];

		CHECK(hdmi_drm_infoframe_init(&a) == 0);
		a.eotf = HDMI_EOTF_SMPTE_ST2084;
		a.metadata_type = HDMI_STATIC_METADATA_TYPE1;
		a.display_primaries[0].x = 0x1111;
		a.display_primaries[0].y = 0x2222;
		a.display_primaries[2].x = 0x3333;
		a.display_primaries[2].y = 0x4444;
		a.white_point.x = 0x5555;
		a.white_point.y = 0x6666;
		a.max_display_mastering_luminance = 1000;
		a.min_display_mastering_luminance = 50;
		a.max_cll = 800;
		a.max_fall = 400;
		CHECK(hdmi_drm_infoframe_pack_only(&a, buf, sizeof(buf)) == (int)sizeof(buf));
		memset(&b, 0xa5, sizeof(b));
		CHECK(hdmi_drm_infoframe_unpack_only(&b, buf + HDMI_INFOFRAME_HEADER_SIZE, HDMI_DRM_INFOFRAME_SIZE) == 0);
		CHECK(b.header.type == HDMI_INFOFRAME_TYPE_DRM && b.header.version == 1 &&
		    b.header.length == HDMI_DRM_INFOFRAME_SIZE);
		CHECK(b.eotf == a.eotf && b.metadata_type == a.metadata_type);
		CHECK(b.display_primaries[0].x == 0x1111 && b.display_primaries[0].y == 0x2222);
		CHECK(b.display_primaries[2].x == 0x3333 && b.display_primaries[2].y == 0x4444);
		CHECK(b.white_point.x == 0x5555 && b.white_point.y == 0x6666);
		CHECK(b.max_display_mastering_luminance == 1000 && b.min_display_mastering_luminance == 50);
		CHECK(b.max_cll == 800 && b.max_fall == 400);
		CHECK(hdmi_drm_infoframe_unpack_only(&b, buf + HDMI_INFOFRAME_HEADER_SIZE,
		    HDMI_DRM_INFOFRAME_SIZE - 1) == -EINVAL);
	}

	/* DMI_PRODUCT_SKU is a field of its own, beyond the known ones */
	CHECK(DMI_PRODUCT_SKU > DMI_STRING_MAX);


	/* xarray value entries do not collide with pointers */
	{
		int obj = 0;

		CHECK(xa_is_value(xa_mk_value(0)) && xa_is_value(xa_mk_value(12345)));
		CHECK(xa_to_value(xa_mk_value(12345)) == 12345 && xa_to_value(xa_mk_value(0)) == 0);
		CHECK(!xa_is_value(&obj) && !xa_is_value(NULL));
		CHECK(xa_to_value(xa_mk_value(~0ul >> 1)) == (~0ul >> 1));
	}

	/* xa_alloc_cyclic_irq: ids go on from the last one, wrap to the start, the limit can be full */
	{
		struct xarray xa;
		uint32_t id = 99, next = 0;
		int a, b, c, d, e;

		xa_init_flags(&xa, XA_FLAGS_ALLOC);
		a = xa_alloc_cyclic_irq(&xa, &id, &a, XA_LIMIT(1, 3), &next, GFP_KERNEL);
		CHECK(a == 0 && id == 1 && next == 2);
		b = xa_alloc_cyclic_irq(&xa, &id, &b, XA_LIMIT(1, 3), &next, GFP_KERNEL);
		CHECK(b == 0 && id == 2 && next == 3);
		c = xa_alloc_cyclic_irq(&xa, &id, &c, XA_LIMIT(1, 3), &next, GFP_KERNEL);
		CHECK(c == 0 && id == 3 && next == 4);		/* the last of the limit: no wrap yet, next is beyond the limit */
		d = xa_alloc_cyclic_irq(&xa, &id, &d, XA_LIMIT(1, 3), &next, GFP_KERNEL);
		CHECK(d < 0);					/* full */
		xa_erase(&xa, 2);
		e = xa_alloc_cyclic_irq(&xa, &id, &e, XA_LIMIT(1, 3), &next, GFP_KERNEL);
		CHECK(e == 1 && id == 2 && next == 3);		/* the second try, from the start of the limit: 1 */
		xa_erase(&xa, 1);
		xa_erase(&xa, 2);
		xa_erase(&xa, 3);
		xa_destroy(&xa);
	}

	/* bitmap regions: aligned runs of 2^order, first fit, release */
	{
		unsigned long map[1] = { 0 };
		int r1, r2, r3;

		r1 = bitmap_find_free_region(map, 16, 2);
		CHECK(r1 == 0 && map[0] == 0xf);
		r2 = bitmap_find_free_region(map, 16, 1);
		CHECK(r2 == 4 && map[0] == 0x3f);
		r3 = bitmap_find_free_region(map, 16, 3);
		CHECK(r3 == 8 && map[0] == 0xff3f);
		CHECK(bitmap_find_free_region(map, 16, 4) == -ENOMEM && map[0] == 0xff3f);
		bitmap_release_region(map, 0, 2);
		CHECK(map[0] == 0xff30);
		CHECK(bitmap_find_free_region(map, 16, 0) == 0 && map[0] == 0xff31);
		map[0] = 0xffff;
		CHECK(bitmap_find_free_region(map, 16, 0) == -ENOMEM);
		map[0] = 0x00ff;
		CHECK(bitmap_find_free_region(map, 12, 2) == 8 && map[0] == 0x0fff);
		CHECK(bitmap_find_free_region(map, 14, 2) == -ENOMEM);		/* 12..15 does not fit in 14 bits */
	}

	/* shmem: the mapping names the inode, pages read through it, memcpy to and from a page */
	{
		struct file *f = shmem_file_setup("t618", 2 * PAGE_SIZE, 0);
		struct page *pg;
		char in[16] = "i915 page copy", out[16];

		CHECK(!IS_ERR(f));
		if (!IS_ERR(f)) {
			CHECK(f->f_mapping->host == f->f_inode && f->f_mapping->host->i_size == 2 * PAGE_SIZE);
			pg = shmem_read_mapping_page(f->f_mapping, 1);
			CHECK(!IS_ERR(pg));
			if (!IS_ERR(pg)) {
				memcpy_to_page(pg, 100, in, sizeof(in));
				memset(out, 0, sizeof(out));
				memcpy_from_page(out, pg, 100, sizeof(out));
				CHECK(memcmp(in, out, sizeof(in)) == 0);
				CHECK(memcmp((char *)page_address(pg) + 100, in, sizeof(in)) == 0);
				CHECK(pg == shmem_read_mapping_page_gfp(f->f_mapping, 1, GFP_KERNEL));
			}
			fput(f);
		}
	}

	/* get_task_pid: the id of the process, as task_tgid; PGID and SID are not kept */
	{
		struct pid *p = get_task_pid(current, PIDTYPE_PID);

		CHECK(pid_nr(p) == curproc->p_pid && p == task_tgid(current));
		CHECK(get_task_pid(current, PIDTYPE_TGID) == p);
		put_pid(p);
	}

	/* the shrinker of 6.18 has the fields the driver fills in */
	{
		struct shrinker sh = { .count_objects = t_cnt, .seeks = 2, .batch = 4096, .private_data = &t_run };

		CHECK(sh.count_objects(&sh, NULL) == 0 && sh.private_data == &t_run && sh.batch == 4096);
	}

	/* vm flags and a vma that names its mapping */
	CHECK(VM_MAYWRITE == 0x20 && (VM_MAYREAD | VM_MAYEXEC | VM_MAYSHARE) == 0xd0);
	CHECK(FAULT_FLAG_RETRY_NOWAIT == 0x08 && (FAULT_FLAG_ALLOW_RETRY & FAULT_FLAG_WRITE) == 0);
	CHECK(offsetof(struct vm_area_struct, vm_mm) > offsetof(struct vm_area_struct, vm_private_data));
	CHECK(current->mm == (struct mm_struct *)curproc->p_vmspace);

	/* kfree takes a const pointer, resource_size and resource_contains too, timer_pending a const timer */
	{
		const char *cp = kstrdup("const text", GFP_KERNEL);
		const struct resource r1 = DEFINE_RES_MEM(0x1000, 0x1000), r2 = DEFINE_RES_MEM(0x1800, 0x100);
		const struct resource r3 = DEFINE_RES_MEM(0x1f80, 0x100);
		struct timer_list tm;
		const struct timer_list *ctm = &tm;

		CHECK(cp != NULL && strcmp(cp, "const text") == 0);
		kfree(cp);
		kfree((const void *)NULL);
		CHECK(resource_size(&r1) == 0x1000 && resource_size(&r2) == 0x100);
		CHECK(resource_contains(&r1, &r2) && !resource_contains(&r1, &r3) && !resource_contains(&r2, &r1));
		timer_setup(&tm, t_timer_noop, 0);	/* callout_setfunc takes no NULL function */
		CHECK(!timer_pending(ctm));
		callout_destroy(&tm.tl_shared.tl_callout);
	}

	/* MIPI DSI: pixel sizes, packet classes, the packet of a message */
	{
		struct mipi_dsi_packet pk;
		struct mipi_dsi_msg m;
		static const u8 two[2] = { 0x11, 0x22 };
		static const u8 five[5] = { 1, 2, 3, 4, 5 };
		int t;

		CHECK(mipi_dsi_pixel_format_to_bpp(MIPI_DSI_FMT_RGB888) == 24);
		CHECK(mipi_dsi_pixel_format_to_bpp(MIPI_DSI_FMT_RGB666) == 18 &&
		    mipi_dsi_pixel_format_to_bpp(MIPI_DSI_FMT_RGB666_PACKED) == 18);
		CHECK(mipi_dsi_pixel_format_to_bpp(MIPI_DSI_FMT_RGB565) == 16);
		CHECK(mipi_dsi_pixel_format_to_bpp((enum mipi_dsi_pixel_format)99) == -EINVAL);
		CHECK(mipi_dsi_packet_format_is_short(MIPI_DSI_DCS_SHORT_WRITE) && !mipi_dsi_packet_format_is_long(MIPI_DSI_DCS_SHORT_WRITE));
		CHECK(mipi_dsi_packet_format_is_long(MIPI_DSI_DCS_LONG_WRITE) && !mipi_dsi_packet_format_is_short(MIPI_DSI_DCS_LONG_WRITE));
		CHECK(mipi_dsi_packet_format_is_short(MIPI_DSI_SET_MAXIMUM_RETURN_PACKET_SIZE));
		CHECK(!mipi_dsi_packet_format_is_short(0x00) && !mipi_dsi_packet_format_is_long(0x00));
		for (t = 0; t < 256; t++)
			if (mipi_dsi_packet_format_is_short(t) && mipi_dsi_packet_format_is_long(t))
				break;
		CHECK(t == 256);
		/* a short packet: channel above the type, the data in the header, no payload */
		memset(&m, 0, sizeof(m));
		m.channel = 2;
		m.type = MIPI_DSI_GENERIC_SHORT_WRITE_2_PARAM;
		m.tx_buf = two;
		m.tx_len = 2;
		memset(&pk, 0xa5, sizeof(pk));
		CHECK(mipi_dsi_create_packet(&pk, &m) == 0);
		CHECK(pk.header[0] == ((2 << 6) | 0x23) && pk.header[1] == 0x11 && pk.header[2] == 0x22 && pk.header[3] == 0);
		CHECK(pk.payload_length == 0 && pk.payload == NULL && pk.size == 4);
		m.tx_len = 1;
		m.type = MIPI_DSI_DCS_SHORT_WRITE_PARAM;
		CHECK(mipi_dsi_create_packet(&pk, &m) == 0 && pk.header[1] == 0x11 && pk.header[2] == 0);
		m.tx_len = 0;
		m.type = MIPI_DSI_TURN_ON_PERIPHERAL;
		CHECK(mipi_dsi_create_packet(&pk, &m) == 0 && pk.header[0] == ((2 << 6) | 0x32) && pk.header[1] == 0 && pk.size == 4);
		m.tx_len = 3;
		CHECK(mipi_dsi_create_packet(&pk, &m) == -EINVAL);		/* too long for a short packet */
		/* a long packet: the length in bytes 1 and 2, the payload follows */
		m.type = MIPI_DSI_DCS_LONG_WRITE;
		m.tx_buf = five;
		m.tx_len = 5;
		m.channel = 3;
		CHECK(mipi_dsi_create_packet(&pk, &m) == 0);
		CHECK(pk.header[0] == (0xc0 | 0x39) && pk.header[1] == 5 && pk.header[2] == 0);
		CHECK(pk.payload == five && pk.payload_length == 5 && pk.size == 9);
		m.tx_len = 0x1234;
		CHECK(mipi_dsi_create_packet(&pk, &m) == 0 && pk.header[1] == 0x34 && pk.header[2] == 0x12);
		m.tx_len = 0x10000;
		CHECK(mipi_dsi_create_packet(&pk, &m) == -EINVAL);
		m.tx_len = 5;
		m.channel = 4;
		CHECK(mipi_dsi_create_packet(&pk, &m) == -EINVAL);		/* only four virtual channels */
		m.channel = 0;
		m.type = 0x00;
		CHECK(mipi_dsi_create_packet(&pk, &m) == -EINVAL);		/* a type that is neither */
		CHECK(MIPI_DCS_SET_DISPLAY_BRIGHTNESS == 0x51 && MIPI_DCS_WRITE_POWER_SAVE == 0x55);
	}

	t_deferred();
	t_memory();
	t_refused();
	t_pci();
	t_resource_flags();
	t_irq();
	t_work_after_destroy();
	t_dma();
#ifdef T618_LEAVE_TASKLET
	{
		/* see sys/modules/drmkms618_test/Makefile: a disabled tasklet stays queued, never freed */
		struct tasklet_struct *lt = kmem_zalloc(sizeof(*lt), KM_SLEEP);

		tasklet_setup(lt, t_tk_cb);
		tasklet_disable(lt);
		tasklet_schedule(lt);
	}
#endif
	t_unavail1();
	t_unavail2();
	t_unavail3();
	t_ko_pairs();
	t_xa_locked();
	t_firmware();
	t_fail += drm2_i915_glue_run();

	destroy_waitqueue_head(&q1);
	destroy_waitqueue_head(&t_vq);
	destroy_waitqueue_head(&t_q);
	if (t_fail != 0)
		printf("drm2-i915-layer-c: %d of %d checks FAILED\n", t_fail, t_run);
	else
		printf("drm2-i915-layer-c: %d checks, 0 failed\n", t_run);
	return t_fail;
}
