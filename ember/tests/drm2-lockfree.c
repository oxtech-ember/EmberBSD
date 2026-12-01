/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Kernel-side checks of the lifetime of locks in memory that the layer gives
 * back.  Linux has no lock accounting: an object holding a spinlock, a mutex,
 * a rwlock, a semaphore or a ww_mutex is freed with kfree and never told to
 * destroy them.  A kernel with LOCKDEBUG keeps a record per lock and stops at
 * the free of memory that holds a record ("allocation contains active lock")
 * or at the next init at the same address ("already initialized").  The
 * layer forgets the records of locks that are not held when it frees memory;
 * a lock that is held still stops the kernel.
 *
 * drm2_lockfree_run: every freeing function of the layer, no destroy.
 * drm2_lockfree_case: one check that must stop the kernel (module property
 * lockcase=n; run in a guest that is thrown away, the console is the proof).
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/cpu.h>
#include <sys/intr.h>
#include <sys/systm.h>

#include <uvm/uvm_extern.h>

#include <linux/err.h>
#include <linux/irq_work.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/rcupdate.h>
#include <linux/rwsem.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/vmalloc.h>
#include <linux/ww_mutex.h>

#include <drm/drm_device.h>
#include <drm/drm_drv.h>
#include <drm/drm_managed.h>

#include <drm618_deferred.h>

static int t_run, t_fail, t_again;

#define	CHECK(cond)	do {						\
	t_run++;							\
	if (!(cond)) {							\
		t_fail++;						\
		printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);	\
	}								\
} while (0)

struct t_obj {
	spinlock_t		sl;
	struct mutex		mu;
	rwlock_t		rw;
	struct rw_semaphore	rs;
	struct ww_mutex		ww;
	struct rcu_head		rcu;
	char			pad[16];
};

static struct ww_class t_ww_class_store = {
	.wwc_ticket = ATOMIC64_INIT(0),
};

static void
t_init(struct t_obj *o)
{

	spin_lock_init(&o->sl);
	mutex_init(&o->mu);
	rwlock_init(&o->rw);
	init_rwsem(&o->rs);
	ww_mutex_init(&o->ww, &t_ww_class_store);
}

/* The locks are used once, so that the records are in a state of use and not only of init. */
static void
t_use(struct t_obj *o)
{
	struct ww_acquire_ctx ctx;

	spin_lock(&o->sl);
	spin_unlock(&o->sl);
	mutex_lock(&o->mu);
	mutex_unlock(&o->mu);
	write_lock(&o->rw);
	write_unlock(&o->rw);
	down_write(&o->rs);
	up_write(&o->rs);
	ww_acquire_init(&ctx, &t_ww_class_store);
	CHECK(ww_mutex_lock(&o->ww, &ctx) == 0);
	ww_mutex_unlock(&o->ww);
	ww_acquire_fini(&ctx);
}

static const struct drm_driver t_driver = {
	.driver_features = DRIVER_GEM,
	.name = __UNCONST("t-lockfree"), .desc = __UNCONST("lock lifetime test"),
	.major = 1,
};

#define	ROUNDS	16

static void
t_ctor(void *p)
{

	t_init(p);
}

static void
t_dtor(void *p)
{
	struct t_obj *o = p;

	spin_lock_destroy(&o->sl);
	mutex_destroy(&o->mu);
	rwlock_destroy(&o->rw);
	destroy_rwsem(&o->rs);
	ww_mutex_destroy(&o->ww);
}

int	drm2_lockfree_run(void);
int	drm2_lockfree_case(int);

/*
 * The cache of the requests of i915: SLAB_TYPESAFE_BY_RCU, a constructor that sets a spinlock up, no destructor.  The objects
 * are given back by kmem_cache_free and stay constructed in the cache; when the cache lets go of them (a reclaim, the
 * destruction of the cache) the page allocator gets memory that still holds the records of the locks.  The reclaim and the
 * destruction must not stop a kernel with LOCKDEBUG, and the locks of an object that is handed out again must still be usable.
 */
