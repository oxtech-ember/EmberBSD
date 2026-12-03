/* Private VM fixture. Echoes sixteen CPU bytes and has no codec or DMA. */
#include <sys/param.h>
#include <sys/device.h>
#include <sys/errno.h>
#include <sys/kmem.h>
#include <sys/systm.h>
#include <sys/workqueue.h>
#include <dev/video_if.h>
#include <dev/ic/cixvpu_m2m_frontend.h>
#include <dev/video_m2m_front_fixture.h>

struct echo {
	struct cixvpu_m2m_file *file;
	struct workqueue *wq;
	struct work work;
	struct cixvpu_m2m_submission request;
	unsigned submitted;
	bool hold;
};

static void
echo_work(struct work *wk, void *arg)
{
	struct echo *e = arg;
	/* Frontend may start the next submit immediately after the last return.
	 * Snapshot all fields before completing the prior request. */
	struct cixvpu_m2m_submission r = e->request;
	if (r.job.drain) {
		int error = cixvpu_m2m_front_capture(e->file, &r.job.capture, NULL, 0,
		    V4L2_BUF_FLAG_LAST);
		KASSERT(error == 0);
		(void)error;
		return;
	}
	uint8_t *src = kmem_alloc(r.input_size, KM_SLEEP);
	int error = cixvpu_m2m_front_read(e->file, &r.job.output, src, r.input_size);
	KASSERT(error == 0);
	if (src[0] == 0x7d) {
		e->hold = true;
		struct cixvpu_ticket stale = r.job.capture;
		stale.sequence++;
		error = cixvpu_m2m_front_error(e->file, &stale, EIO);
		KASSERT(error == ESTALE);
		error = cixvpu_m2m_front_error(e->file, &r.job.capture, EIO);
		KASSERT(error == 0);
		kmem_free(src, r.input_size);
		return;
	}
	error = cixvpu_m2m_front_output(e->file, &r.job.output, false);
	KASSERT(error == 0);
	if (src[0] == 0x7e)
		e->hold = true;
	else {
		error = cixvpu_m2m_front_capture(e->file, &r.job.capture, src, 16,
		    V4L2_BUF_FLAG_KEYFRAME);
		KASSERT(error == 0);
	}
	(void)error;
	kmem_free(src, r.input_size);
}

static int
echo_open(void *hw, struct cixvpu_m2m_file *file, void **cookie)
{
	struct echo *e = kmem_zalloc(sizeof(*e), KM_SLEEP);
	e->file = file;
	int error = workqueue_create(&e->wq, "cixecho", echo_work, e,
	    PRI_NONE, IPL_NONE, WQ_MPSAFE);
	if (error) {
		kmem_free(e, sizeof(*e));
		return error;
	}
	*cookie = e;
	return 0;
}

static int
echo_submit(void *cookie, const struct cixvpu_m2m_submission *r)
{
	struct echo *e = cookie;
	if (e->submitted++ == 0) {
		/* A capacity notification can race with the return of EAGAIN. */
		cixvpu_m2m_front_ready(e->file);
		return EAGAIN;
	}
	e->request = *r;
	workqueue_enqueue(e->wq, &e->work, NULL);
	return 0;
}

static int
echo_quiesce(void *cookie)
{
	struct echo *e = cookie;
	workqueue_wait(e->wq, &e->work);
	if (e->hold) {
		e->hold = false;
		return EBUSY;
	}
	return 0;
}

static void
echo_release(void *cookie)
{
	struct echo *e = cookie;
	workqueue_destroy(e->wq);
	kmem_free(e, sizeof(*e));
}

int
miv_front_attach(device_t dev, struct cixvpu_m2m_frontend **out)
{
	static const struct cixvpu_m2m_format layouts[] = {{128, 128, 128, 65536}};
	static const struct cixvpu_m2m_backend ops = {
		.driver = "cixvmtest", .card = "private CPU echo", .bus = "platform:mivtest",
		.open = echo_open, .submit = echo_submit, .quiesce = echo_quiesce,
		.release = echo_release,
	};
	int error = cixvpu_m2m_frontend_create(&ops, NULL, layouts, __arraycount(layouts), out);
	if (error)
		return error;
	if (!video_m2m_attach_mi(&cixvpu_m2m_frontend_hw_if, dev, *out)) {
		(void)cixvpu_m2m_frontend_destroy(*out);
		*out = NULL;
		return ENXIO;
	}
	return 0;
}

int
miv_front_detach(struct cixvpu_m2m_frontend *front)
{
	return front ? cixvpu_m2m_frontend_destroy(front) : 0;
}
