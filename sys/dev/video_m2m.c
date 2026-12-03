/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

/* Cloned video(4) file descriptions for opt-in memory-to-memory backends. */
#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/device.h>
#include <sys/fcntl.h>
#include <sys/file.h>
#include <sys/filedesc.h>
#include <sys/ioctl.h>
#include <sys/kauth.h>
#include <sys/kmem.h>
#include <sys/mman.h>
#include <sys/mutex.h>
#include <sys/once.h>
#include <sys/poll.h>
#include <sys/proc.h>
#include <sys/queue.h>
#include <sys/rwlock.h>
#include <sys/stat.h>
#include <sys/workqueue.h>
#include <uvm/uvm_extern.h>

#include <dev/video_if.h>
#include <dev/video_m2mvar.h>

struct video_m2m_file {
	LIST_ENTRY(video_m2m_file) link;
	struct video_m2m_node *node;
	void *session;
	dev_t dev;
};

/*
 * gate readers may enter different sessions concurrently. A detach writer
 * runs after deactivate has woken blocking callbacks. lock protects the
 * open-file list; it is never held during callbacks. The publication lock
 * protects acquiring the first file reference against device removal.
 * The node can outlive the device, but it retains no backend pointers then.
 */
struct video_m2m_node {
	krwlock_t gate;
	kmutex_t lock;
	unsigned refs;
	unsigned dying;
	struct work deactivate;
	LIST_HEAD(, video_m2m_file) files;
	const struct video_m2m_hw_if *ops;
	void *hw;
};

static kmutex_t publication_lock;
static struct workqueue *deactivate_queue;

static void
m2m_deactivate_work(struct work *work, void *arg)
{
	struct video_m2m_node *n =
	    container_of(work, struct video_m2m_node, deactivate);
	n->ops->deactivate(n->hw);
}

static int
m2m_init_once(void)
{
	int error = workqueue_create(&deactivate_queue, "videom2m",
	    m2m_deactivate_work, NULL, PRI_NONE, IPL_HIGH, WQ_MPSAFE);
	if (!error)
		mutex_init(&publication_lock, MUTEX_DEFAULT, IPL_HIGH);
	return error;
}

int
video_m2m_init(void)
{
	static ONCE_DECL(control);
	return RUN_ONCE(&control, m2m_init_once);
}

struct video_m2m_node *
video_m2m_node_create(const struct video_m2m_hw_if *ops, void *hw)
{
	struct video_m2m_node *n = kmem_zalloc(sizeof(*n), KM_SLEEP);
	rw_init(&n->gate);
	mutex_init(&n->lock, MUTEX_DEFAULT, IPL_NONE);
	LIST_INIT(&n->files);
	n->refs = 1;
	n->ops = ops;
	n->hw = hw;
	return n;
}

struct video_m2m_node *
video_m2m_node_get(struct video_m2m_node **published)
{
	mutex_enter(&publication_lock);
	struct video_m2m_node *n = *published;
	if (n != NULL)
		atomic_inc_uint(&n->refs);
	mutex_exit(&publication_lock);
	return n;
}

void
video_m2m_node_rele(struct video_m2m_node *n)
{
	bool last = atomic_dec_uint_nv(&n->refs) == 0;
	if (last) {
		KASSERT(LIST_EMPTY(&n->files));
		KASSERT(n->ops == NULL);
		mutex_destroy(&n->lock);
		rw_destroy(&n->gate);
		kmem_free(n, sizeof(*n));
	}
}

static bool
m2m_enter(struct video_m2m_node *n)
{
	rw_enter(&n->gate, RW_READER);
	bool ok = !atomic_load_relaxed(&n->dying);
	if (!ok)
		rw_exit(&n->gate);
	return ok;
}

static int
m2m_ioctl(file_t *fp, u_long cmd, void *data)
{
	struct video_m2m_file *f = fp->f_data;
	struct video_m2m_node *n = f->node;
	if (!m2m_enter(n))
		return ENXIO;
	/* FIONBIO already updated f_flag; the backend sees it on every call. */
	int error = cmd == FIONBIO ? 0 :
	    n->ops->ioctl(f->session, cmd, data, fp->f_flag);
	rw_exit(&n->gate);
	return error;
}

static int
m2m_poll(file_t *fp, int events)
{
	struct video_m2m_file *f = fp->f_data;
	struct video_m2m_node *n = f->node;
	if (!m2m_enter(n))
		return POLLHUP | POLLERR;
	int ready = n->ops->poll(f->session, events, curlwp);
	rw_exit(&n->gate);
	return ready;
}

static void
m2m_restart(file_t *fp)
{
	struct video_m2m_file *f = fp->f_data;
	struct video_m2m_node *n = f->node;
	if (!m2m_enter(n))
		return;
	if (n->ops->restart != NULL)
		n->ops->restart(f->session);
	rw_exit(&n->gate);
}