static void
t_ctor_only(void *p)
{
	struct t_obj *o = p;

	spin_lock_init(&o->sl);
	mutex_init(&o->mu);
}

#define	T_CTOR_N	300

static void
t_ctor_nodtor(void)
{
	struct kmem_cache *kc;
	struct t_obj **v;
	int i, round;

	kc = kmem_cache_create("t_lockfree_r", sizeof(struct t_obj), 0, SLAB_TYPESAFE_BY_RCU, t_ctor_only);
	CHECK(kc != NULL);
	v = kmalloc_array(T_CTOR_N, sizeof(*v), GFP_KERNEL | __GFP_ZERO);
	CHECK(v != NULL);
	if (kc == NULL || v == NULL) {
		kfree(v);
		if (kc != NULL)
			kmem_cache_destroy(kc);
		return;
	}
	for (round = 0; round < 3; round++) {
		for (i = 0; i < T_CTOR_N; i++) {
			v[i] = kmem_cache_alloc(kc, GFP_KERNEL);
			CHECK(v[i] != NULL);
			if (v[i] == NULL)
				break;
			spin_lock(&v[i]->sl);			/* still constructed: usable without a new init */
			spin_unlock(&v[i]->sl);
			mutex_lock(&v[i]->mu);
			mutex_unlock(&v[i]->mu);
		}
		while (i-- > 0)
			kmem_cache_free(kc, v[i]);
		kmem_cache_shrink(kc);				/* the cache lets go of what it holds */
	}
	kmem_cache_destroy(kc);
	kfree(v);
	/* the memory that the pages had is used again by objects that are initialised the ordinary way */
	for (i = 0; i < 4; i++) {
		struct t_obj *o = kzalloc(sizeof(*o), GFP_KERNEL);

		CHECK(o != NULL);
		if (o != NULL) {
			t_init(o);
			t_use(o);
			kfree(o);
		}
	}
}

/*
 * The deferred free when there is no memory for a node: the object has locks (used), the free must not stop a kernel
 * with LOCKDEBUG, and the object is really freed (the memory is used again by an object that is initialised).
 */
static void
t_rcu_nonode(void)
{
	struct t_obj *o;
	int i;

	for (i = 0; i < ROUNDS; i++) {
		o = kzalloc(sizeof(*o), GFP_KERNEL);
		CHECK(o != NULL);
		if (o == NULL)
			break;
		t_init(o);
		t_use(o);
		drm618_kfree_rcu_nonode(&o->rcu, o);
	}
	rcu_barrier();
	for (i = 0; i < 4; i++) {
		o = kzalloc(sizeof(*o), GFP_KERNEL);
		CHECK(o != NULL);
		if (o != NULL) {
			t_init(o);
			t_use(o);
			kfree(o);
		}
	}
}

/*
 * The module of the layer goes with deferred frees queued: the callbacks are code of the module, so the unload waits for
 * them.  Many objects go to kfree_rcu and the wait that the unload makes is run: nothing may be queued after it.
 */
static void
t_rcu_wait(void)
{
	struct t_obj *o;
	unsigned queued;
	int i;

	for (i = 0; i < 50000; i++) {
		o = kzalloc(sizeof(*o), GFP_KERNEL);
		CHECK(o != NULL);
		if (o == NULL)
			break;
		t_init(o);
		kfree_rcu(o, rcu);
	}
	queued = drm618_kfree_rcu_pending;
	drm618_kfree_rcu_wait();
	CHECK(drm618_kfree_rcu_pending == 0);
	printf("drm2-lockfree: deferred frees still queued before the wait: %u\n", queued);
}

/* kfree_rcu in the callback of an irq_work, which runs in a softint (the driver does it: i915_sw_fence.c) */
static struct t_obj *t_softint_obj;
static bool t_softint_ran;

