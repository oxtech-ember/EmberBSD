/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the uses in dist618/drm/i915 (i915_sysfs.c, gt/intel_gt_sysfs.c, gt/intel_gt_sysfs_pm.c,
 * i915_perf.c, gt/uc/intel_guc_log.c, gt/uc/intel_huc.c, i915_driver.c) and what they do with the results, the layer headers;
 * the GPL original was not read.
 *
 * What a system without sysfs, sysctl nodes of a driver, relay channels and bus notifiers can say.  Nothing is registered and nothing
 * pretends to be: a registration is refused with the error that the driver reads as failure and goes on (it writes a warning or keeps
 * running without the file), once on the console for each call (drm618_refused.h).
 *
 *   kobject_*              a kobject is a count, a name and a release: init, add, init_and_add, create_and_add, put and the release
 *                          are real; the name is made from the format of the add as in Linux (the driver tells its directories
 *                          apart by it: is_object_gt) and given back at the release
 *                          (an add succeeds, said once: the driver puts the object at its unregister, and an add that refused
 *                          would be a second put); the nodes are not made (sysfs_create_*), uevents are refused (-ENODEV)
 *   sysfs_*, bin files     creation refused (-ENODEV); removal of what was never made is nothing
 *   sysctl                 register_sysctl gives NULL (Linux's failure: the perf code of the driver goes on without its node),
 *                          unregister_sysctl_table(NULL) is nothing, the handler is never reached and refuses
 *   anon_inode_getfd       -EOPNOTSUPP (the perf stream of the driver is a user interface: not here)
 *   relay                  relay_open gives NULL; what takes that NULL is nothing (only the GuC log, with the GuC)
 *   bus notifiers          register refused (-ENODEV), unregister -ENOENT
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/systm.h>

#include <linux/errno.h>
#include <linux/kobject.h>
#include <linux/mei_aux.h>
#include <linux/slab.h>
#include <sys/atomic.h>
#include <linux/sysfs.h>

#include <drm618_refused.h>
#include <i915drm618_compat.h>
#include <i915drm618_dev.h>

/* ---- kobjects ------------------------------------------------------------------------- */

static ssize_t
kobj_sysfs_show(struct kobject *kobj __unused, struct attribute *attr __unused, char *buf __unused)
{

	DRM618_REFUSE("no sysfs: a node cannot be read");
	return -EIO;
}

static ssize_t
kobj_sysfs_store(struct kobject *kobj __unused, struct attribute *attr __unused, const char *buf __unused,
    size_t count __unused)
{

	DRM618_REFUSE("no sysfs: a node cannot be written");
	return -EIO;
}

const struct sysfs_ops kobj_sysfs_ops = {
	.show = kobj_sysfs_show,
	.store = kobj_sysfs_store,
};

const char power_group_name[] = "power";

/* the kobjects that kobject_create_and_add made and that are not yet released (read by the checks) */
unsigned drm618_kobject_live;

void
kobject_init(struct kobject *kobj, const struct kobj_type *ktype)
{

	kobj->name = NULL;
	kobj->name_made = NULL;
	kobj->parent = NULL;
	kobj->ktype = ktype;
	kref_init(&kobj->kref);
}

static void
kobject_release(struct kref *kref)
{
	struct kobject *kobj = container_of(kref, struct kobject, kref);
	char *name = kobj->name_made;	/* the release may free the kobject: the name is taken first */

	if (kobj->ktype != NULL && kobj->ktype->release != NULL)
		(*kobj->ktype->release)(kobj);
	kfree(name);
}

void
kobject_put(struct kobject *kobj)
{

	if (kobj == NULL || IS_ERR(kobj))
		return;
	kref_put(&kobj->kref, kobject_release);
}

/*
 * A kobject that is added is a count and a release, as in Linux, and has no node: the add succeeds and says once that
 * there is no interface in sysfs.  The drivers pair it with a put at the unregister (and some put once more after a
 * failed add), so that an add that refused would put twice.  The parent is not referenced: there is no tree.  What the
 * driver hands to the tree (the engine directories of i915) is not given back by anyone, as in Linux.
 */
static int
kobject_vadd(struct kobject *kobj, struct kobject *parent, const char *fmt, va_list ap)
{
	char *name;

	name = kvasprintf(GFP_KERNEL, fmt, ap);
	if (name == NULL)
		return -ENOMEM;
	DRM618_NOTE("no sysfs: a kobject is a count, a name and a release, it has no node");
	kfree(kobj->name_made);			/* a second add renames it */
	kobj->name = kobj->name_made = name;
	kobj->parent = parent;
	return 0;
}

int
kobject_add(struct kobject *kobj, struct kobject *parent, const char *fmt, ...)
{
	va_list ap;
	int error;

	va_start(ap, fmt);
	error = kobject_vadd(kobj, parent, fmt, ap);
	va_end(ap);
	return error;
}

int
kobject_init_and_add(struct kobject *kobj, const struct kobj_type *ktype, struct kobject *parent,
    const char *fmt, ...)
{
	va_list ap;
	int error;

	kobject_init(kobj, ktype);
	va_start(ap, fmt);
	error = kobject_vadd(kobj, parent, fmt, ap);
	va_end(ap);
	return error;
}

static void
kobject_dyn_release(struct kobject *kobj)
{

	atomic_dec_uint(&drm618_kobject_live);
	kfree(kobj);
}

static const struct kobj_type kobject_dyn_type = {
	.release = kobject_dyn_release,
	.sysfs_ops = &kobj_sysfs_ops,
};

struct kobject *
kobject_create_and_add(const char *name, struct kobject *parent)
{
	struct kobject *kobj;

	kobj = kzalloc(sizeof(*kobj), GFP_KERNEL);
	if (kobj == NULL)
		return NULL;
	kobject_init(kobj, &kobject_dyn_type);
	atomic_inc_uint(&drm618_kobject_live);
	if (kobject_add(kobj, parent, "%s", name) != 0) {
		kobject_put(kobj);
		return NULL;
	}
	return kobj;
}

int
kobject_uevent_env(struct kobject *kobj __unused, enum kobject_action action __unused, char *envp[] __unused)
{

	DRM618_REFUSE("no uevents");
	return -ENODEV;
}

/* ---- sysfs nodes -------------------------------------------------------------------------- */

int
sysfs_create_file(struct kobject *kobj __unused, const struct attribute *attr __unused)
{

	DRM618_REFUSE("no sysfs: a node is not made");
	return -ENODEV;
}

int
sysfs_create_files(struct kobject *kobj __unused, const struct attribute * const *attrs __unused)
{

	DRM618_REFUSE("no sysfs: nodes are not made");
	return -ENODEV;
}

int
sysfs_create_group(struct kobject *kobj __unused, const struct attribute_group *grp __unused)
{

	DRM618_REFUSE("no sysfs: a group of nodes is not made");
	return -ENODEV;
}

int
sysfs_merge_group(struct kobject *kobj __unused, const struct attribute_group *grp __unused)
{

	DRM618_REFUSE("no sysfs: a group of nodes is not merged");
	return -ENODEV;
}

void
sysfs_remove_group(struct kobject *kobj __unused, const struct attribute_group *grp __unused)
{

	/* none was made: nothing to remove */
}

int
device_create_bin_file(struct device *dev __unused, const struct bin_attribute *attr __unused)
{

	DRM618_REFUSE("no sysfs: a binary node is not made");
	return -ENODEV;
}

void
device_remove_bin_file(struct device *dev __unused, const struct bin_attribute *attr __unused)
{

	/* none was made: nothing to remove */
}

/* ---- sysctl, anonymous files, relay, bus notifiers -------------------------------------------- */

const int drm618_sysctl_zero = 0;
const int drm618_sysctl_one = 1;

struct ctl_table_header *
register_sysctl(const char *path __unused, const struct ctl_table *table __unused)
{

	DRM618_REFUSE("no sysctl nodes for the driver");
	return NULL;
}

void
unregister_sysctl_table(struct ctl_table_header *header __unused)
{

	/* the only table there can be is none: nothing to remove */
}

int
proc_dointvec_minmax(const struct ctl_table *table __unused, int write __unused, void *buf __unused,
    size_t *lenp __unused, loff_t *ppos __unused)
{

	DRM618_REFUSE("no sysctl nodes for the driver");
	return -EOPNOTSUPP;
}

int
anon_inode_getfd(const char *name __unused, const struct file_operations *fops __unused, void *priv __unused,
    int flags __unused)
{

	DRM618_REFUSE("no anonymous files for users");
	return -EOPNOTSUPP;
}

struct rchan *
relay_open(const char *base __unused, struct dentry *parent __unused, size_t subbuf_size __unused,
    size_t n_subbufs __unused, const struct rchan_callbacks *cb __unused, void *priv __unused)
{

	DRM618_REFUSE("no relay channels");
	return NULL;
}

void
relay_close(struct rchan *chan __unused)
{

	/* only a channel that was opened is closed: none was */
}

void
relay_flush(struct rchan *chan __unused)
{

}

void *
relay_reserve(struct rchan *chan __unused, size_t length __unused)
{

	return NULL;		/* no channel: no room (relay_open said so) */
}

bool
relay_buf_full(struct rchan_buf *buf __unused)
{

	return false;
}

int
bus_register_notifier(const struct bus_type *bus __unused, struct notifier_block *nb __unused)
{

	DRM618_REFUSE("no bus notifiers");
	return -ENODEV;
}

int
bus_unregister_notifier(const struct bus_type *bus __unused, struct notifier_block *nb __unused)
{

	DRM618_REFUSE("a bus notifier that was never registered");
	return -ENOENT;
}