static int
m2m_stat(file_t *fp, struct stat *st)
{
	const struct video_m2m_file *f = fp->f_data;
	memset(st, 0, sizeof(*st));
	st->st_dev = st->st_rdev = f->dev;
	st->st_mode = S_IFCHR;
	st->st_uid = kauth_cred_geteuid(fp->f_cred);
	st->st_gid = kauth_cred_getegid(fp->f_cred);
	return 0;
}

static int
m2m_mmap(file_t *fp, off_t *off, size_t len, int prot, int *flags,
    int *advice, struct uvm_object **obj, int *maxprot)
{
	struct video_m2m_file *f = fp->f_data;
	struct video_m2m_node *n = f->node;
	if ((*flags & (MAP_SHARED | MAP_PRIVATE)) != MAP_SHARED || *off < 0)
		return EINVAL;
	if ((prot & ~(PROT_READ | PROT_WRITE)) != 0 ||
	    ((prot & PROT_READ) && !(fp->f_flag & FREAD)) ||
	    ((prot & PROT_WRITE) && !(fp->f_flag & FWRITE)))
		return EACCES;
	if (!m2m_enter(n))
		return ENXIO;
	*obj = NULL;
	int error = n->ops->mmap(f->session, off, len, prot, obj);
	if (!error && *obj == NULL)
		error = EINVAL;
	if (!error) {
		KASSERT(*off >= 0 && (*off & PAGE_MASK) == 0);
		*maxprot = prot;
		*advice = UVM_ADV_RANDOM;
	}
	rw_exit(&n->gate);
	return error;
}

static int
m2m_close(file_t *fp)
{
	struct video_m2m_file *f = fp->f_data;
	struct video_m2m_node *n = f->node;
	rw_enter(&n->gate, RW_READER);
	mutex_enter(&n->lock);
	LIST_REMOVE(f, link);
	mutex_exit(&n->lock);
	if (n->ops != NULL)
		n->ops->close(f->session);
	rw_exit(&n->gate);
	kmem_free(f, sizeof(*f));
	video_m2m_node_rele(n);
	return 0;
}

static const struct fileops video_m2m_fops = {
	.fo_name = "video-m2m",
	.fo_read = fbadop_read,
	.fo_write = fbadop_write,
	.fo_ioctl = m2m_ioctl,
	.fo_fcntl = fnullop_fcntl,
	.fo_poll = m2m_poll,
	.fo_stat = m2m_stat,
	.fo_close = m2m_close,
	.fo_kqfilter = fnullop_kqfilter,
	.fo_restart = m2m_restart,
	.fo_mmap = m2m_mmap,
};

int
video_m2m_node_open(struct video_m2m_node *n, dev_t dev, int flags)
{
	file_t *fp;
	int fd, error;
	error = fd_allocfile(&fp, &fd);
	if (error)
		return error;
	struct video_m2m_file *f = kmem_zalloc(sizeof(*f), KM_SLEEP);
	f->node = n;
	f->dev = dev;
	if (m2m_enter(n)) {
		error = n->ops->open(n->hw, flags, &f->session);
		if (!error) {
			mutex_enter(&n->lock);
			if (atomic_load_relaxed(&n->dying)) {
				error = ENXIO;
			} else {
				atomic_inc_uint(&n->refs);
				LIST_INSERT_HEAD(&n->files, f, link);
			}
			mutex_exit(&n->lock);
			if (error)
				n->ops->close(f->session);
		}
		rw_exit(&n->gate);
	} else {
		error = ENXIO;
	}
	if (error) {
		kmem_free(f, sizeof(*f));
		fd_abort(curproc, fp, fd);
		return error;
	}
	return fd_clone(fp, fd, flags, &video_m2m_fops, f);
}

/* Autoconfiguration may call ca_activate at splhigh. */
static void
m2m_mark_dying(struct video_m2m_node *n)
{
	KASSERT(mutex_owned(&publication_lock));
	if (n != NULL && !atomic_load_relaxed(&n->dying)) {
		atomic_store_relaxed(&n->dying, 1);
		workqueue_enqueue(deactivate_queue, &n->deactivate, NULL);
	}
}

void
video_m2m_node_deactivate(struct video_m2m_node **published)
{
	mutex_enter(&publication_lock);
	m2m_mark_dying(*published);
	mutex_exit(&publication_lock);
}

void
video_m2m_node_detach(struct video_m2m_node **published)
{
	struct video_m2m_file *f;
	mutex_enter(&publication_lock);
	struct video_m2m_node *n = *published;
	*published = NULL;
	m2m_mark_dying(n);
	mutex_exit(&publication_lock);
	workqueue_wait(deactivate_queue, &n->deactivate);
	rw_enter(&n->gate, RW_WRITER);
	LIST_FOREACH(f, &n->files, link) {
		n->ops->close(f->session);
		f->session = NULL;
	}
	n->ops = NULL;
	n->hw = NULL;
	rw_exit(&n->gate);
	video_m2m_node_rele(n);
}