static void
t_rcu_softint_cb(struct irq_work *iw)
{

	t_softint_ran = cpu_softintr_p();
	kfree_rcu(t_softint_obj, rcu);
}

static void
t_rcu_softint(void)
{
	static struct irq_work iw;
	int i;

	init_irq_work(&iw, t_rcu_softint_cb);
	for (i = 0; i < 100; i++) {
		t_softint_obj = kzalloc(sizeof(*t_softint_obj), GFP_KERNEL);
		CHECK(t_softint_obj != NULL);
		if (t_softint_obj == NULL)
			return;
		t_init(t_softint_obj);
		t_softint_ran = false;
		CHECK(irq_work_queue(&iw));
		irq_work_sync(&iw);
		CHECK(t_softint_ran);
	}
	drm618_kfree_rcu_wait();
	CHECK(drm618_kfree_rcu_pending == 0);
}

/* modload -i rcupend=n: n objects with locks go to kfree_rcu and the module returns at once (the core is unloaded next) */
int	drm2_lockfree_rcupend(int);

int
drm2_lockfree_rcupend(int n)
{
	struct t_obj *o;
	int i;

	for (i = 0; i < n; i++) {
		o = kzalloc(sizeof(*o), GFP_KERNEL);
		if (o == NULL)
			return ENOMEM;
		t_init(o);
		t_use(o);
		kfree_rcu(o, rcu);
	}
	printf("drm2-lockfree: %d objects queued for kfree_rcu, %u with a node of the layer\n", n, drm618_kfree_rcu_pending);
	return 0;
}

