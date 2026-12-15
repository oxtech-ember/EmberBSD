/* SPDX-License-Identifier: BSD-2-Clause */
/* Exercise 6.18 registration and the actual native sysctl implementation. */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "drm_native_identity.h"

#define CHECK(e) do { \
	if (!(e)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #e); \
		abort(); \
	} \
} while (0)
#define __NetBSD__ 1
#define DRM618_NATIVE_IDENTITY 1
#define KASSERT CHECK
#define CTASSERT(x) _Static_assert(x, #x)
#undef __arraycount
#define __arraycount(a) (sizeof(a) / sizeof((a)[0]))
#define KM_SLEEP 0
#define CTLFLAG_PERMANENT 1
#define CTLTYPE_NODE 1
#define CTLTYPE_STRUCT 2
#define CTL_HW 6
#define CTL_CREATE -3
#define CTL_EOL -1
#define SYSCTL_DESCR(s) (s)
#define NODEVMAJOR -1
#define DRM_MINOR_PRIMARY 0
#define DRM_MINOR_RENDER 2
#define DRM_MINOR_ACCEL 3
#define DRIVER_MODESET 1
#define DRIVER_COMPUTE_ACCEL 2
#define WARN_ON(x) ((void)(x))
#define DRM_INFO(...) ((void)0)

typedef int devmajor_t;
struct sysctlnode {
	const char *sysctl_name;
	int sysctl_num;
	unsigned sysctl_clen;
	const struct sysctlnode *sysctl_child;
};
static bool tree_locked, parent_gone, lost_before_leaf;
static void sysctl_lock(bool write) { KASSERT(!tree_locked && !write); tree_locked = true; }
static void sysctl_unlock(void) { KASSERT(tree_locked); tree_locked = false; }
static int
sysctl_locate(void *l, const int *mib, unsigned len, const struct sysctlnode **node, int *ni)
{
	static const struct sysctlnode children[] = {
		{ "other", 10, 0, NULL }, { "drm2", 23, 0, NULL }
	};
	static struct sysctlnode hw = { "hw", CTL_HW, 0, children };

	KASSERT(tree_locked && !l && !*node && !ni && len == 1 && mib[0] == CTL_HW);
	hw.sysctl_clen = parent_gone ? 1 : 2;
	*node = &hw;
	return 0;
}
struct sysctllog { unsigned n; int minor[2]; };
struct drm_native_identity;
struct drm_minor { int index; };
struct drm_device;
struct drm_driver {
	int (*load)(struct drm_device *, unsigned long);
	void (*unload)(struct drm_device *);
};
struct drm_device {
	struct drm_native_identity *native_identity;
	struct drm_native_pci_record native_pci;
	struct drm_native_platform_record native_platform;
	struct drm_minor *primary, *render, *accel;
	const struct drm_driver *driver;
	struct { void *final_kfree; } managed;
	bool registered, unplugged;
};

static int create_count, fail_at, mode_error, load_error, unloads, allocated;
static bool fail_log_alloc;
static bool active[192];
static struct drm_native_pci_record *leaves[192];
static pthread_rwlock_t tree = PTHREAD_RWLOCK_INITIALIZER;
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER;
static bool teardown_waiting;
static int devsw_name2chr(const char *name, char *buf, size_t len) {
	CHECK(!strcmp(name, "drm") && buf == NULL && len == 0); return 180;
}
static void *kmem_zalloc(size_t n, int flags) {
	void *p;
	CHECK(!flags);
	p = calloc(1, n);
	CHECK(p != NULL);
	allocated++;
	return p;
}
static void kmem_free(void *p, size_t n) { (void)n; allocated--; free(p); }

