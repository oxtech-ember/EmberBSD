/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#include <sys/param.h>
#include <sys/condvar.h>
#include <sys/device.h>
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/kmem.h>
#include <sys/mutex.h>
#include <sys/poll.h>
#include <sys/queue.h>
#include <sys/select.h>
#include <sys/systm.h>
#include <sys/workqueue.h>

#include <dev/video_if.h>
#include <dev/ic/cixvpu_m2m_config.h>
#include <dev/ic/cixvpu_m2m_ctrl.h>
#include <dev/ic/cixvpu_m2m_frontend.h>
#include <dev/ic/cixvpu_m2m_transfer.h>

LIST_HEAD(cixvpu_file_list, cixvpu_m2m_file);
struct cixvpu_m2m_frontend {
	const struct cixvpu_m2m_backend *ops;
	void *cookie;
	const struct cixvpu_m2m_format *layouts;
	size_t nlayouts;
	kmutex_t lock; /* lists, ID allocation and admission; precedes file lock */
	struct cixvpu_file_list live, held;
	struct workqueue *wq;
	uint64_t last_id;
	bool dying;
};

struct cixvpu_m2m_file {
	LIST_ENTRY(cixvpu_m2m_file) link;
	struct cixvpu_m2m_frontend *node;
	void *transport;
	kmutex_t lock;
	kcondvar_t cv;
	struct selinfo sel;
	struct work work;
	struct cixvpu_m2m_config cfg;
	struct cixvpu_m2m_ctrl ctrl;
	struct cixvpu_m2m_submission request;
	uint64_t restart, ready;
	int stream_error;
	bool dead, paused, quiescing, scheduled, submitting, retry, waiting;
};

static void
notify(struct cixvpu_m2m_file *f)
{
	selnotify(&f->sel, 0, 0);
	cv_broadcast(&f->cv);
}

static void
kick(struct cixvpu_m2m_file *f)
{
	struct cixvpu_m2m_mem *m = &f->cfg.mem;

	if (f->dead || f->paused || f->stream_error || f->scheduled || f->submitting || f->waiting)
		return;
	if (!f->retry && (m->output.queue.active != 0 || m->capture.queue.active != 0))
		return;
	f->scheduled = true;
	workqueue_enqueue(f->node->wq, &f->work, NULL);
}

/* Only after submit rejected the job, or after quiesce proved ownership ended. */
static void
return_rejected(struct cixvpu_m2m_file *f)
{
	struct cixvpu_m2m_job *j = &f->request.job;
	struct cixvpu_m2m_mem *m = &f->cfg.mem;
	if (cixvpu_queue_active_ticket(&m->output.queue, &j->output))
		(void)cixvpu_m2m_output_done(m, &j->output, true);
	if (cixvpu_queue_active_ticket(&m->capture.queue, &j->capture))
		(void)cixvpu_m2m_capture_done(m, &j->capture, 0, V4L2_BUF_FLAG_ERROR);
}

static void
dispatch(struct work *work, void *cookie)
{
	struct cixvpu_m2m_file *f = container_of(work, struct cixvpu_m2m_file, work);
	struct cixvpu_m2m_submission *r = &f->request;
	struct cixvpu_m2m_mem *m = &f->cfg.mem;
	uint64_t idr, before_ready;
	int error;

	mutex_enter(&f->lock);
	f->scheduled = false;
	if (f->dead || f->paused || f->stream_error)
		goto out;
	if (!f->retry) {
		error = cixvpu_m2m_next(m, &r->job);
		if (error) {
			if (error != EAGAIN) {
				f->stream_error = error;
				notify(f);
			}
			goto out;
		}
		r->layout = f->cfg.format;
		r->input_size = r->job.drain ? 0 : m->output.sizeimage;
		r->capture_size = m->capture.sizeimage;
		r->timestamp = r->job.drain ? (struct timeval){0} :
		    m->output.meta[r->job.output.index].timestamp;
	}
	idr = r->job.drain ? 0 : cixvpu_m2m_idr_pending(&f->ctrl);
	r->fps_q16 = f->ctrl.fps_q16;
	r->bitrate = f->ctrl.bitrate;
	r->gop_size = f->ctrl.gop_size;
	r->hevc_level = f->ctrl.hevc_level;
	r->force_idr = idr != 0;
	f->submitting = true;
	before_ready = f->ready;
	mutex_exit(&f->lock);

	/* This may itself return one or both tickets before it returns. */
	error = f->node->ops->submit(f->transport, r);

	mutex_enter(&f->lock);
	f->submitting = false;
	f->retry = error == EAGAIN;
	f->waiting = f->retry && f->ready == before_ready;
	if (error == 0)
		cixvpu_m2m_idr_submitted(&f->ctrl, idr);
	else if (!f->retry)
		return_rejected(f);
	notify(f);
	kick(f);
out:
	mutex_exit(&f->lock);
}