int
drm2_lockfree_run(void)
{
	struct t_obj *o, *first;
	struct kmem_cache *kc, *kcc;
	struct drm_device *dev;
	int i, same;

	t_run = t_fail = 0;

	/* 1. kfree: rounds of allocate, init, use, free; the next round inits at the address of the last */
	same = 0; first = NULL;
	for (i = 0; i < ROUNDS; i++) {
		o = kzalloc(sizeof(*o), GFP_KERNEL);
		CHECK(o != NULL);
		if (o == NULL)
			break;
		if (i == 0)
			first = o;
		else if (o == first)
			same++;
		t_init(o);
		t_use(o);
		kfree(o);
	}
	t_again += same;			/* how often the allocator handed the address out again: information, not a check (it depends on the allocator) */

	/* 1b. krealloc: the old block goes inside, with the locks that sit in it, no destroy; the contents arrive in the new one */
	for (i = 0; i < ROUNDS; i++) {
		struct t_obj *n;

		o = kzalloc(sizeof(*o), GFP_KERNEL);
		CHECK(o != NULL);
		if (o == NULL)
			break;
		t_init(o);
		t_use(o);
		o->pad[3] = 42;
		n = krealloc(o, sizeof(*o) + 4096, GFP_KERNEL | __GFP_ZERO);
		CHECK(n != NULL && n->pad[3] == 42 && ((char *)n)[sizeof(*o) + 100] == 0);
		if (n == NULL) {
			kfree(o);
			break;
		}
		kfree(n);
	}
	CHECK(krealloc(NULL, 64, GFP_KERNEL) != NULL);

	/* 2. kvfree and vfree */
	for (i = 0; i < ROUNDS; i++) {
		o = kvzalloc(sizeof(*o), GFP_KERNEL);
		CHECK(o != NULL);
		if (o == NULL)
			break;
		t_init(o);
		t_use(o);
		kvfree(o);
	}
	for (i = 0; i < ROUNDS; i++) {
		o = vzalloc(sizeof(*o));
		CHECK(o != NULL);
		if (o == NULL)
			break;
		t_init(o);
		t_use(o);
		vfree(o);
	}

	/* 3. kfree_rcu: the free is deferred to the end of a grace period */
	for (i = 0; i < ROUNDS; i++) {
		o = kzalloc(sizeof(*o), GFP_KERNEL);
		CHECK(o != NULL);
		if (o == NULL)
			break;
		t_init(o);
		t_use(o);
		kfree_rcu(o, rcu);
	}
	rcu_barrier();
	o = kzalloc(sizeof(*o), GFP_KERNEL);
	CHECK(o != NULL);
	if (o != NULL) {
		t_init(o);		/* an address that may be one of the freed ones */
		t_use(o);
		kfree(o);
	}

	/* 4. a cache without constructor: the objects are initialised after the allocation */
	kc = kmem_cache_create("t_lockfree", sizeof(struct t_obj), 0, 0, NULL);
	CHECK(kc != NULL);
	if (kc != NULL) {
		same = 0; first = NULL;
		for (i = 0; i < ROUNDS; i++) {
			o = kmem_cache_zalloc(kc, GFP_KERNEL);
			CHECK(o != NULL);
			if (o == NULL)
				break;
			if (i == 0)
				first = o;
			else if (o == first)
				same++;
			t_init(o);
			t_use(o);
			kmem_cache_free(kc, o);
		}
		t_again += same;
		kmem_cache_destroy(kc);
	}

	/*
	 * 5. a cache with constructor and destructor: the locks belong to the constructed object and
	 * stay valid across free and allocation (no re-init, still usable), the destructor ends them.
	 */
	kcc = kmem_cache_create_dtor("t_lockfree_c", sizeof(struct t_obj), 0, 0, t_ctor, t_dtor);
	CHECK(kcc != NULL);
	if (kcc != NULL) {
		for (i = 0; i < ROUNDS; i++) {
			o = kmem_cache_alloc(kcc, GFP_KERNEL);
			CHECK(o != NULL);
			if (o == NULL)
				break;
			t_use(o);	/* a lock whose record was dropped by the free would stop the kernel here */
			kmem_cache_free(kcc, o);
		}
		kmem_cache_destroy(kcc);
	}

	/* 5c. the wait for the deferred frees before the module goes */
	t_rcu_wait();
	t_rcu_softint();

	/* 5a. kfree_rcu without a node */
	t_rcu_nonode();

	/* 5b. a cache with a constructor and no destructor, as the driver has it */
	t_ctor_nodtor();

	/* 6. managed memory of the device: freed by drmm_kfree, and by the release of the device */
	dev = drm_dev_alloc(&t_driver, root_device);
	CHECK(!IS_ERR(dev));
	if (!IS_ERR(dev)) {
		for (i = 0; i < ROUNDS; i++) {
			o = drmm_kzalloc(dev, sizeof(*o), GFP_KERNEL);
			CHECK(o != NULL);
			if (o == NULL)
				break;
			t_init(o);
			t_use(o);
			drmm_kfree(dev, o);
		}
		for (i = 0; i < 4; i++) {
			o = drmm_kzalloc(dev, sizeof(*o), GFP_KERNEL);
			CHECK(o != NULL);
			if (o == NULL)
				break;
			t_init(o);
			t_use(o);
		}
		drm_dev_put(dev);	/* the four go with the device */
		dev = NULL;
		o = kzalloc(sizeof(*o), GFP_KERNEL);
		CHECK(o != NULL);
		if (o != NULL) {
			t_init(o);
			kfree(o);
		}
	}

	/* 7. a page of the kernel with locks in it, given back as a page, as a page address, as an order 0 run */
	for (i = 0; i < ROUNDS; i++) {
		struct page *pg = alloc_page(GFP_KERNEL | __GFP_ZERO);

		CHECK(pg != NULL);
		if (pg == NULL)
			break;
		o = page_address(pg);
		t_init(o);
		t_use(o);
		if (i % 2 == 0)
			__free_page(pg);
		else
			__free_pages(pg, 0);
	}
	for (i = 0; i < ROUNDS; i++) {
		unsigned long a = __get_free_page(GFP_KERNEL | __GFP_ZERO);

		CHECK(a != 0);
		if (a == 0)
			break;
		o = (struct t_obj *)a;
		t_init(o);
		t_use(o);
		free_page(a);
	}
	o = kzalloc(sizeof(*o), GFP_KERNEL);
	CHECK(o != NULL);
	if (o != NULL) {
		t_init(o);
		kfree(o);
	}

#ifdef T618_LOCKDEBUG_KERNEL
	printf("drm2-lockfree: kernel with LOCKDEBUG: a lock record that is not dropped stops the kernel (cases 1 to 4, 7 and 8 are the controls that must stop it, 5 and 6 are checks that must not)\n");
#else
	printf("drm2-lockfree: kernel WITHOUT LOCKDEBUG: no lock records exist, so the checks of the kernel are empty here; what is "
	    "checked is the behaviour of the layer (contents, reuse, locks usable)\n");
#endif
	printf("drm2-lockfree: the allocator handed the same address out again %d times\n", t_again);
	if (t_fail != 0)
		printf("drm2-lockfree: %d of %d checks FAILED\n", t_fail, t_run);
	else
		printf("drm2-lockfree: %d checks, 0 failed\n", t_run);
	return t_fail;
}