static int
sysctl_createv(struct sysctllog **log, int cf,
    const struct sysctlnode **parent, const struct sysctlnode **result,
    int flags, int type, const char *name, const char *desc,
    void *func, uint64_t value, void *data, size_t len, ...)
{
	va_list ap;
	int minor;

	(void)desc;
	CHECK(!cf && !func && !value);
	if (++create_count == fail_at)
		return ENOMEM;
	if (type == CTLTYPE_NODE) {
		/* kern_sysctl rejects permanent nodes after boot. */
		if (!log && (flags & CTLFLAG_PERMANENT))
			return EPERM;
		KASSERT(log && !parent && !result && !flags && !data && !len);
		return 0;
	}
	KASSERT(type == CTLTYPE_STRUCT && !tree_locked && !parent && !flags);
	va_start(ap, len);
	KASSERT(va_arg(ap, int) == CTL_HW);
	KASSERT(va_arg(ap, int) == 23);
	KASSERT(va_arg(ap, int) == CTL_CREATE);
	va_end(ap);
	if (lost_before_leaf)
		return ENOENT;
	CHECK(len == 68 && sscanf(name, "identity%d", &minor) == 1);
	CHECK(minor >= 0 && minor < 192 && active[minor]);
	CHECK(pthread_rwlock_wrlock(&tree) == 0);
	CHECK(leaves[minor] == NULL);
	if (!*log) {
		*log = fail_log_alloc ? NULL : calloc(1, sizeof(**log));
		if (!*log) {
			CHECK(pthread_rwlock_unlock(&tree) == 0);
			return ENOMEM;
		}
	}
	(*log)->minor[(*log)->n++] = minor;
	leaves[minor] = data;
	CHECK(pthread_rwlock_unlock(&tree) == 0);
	return 0;
}

static void
sysctl_teardown(struct sysctllog **log)
{
	CHECK(pthread_mutex_lock(&gate) == 0);
	teardown_waiting = true;
	CHECK(pthread_cond_broadcast(&ready) == 0);
	CHECK(pthread_mutex_unlock(&gate) == 0);
	CHECK(pthread_rwlock_wrlock(&tree) == 0);
	if (*log) {
		for (unsigned i = 0; i < (*log)->n; i++)
			leaves[(*log)->minor[i]] = NULL;
		free(*log);
		*log = NULL;
	}
	CHECK(pthread_rwlock_unlock(&tree) == 0);
}

static int drm_minor_register(struct drm_device *d, int t) {
	struct drm_minor *m = t == DRM_MINOR_PRIMARY ? d->primary :
	    t == DRM_MINOR_RENDER ? d->render : d->accel;
	if (m) active[m->index] = true;
	return 0;
}
static void drm_minor_unregister(struct drm_device *d, int t) {
	struct drm_minor *m = t == DRM_MINOR_PRIMARY ? d->primary :
	    t == DRM_MINOR_RENDER ? d->render : d->accel;
	if (m) { CHECK(leaves[m->index] == NULL); active[m->index] = false; }
}
static bool drm_core_check_feature(struct drm_device *d, int f) { (void)d; return f == DRIVER_MODESET; }
static bool drm_dev_needs_global_mutex(struct drm_device *d) { (void)d; return false; }
static int drm_global_mutex;
static void mutex_lock(int *p) { (void)p; }
static void mutex_unlock(int *p) { (void)p; }
static void drm_mode_config_validate(struct drm_device *d) { (void)d; }
static void accel_debugfs_register(struct drm_device *d) { (void)d; }
static void drm_debugfs_dev_register(struct drm_device *d) { (void)d; }
static void drm_debugfs_dev_fini(struct drm_device *d) { (void)d; }
static int create_compat_control_link(struct drm_device *d) { (void)d; return 0; }
static void remove_compat_control_link(struct drm_device *d) { (void)d; }
static void drm_dev_synchronize_unplug(struct drm_device *d) { d->unplugged = true; }
static int drm_modeset_register_all(struct drm_device *d) { CHECK(d->registered); return mode_error; }
static void drm_modeset_unregister_all(struct drm_device *d) { (void)d; }
static void drm_panic_register(struct drm_device *d) { (void)d; }
static void drm_panic_unregister(struct drm_device *d) { (void)d; }
static void drm_client_dev_unregister(struct drm_device *d) { (void)d; }
static int load(struct drm_device *d, unsigned long f) { CHECK(d->registered && !f); return load_error; }
static void unload(struct drm_device *d) { CHECK(!d->native_identity); unloads++; }

#include "identity-body.h"
#include "core-body.h"

static void *unregister_thread(void *p) { drm_dev_unregister(p); return NULL; }