int
cixvpu_m2m_front_read(struct cixvpu_m2m_file *f, const struct cixvpu_ticket *t,
    void *data, size_t size)
{
	mutex_enter(&f->lock);
	int error = f->retry && !f->submitting ? EINVAL :
	    cixvpu_m2m_read_input(&f->cfg.mem, t, data, size);
	mutex_exit(&f->lock);
	return error;
}

int
cixvpu_m2m_front_output(struct cixvpu_m2m_file *f, const struct cixvpu_ticket *t,
    bool failed)
{
	mutex_enter(&f->lock);
	int error = f->retry && !f->submitting ? EINVAL :
	    cixvpu_m2m_output_done(&f->cfg.mem, t, failed);
	if (error == 0) {
		notify(f);
		kick(f);
	}
	mutex_exit(&f->lock);
	return error;
}

int
cixvpu_m2m_front_capture(struct cixvpu_m2m_file *f, const struct cixvpu_ticket *t,
    const void *data, uint32_t bytes, uint32_t flags)
{
	struct cixvpu_m2m_mem *m = &f->cfg.mem;
	int error;
	mutex_enter(&f->lock);
	error = f->retry && !f->submitting ? EINVAL :
	    cixvpu_m2m_check_capture(m, t, bytes, flags);
	if (error == 0 && bytes != 0 && data == NULL)
		error = EINVAL;
	if (error == 0) {
		if (bytes != 0)
			error = cixvpu_m2m_write_capture(m, t, data, bytes);
		if (error)
			(void)cixvpu_m2m_capture_done(m, t, 0, V4L2_BUF_FLAG_ERROR);
		else
			error = cixvpu_m2m_capture_done(m, t, bytes, flags);
		notify(f);
		kick(f);
	}
	mutex_exit(&f->lock);
	return error;
}

void
cixvpu_m2m_front_ready(struct cixvpu_m2m_file *f)
{
	mutex_enter(&f->lock);
	f->ready++;
	f->waiting = false;
	kick(f);
	mutex_exit(&f->lock);
}

int
cixvpu_m2m_front_error(struct cixvpu_m2m_file *f,
    const struct cixvpu_ticket *capture, int error)
{
	if (error <= 0 || error == EAGAIN)
		return EINVAL;
	mutex_enter(&f->lock);
	if ((f->retry && !f->submitting) ||
	    !cixvpu_queue_active_ticket(&f->cfg.mem.capture.queue, capture)) {
		mutex_exit(&f->lock);
		return ESTALE;
	}
	if (!f->stream_error)
		f->stream_error = error;
	notify(f);
	mutex_exit(&f->lock);
	return 0;
}

static int
quiesce(struct cixvpu_m2m_file *f)
{
	/* paused/dead excludes all new frontend work. No frontend lock may be
	 * held while joining submit or transport callbacks that re-enter us. */
	workqueue_wait(f->node->wq, &f->work);
	int error = f->node->ops->quiesce(f->transport);
	if (error == 0) {
		mutex_enter(&f->lock);
		return_rejected(f);
		f->waiting = f->retry = false;
		notify(f);
		mutex_exit(&f->lock);
	}
	return error;
}