/* Checks that must stop a kernel with LOCKDEBUG; on any other kernel they only return. */
int
drm2_lockfree_case(int n)
{
	struct t_obj *o;
	struct kmem_cache *kc;

	o = kzalloc(sizeof(*o), GFP_KERNEL);
	if (o == NULL)
		return ENOMEM;
	t_init(o);
	switch (n) {
	case 1:		/* a held mutex, freed by kfree */
		mutex_lock(&o->mu);
		printf("drm2-lockfree: case 1: kfree of memory with a held mutex\n");
		kfree(o);
		break;
	case 2:		/* a held write lock, freed by kmem_cache_free */
		kc = kmem_cache_create("t_lockfree_n", sizeof(struct t_obj), 0, 0, NULL);
		if (kc == NULL)
			return ENOMEM;
		kfree(o);
		o = kmem_cache_zalloc(kc, GFP_KERNEL);
		t_init(o);
		write_lock(&o->rw);
		printf("drm2-lockfree: case 2: kmem_cache_free of memory with a held rwlock\n");
		kmem_cache_free(kc, o);
		break;
	case 3:		/* the init of a lock that is live */
		printf("drm2-lockfree: case 3: mutex_init of a live mutex\n");
		mutex_init(&o->mu);
		break;
	case 4:		/* a held ww_mutex, freed by vfree */
		ww_mutex_lock(&o->ww, NULL);
		printf("drm2-lockfree: case 4: vfree of memory with a held ww_mutex\n");
		vfree(o);
		break;
	case 5:		/* a cache with a constructor and no destructor: shrink and destroy */
		kfree(o);
		printf("drm2-lockfree: case 5: shrink and destroy of a cache whose constructor sets locks up\n");
		t_ctor_nodtor();
		break;
	case 7:		/* the control: memory with a lock record freed by the kernel's own kmem_free still stops the kernel */
		{
			struct t_obj *k = kmem_alloc(sizeof(*k), KM_SLEEP);

			kfree(o);
			t_init(k);
			t_use(k);
			printf("drm2-lockfree: case 7: kmem_free of memory with fresh locks\\n");
			kmem_free(k, sizeof(*k));
		}
		break;
	case 8:		/* a lock held for reading, freed by kfree */
		down_read(&o->rs);
		printf("drm2-lockfree: case 8: kfree of memory with a read held rwsem\\n");
		kfree(o);
		break;
	case 6:		/* kfree_rcu without a node, objects with locks */
		kfree(o);
		printf("drm2-lockfree: case 6: the deferred free of objects with locks when there is no memory for a node\\n");
		t_rcu_nonode();
		break;
	default:
		kfree(o);
		return EINVAL;
	}
	printf("drm2-lockfree: case %d did not stop the kernel\n", n);
	return 0;
}