int
main(void)
{
	struct drm_minor primary = { .index = 3 }, render = { .index = 140 };
	const struct drm_driver driver = { .load = load, .unload = unload };
	struct drm_device dev = { .primary = &primary, .render = &render, .driver = &driver,
	    .managed = { .final_kfree = &dev } };
	pthread_t thread;
	int before_unloads;

	dev.native_pci = (struct drm_native_pci_record) {
	    .version = 1, .length = 68, .flags = DRM_NATIVE_REVISION, .bus_type = 1,
	    .domain = 0, .bus = 1, .device = 0, .function = 0,
	    .vendor = 0x10de, .product = 0x2c18, .subvendor = 0x1462,
	    .subproduct = 0x1234, .revision = 0xa1
	};
	/* Another device removes the shared parent on either side of lookup. */
	parent_gone = true;
	CHECK(drm_dev_register(&dev, 0) == -ENOENT);
	CHECK(!tree_locked && !allocated && !active[3] && !active[140]);
	parent_gone = false;
	lost_before_leaf = true;
	CHECK(drm_dev_register(&dev, 0) == -ENOENT);
	CHECK(!tree_locked && !allocated && !active[3] && !active[140]);
	lost_before_leaf = false;
	CHECK(drm_dev_register(&dev, 0) == 0);
	CHECK(leaves[3] != NULL && leaves[140] != NULL);
	CHECK(leaves[3] == leaves[140] && leaves[140]->vendor == 0x10de);
	CHECK(leaves[140]->product == 0x2c18 && leaves[140]->bus == 1);
	CHECK(leaves[140]->primary_major == 180 && leaves[140]->primary_minor == 3);
	CHECK(leaves[140]->render_major == 180 && leaves[140]->render_minor == 140);
	dev.native_pci.product = 0x9999;
	CHECK(leaves[140]->product == 0x2c18);
	CHECK(pthread_rwlock_rdlock(&tree) == 0);
	teardown_waiting = false;
	CHECK(pthread_create(&thread, NULL, unregister_thread, &dev) == 0);
	CHECK(pthread_mutex_lock(&gate) == 0);
	while (!teardown_waiting) CHECK(pthread_cond_wait(&ready, &gate) == 0);
	CHECK(leaves[140]->product == 0x2c18 && allocated == 1);
	CHECK(pthread_mutex_unlock(&gate) == 0);
	CHECK(pthread_rwlock_unlock(&tree) == 0);
	CHECK(pthread_join(thread, NULL) == 0);
	CHECK(!leaves[3] && !leaves[140] && !allocated);
	create_count = 0;
	fail_log_alloc = true;
	before_unloads = unloads;
	CHECK(drm_dev_register(&dev, 0) == -ENOMEM);
	CHECK(unloads == before_unloads + 1);
	CHECK(!leaves[3] && !leaves[140] && !active[3] && !active[140] && !allocated);
	fail_log_alloc = false;
	create_count = 0;
	fail_at = 3;
	before_unloads = unloads;
	CHECK(drm_dev_register(&dev, 0) == -ENOMEM);
	CHECK(unloads == before_unloads + 1);
	CHECK(!leaves[3] && !leaves[140] && !active[3] && !active[140] && !allocated);
	fail_at = 0;
	create_count = 0;
	mode_error = -EIO;
	before_unloads = unloads;
	CHECK(drm_dev_register(&dev, 0) == -EIO);
	CHECK(unloads == before_unloads + 1);
	CHECK(!leaves[3] && !leaves[140] && !active[3] && !active[140] && !allocated);
	mode_error = 0;
	load_error = -EIO;
	before_unloads = unloads;
	CHECK(drm_dev_register(&dev, 0) == -EIO);
	CHECK(unloads == before_unloads);
	CHECK(!leaves[3] && !leaves[140] && !allocated);
	load_error = 0;
	create_count = 0;
	CHECK(drm_dev_register(&dev, 0) == 0 && leaves[140]->product == 0x9999);
	drm_dev_unregister(&dev);
	dev.native_pci.version = 0;
	CHECK(drm_dev_register(&dev, 0) == 0 && !dev.native_identity);
	drm_dev_unregister(&dev);
	CHECK(!leaves[3] && !leaves[140] && !allocated);
	puts("PASS: DRM 6.18 native identity lifecycle and failure unwind");
	return 0;
}