static int
stop_stream(struct cixvpu_m2m_file *f, uint32_t type)
{
	struct cixvpu_m2m_pool *pool = cixvpu_m2m_pool(&f->cfg.mem, type);
	if (pool == NULL || pool->queue.count == 0)
		return EINVAL;
	if (f->quiescing)
		return EBUSY;
	f->quiescing = f->paused = true;
	notify(f);
	mutex_exit(&f->lock);
	int error = quiesce(f);
	mutex_enter(&f->lock);
	f->quiescing = false;
	if (error == 0) {
		error = cixvpu_m2m_stream_ioctl(&f->cfg.mem, VIDIOC_STREAMOFF, &type);
		f->paused = error != 0;
		if (!error) {
			f->stream_error = 0;
			kick(f);
		}
	}
	notify(f);
	return error;
}

static const char *
front_name(void *cookie)
{
	struct cixvpu_m2m_frontend *n = cookie;
	return n->ops->card;
}

static void
free_file(struct cixvpu_m2m_file *f)
{
	seldestroy(&f->sel);
	cv_destroy(&f->cv);
	mutex_destroy(&f->lock);
	kmem_free(f, sizeof(*f));
}

static int
retire(struct cixvpu_m2m_file *f)
{
	int error = quiesce(f);
	if (error == 0)
		error = cixvpu_m2m_mem_close(&f->cfg.mem);
	if (error == 0) {
		f->node->ops->release(f->transport);
		free_file(f);
	}
	return error;
}

static void
retire_or_hold(struct cixvpu_m2m_file *f)
{
	struct cixvpu_m2m_frontend *n = f->node;
	int error = retire(f);
	if (error != 0) {
		aprint_error("%s: retaining encoder session %llu after close error %d\n",
		    n->ops->driver, (unsigned long long)f->cfg.session, error);
		mutex_enter(&n->lock);
		LIST_INSERT_HEAD(&n->held, f, link);
		mutex_exit(&n->lock);
	}
}

static int
front_open(void *cookie, int flags, void **session)
{
	struct cixvpu_m2m_frontend *n = cookie;
	struct cixvpu_m2m_file *f;
	uint64_t id;
	int error;

	mutex_enter(&n->lock);
	if (n->dying || n->last_id == UINT64_MAX / 2) {
		error = n->dying ? ENXIO : EOVERFLOW;
		mutex_exit(&n->lock);
		return error;
	}
	id = ++n->last_id;
	mutex_exit(&n->lock);
	f = kmem_zalloc(sizeof(*f), KM_SLEEP);
	f->node = n;
	mutex_init(&f->lock, MUTEX_DEFAULT, IPL_NONE);
	cv_init(&f->cv, "cixframe");
	selinit(&f->sel);
	cixvpu_m2m_ctrl_init(&f->ctrl);
	error = cixvpu_m2m_config_init(&f->cfg, id, n->layouts, n->nlayouts);
	if (!error) {
		cixvpu_m2m_ctrl_layout(&f->ctrl, f->cfg.format.width, f->cfg.format.height);
		error = n->ops->open(n->cookie, f, &f->transport);
	}
	if (error) {
		free_file(f);
		return error;
	}
	mutex_enter(&n->lock);
	if (n->dying) {
		mutex_exit(&n->lock);
		mutex_enter(&f->lock);
		f->dead = true;
		mutex_exit(&f->lock);
		retire_or_hold(f);
		return ENXIO;
	}
	LIST_INSERT_HEAD(&n->live, f, link);
	mutex_exit(&n->lock);
	*session = f;
	return 0;
}

static void
front_close(void *cookie)
{
	struct cixvpu_m2m_file *f = cookie;
	struct cixvpu_m2m_frontend *n = f->node;
	mutex_enter(&n->lock);
	LIST_REMOVE(f, link);
	mutex_enter(&f->lock);
	f->dead = true;
	notify(f);
	mutex_exit(&f->lock);
	mutex_exit(&n->lock);
	retire_or_hold(f);
}

static void
front_deactivate(void *cookie)
{
	struct cixvpu_m2m_frontend *n = cookie;
	struct cixvpu_m2m_file *f;
	mutex_enter(&n->lock);
	n->dying = true;
	LIST_FOREACH(f, &n->live, link) {
		mutex_enter(&f->lock);
		f->dead = true;
		notify(f);
		mutex_exit(&f->lock);
	}
	mutex_exit(&n->lock);
}

static void
front_restart(void *cookie)
{
	struct cixvpu_m2m_file *f = cookie;
	mutex_enter(&f->lock);
	f->restart++;
	notify(f);
	mutex_exit(&f->lock);
}

static int
file_ioctl(struct cixvpu_m2m_file *f, u_long cmd, void *data, int flags)
{
	uint64_t generation = f->restart;
	int error;

	if (f->dead)
		return ENXIO;
	switch (cmd) {
	case VIDIOC_S_FMT:
	case VIDIOC_S_PARM:
	case VIDIOC_S_CTRL:
	case VIDIOC_S_EXT_CTRLS:
	case VIDIOC_REQBUFS:
	case VIDIOC_QBUF:
	case VIDIOC_DQBUF:
	case VIDIOC_STREAMON:
	case VIDIOC_STREAMOFF:
	case VIDIOC_ENCODER_CMD:
		if ((flags & FWRITE) == 0)
			return EPERM;
		break;
	}
	if (cmd == VIDIOC_QUERYCAP) {
		const struct cixvpu_m2m_backend *ops = f->node->ops;
		struct v4l2_capability *c = data;
		memset(c, 0, sizeof(*c));
		strlcpy((char *)c->driver, ops->driver, sizeof(c->driver));
		strlcpy((char *)c->card, ops->card, sizeof(c->card));
		strlcpy((char *)c->bus_info, ops->bus, sizeof(c->bus_info));
		c->device_caps = V4L2_CAP_VIDEO_M2M | V4L2_CAP_STREAMING;
		c->capabilities = c->device_caps | V4L2_CAP_DEVICE_CAPS;
		return 0;
	}
	if (cmd == VIDIOC_STREAMOFF)
		return stop_stream(f, *(uint32_t *)data);
	if (f->paused)
		return EBUSY;
	if (f->stream_error && (cmd == VIDIOC_QBUF || cmd == VIDIOC_STREAMON ||
	    cmd == VIDIOC_ENCODER_CMD))
		return f->stream_error;
	error = cixvpu_m2m_config_ioctl(&f->cfg, cmd, data);
	if (error == 0 && cmd == VIDIOC_S_FMT)
		cixvpu_m2m_ctrl_layout(&f->ctrl, f->cfg.format.width, f->cfg.format.height);
	if (error != ENOTTY)
		return error;
	error = cixvpu_m2m_ctrl_ioctl(&f->ctrl, cmd, data);
	if (error != ENOTTY)
		return error;
	for (;;) {
		error = cixvpu_m2m_stream_ioctl(&f->cfg.mem, cmd, data);
		if (cmd != VIDIOC_DQBUF || error != EAGAIN)
			break;
		if (f->stream_error)
			return f->stream_error;
		if (flags & FNONBLOCK)
			break;
		error = cv_wait_sig(&f->cv, &f->lock);
		if (error || f->dead || f->restart != generation || f->paused) {
			if (error)
				return error;
			if (f->dead)
				return ENXIO;
			return f->paused ? EBUSY : ERESTART;
		}
	}
	if (!error && (cmd == VIDIOC_QBUF || cmd == VIDIOC_STREAMON ||
	    cmd == VIDIOC_ENCODER_CMD)) {
		notify(f);
		kick(f);
	}
	return error;
}

static int
front_ioctl(void *cookie, u_long cmd, void *data, int flags)
{
	struct cixvpu_m2m_file *f = cookie;
	mutex_enter(&f->lock);
	int error = file_ioctl(f, cmd, data, flags);
	mutex_exit(&f->lock);
	return error;
}

static int
front_poll(void *cookie, int events, struct lwp *l)
{
	struct cixvpu_m2m_file *f = cookie;
	mutex_enter(&f->lock);
	int ready = f->dead ? (POLLHUP | POLLERR) : (f->paused ? POLLERR :
	    cixvpu_m2m_stream_poll(&f->cfg.mem, events));
	if (f->stream_error)
		ready |= POLLERR;
	if (ready == 0)
		selrecord(l, &f->sel);
	mutex_exit(&f->lock);
	return ready;
}

static int
front_map(void *cookie, off_t *offset, size_t len, int prot, struct uvm_object **obj)
{
	struct cixvpu_m2m_file *f = cookie;
	mutex_enter(&f->lock);
	int error = f->dead ? ENXIO : cixvpu_m2m_map(&f->cfg.mem, offset, len, prot, obj);
	mutex_exit(&f->lock);
	return error;
}

const struct video_m2m_hw_if cixvpu_m2m_frontend_hw_if = {
	.get_devname = front_name, .open = front_open, .close = front_close,
	.deactivate = front_deactivate, .restart = front_restart,
	.ioctl = front_ioctl, .poll = front_poll, .mmap = front_map,
};

int
cixvpu_m2m_frontend_create(const struct cixvpu_m2m_backend *ops, void *cookie,
    const struct cixvpu_m2m_format *layouts, size_t count, struct cixvpu_m2m_frontend **out)
{
	struct cixvpu_m2m_frontend *n;
	if (out == NULL || ops == NULL || ops->driver == NULL || ops->card == NULL ||
	    ops->bus == NULL || ops->open == NULL || ops->submit == NULL ||
	    ops->quiesce == NULL || ops->release == NULL || layouts == NULL || count == 0)
		return EINVAL;
	for (size_t i = 0; i < count; i++) {
		struct v4l2_format fmt = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT };
		int error = cixvpu_m2m_getfmt(&layouts[i], &fmt);
		if (error)
			return error;
	}
	n = kmem_zalloc(sizeof(*n), KM_SLEEP);
	n->ops = ops;
	n->cookie = cookie;
	n->layouts = layouts;
	n->nlayouts = count;
	mutex_init(&n->lock, MUTEX_DEFAULT, IPL_NONE);
	LIST_INIT(&n->live);
	LIST_INIT(&n->held);
	int error = workqueue_create(&n->wq, "cixvideo", dispatch, NULL,
	    PRI_NONE, IPL_NONE, WQ_MPSAFE);
	if (error) {
		mutex_destroy(&n->lock);
		kmem_free(n, sizeof(*n));
		return error;
	}
	*out = n;
	return 0;
}

int
cixvpu_m2m_frontend_reap(struct cixvpu_m2m_frontend *n)
{
	struct cixvpu_file_list batch;
	struct cixvpu_m2m_file *f;
	int first_error = 0;
	mutex_enter(&n->lock);
	LIST_MOVE(&n->held, &batch, link);
	mutex_exit(&n->lock);
	while ((f = LIST_FIRST(&batch)) != NULL) {
		LIST_REMOVE(f, link);
		int error = retire(f);
		if (error) {
			mutex_enter(&n->lock);
			LIST_INSERT_HEAD(&n->held, f, link);
			mutex_exit(&n->lock);
			if (!first_error)
				first_error = error;
		}
	}
	return first_error;
}

int
cixvpu_m2m_frontend_destroy(struct cixvpu_m2m_frontend *n)
{
	mutex_enter(&n->lock);
	bool busy = !LIST_EMPTY(&n->live);
	n->dying = true;
	mutex_exit(&n->lock);
	if (busy)
		return EBUSY;
	int error = cixvpu_m2m_frontend_reap(n);
	if (error)
		return error;
	workqueue_destroy(n->wq);
	mutex_destroy(&n->lock);
	kmem_free(n, sizeof(*n));
	return 0;
}
