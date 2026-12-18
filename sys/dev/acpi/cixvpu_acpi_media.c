/* SPDX-License-Identifier: BSD-2-Clause */
#include <sys/param.h>
#include <sys/bus.h>
#include <sys/callout.h>
#include <sys/device.h>
#include <sys/errno.h>
#include <sys/kernel.h>
#include <sys/kmem.h>
#include <sys/mutex.h>
#include <sys/proc.h>
#include <sys/queue.h>
#include <sys/systm.h>
#include <sys/time.h>
#include <sys/workqueue.h>
#include <dev/acpi/acpivar.h>
#include <dev/acpi/cixvpu_acpi_engine.h>
#include <dev/acpi/cixvpu_acpi_media.h>
#include <dev/ic/cixvpu_m2m_frames.h>
#include <dev/video_if.h>

/* Default compressed size follows the V76 format rule of one byte per
 * pixel, rounded to a page. 2048 * 1500 is already 4 KiB aligned. */
static const struct cixvpu_m2m_format media_layouts[] = {
	{ 128, 128, 128, 65536 },
	{ 2048, 1500, 2048, 2048U * 1500 }
};

/* The v3 RPC negotiates actual bytes and maximum extents independently
 * in its protected (0) and frame-buffer (1) regions. These bounds cover the mapped work areas and
 * are charged to the wired-page quota before the firmware starts. */
#define MEDIA_PROTECTED_PAGES (8U * 1024 * 1024 / CIXVPU_FW_PAGE_SIZE)
#define MEDIA_SMALL_OUTBUF_PAGES (24U * 1024 * 1024 / CIXVPU_FW_PAGE_SIZE)
#define MEDIA_LARGE_OUTBUF_PAGES (96U * 1024 * 1024 / CIXVPU_FW_PAGE_SIZE)

struct media_session {
	TAILQ_ENTRY(media_session) wait_link;
	struct cixvpu_media *node;
	struct cixvpu_m2m_file *file;
	struct cixvpu_lease *lease;
	struct cixvpu_prepared *prepared;
	struct cixvpu_dma *raw;
	struct cixvpu_m2m_frames frames;
	struct cixvpu_m2m_submission request;
	struct work work;
	callout_t timer;
	uint8_t *pixels, *coded;
	size_t pixel_bytes, coded_bytes;
	uint64_t generation, deadline, started_at, prepared_at;
	uint64_t completed_frames;
	uint32_t last_event;
	int fault;
	bool admitted, queued, busy, start, scheduled, stopping, retry, ready;
};
struct cixvpu_media {
	struct cixvpu_engine *engine;
	struct cixvpu_m2m_frontend *front;
	struct cixvpu_m2m_backend ops;
	struct workqueue *wq;
	kmutex_t lock, hardware_lock;
	TAILQ_HEAD(, media_session) waiters;
	unsigned int admissions;
	bool blocked;
	device_t child;
	bus_dma_tag_t tag, tag64;
	const void *firmware;
	size_t firmware_bytes;
	uint8_t pin[32];
	char bus[32];
	uint64_t serial, lifecycle_us;
};

static uint64_t
media_now(void)
{
	struct timeval tv;
	getmicrouptime(&tv);
	return (uint64_t)tv.tv_sec * 1000000 + (uint64_t)tv.tv_usec;
}

/* The worker and STREAMOFF serialize all hardware activity. Wiring the
 * pages for a cold slot and retiring a slot prevent either picture pump
 * from running. Exclude only those intervals, including failed attempts.
 * Waiting for firmware or a missed interrupt still consumes real time. */
static uint64_t
media_frame_time(const struct cixvpu_media *n)
{
	return media_now() - n->lifecycle_us;
}

/* The spin mutex covers only queue membership and signalling, including the
 * fallback timer. Hardware calls, memory allocation and callbacks may sleep. */
static void
media_schedule(struct media_session *s)
{
	if (!s->scheduled && !s->stopping) {
		s->scheduled = true;
		workqueue_enqueue(s->node->wq, &s->work, NULL);
	}
}

static void
media_timer(void *arg)
{
	struct media_session *s = arg;
	mutex_enter(&s->node->lock);
	if (s->busy)
		media_schedule(s);
	mutex_exit(&s->node->lock);
}

static void
media_wake(void *arg, uint64_t generation, int error)
{
	struct media_session *s = arg;
	mutex_enter(&s->node->lock);
	/* A successful stop joins wake before the next generation can begin.
	 * generation may still be zero while begin is returning from bootstrap. */
	if (s->generation == 0 || s->generation == generation) {
		if (error != 0 && s->fault == 0)
			s->fault = error;
		if (s->busy)
			media_schedule(s);
	}
	mutex_exit(&s->node->lock);
}

/* hardware_lock serializes engine availability with begin and stop. Peer
 * DMA can stay pinned until the last hardware lease has retired. Reserve
 * reopened positions before waking the frontend so a new file cannot steal
 * them while the frontend retry is being scheduled. */
static void
media_available(struct media_session *s)
{
	struct cixvpu_media *n = s->node;
	bool available = cixvpu_engine_available(n->engine);

	mutex_enter(&n->lock);
	if (s->admitted) {
		s->admitted = false;
		n->admissions--;
	}
	n->blocked = !available;
	while (!n->blocked && n->admissions < CIXVPU_ENGINE_SESSIONS &&
	    !TAILQ_EMPTY(&n->waiters)) {
		struct media_session *next = TAILQ_FIRST(&n->waiters);
		TAILQ_REMOVE(&n->waiters, next, wait_link);
		next->queued = false;
		next->admitted = next->ready = true;
		n->admissions++;
		media_schedule(next);
	}
	mutex_exit(&n->lock);
}

/* Releases staging and the device admission only after native STOP succeeds.
 * Preserve every remaining handle on a partial or uncertain hardware failure. */
static int
media_stop(struct media_session *s)
{
	uint64_t start = media_now();
	int error = 0;
	if (s->lease != NULL)
		error = cixvpu_engine_stop(&s->lease);
	if (error == 0 && s->prepared != NULL)
		error = cixvpu_prepared_free(&s->prepared);
	if (error == 0 && s->raw != NULL)
		error = cixvpu_dma_free(&s->raw);
	if (error != 0)
		goto out;
	if (s->pixels != NULL)
		kmem_free(s->pixels, s->pixel_bytes);
	if (s->coded != NULL)
		kmem_free(s->coded, s->coded_bytes);
	s->pixels = s->coded = NULL;
	memset(&s->frames, 0, sizeof(s->frames));
	mutex_enter(&s->node->lock);
	s->generation = 0;
	s->completed_frames = 0;
	mutex_exit(&s->node->lock);
	media_available(s);
out:
	s->node->lifecycle_us += media_now() - start;
	return error;
}

static int
media_first(struct media_session *s)
{
	struct cixvpu_media *n = s->node;
	struct cixvpu_m2m_submission *r = &s->request;
	const struct cixvpu_fw_slot_request slots = { r->layout.width, r->layout.height,
	    r->layout.stride, r->layout.stride, r->layout.bitstream };
	struct cixvpu_fw_plan plan;
	struct cixvpu_queue_identity id;
	uint64_t generation = 0;
	int error = cixvpu_frame_identity(&n->serial, &id);
	if (error != 0)
		return error;
	/* Both advertised formats use the streaming protocol, including its
	 * dynamic work buffers. Reserve the fixed probe layout for boot tests. */
	if (!((slots.width == media_layouts[0].width && slots.height == media_layouts[0].height) ||
	    (slots.width == media_layouts[1].width && slots.height == media_layouts[1].height)))
		return EINVAL;
	/* Region 1 contains multiple firmware-owned working buffers. The
	 * full-size firmware requests over 30 MiB in one allocation alone. */
	uint32_t outbuf_pages = slots.width == media_layouts[0].width ?
	    MEDIA_SMALL_OUTBUF_PAGES : MEDIA_LARGE_OUTBUF_PAGES;
	error = cixvpu_fw_plan_build_frame_session(n->firmware, n->firmware_bytes,
	    CIXVPU_ENGINE_SESSIONS, &slots, MEDIA_PROTECTED_PAGES, outbuf_pages, &plan);
	if (error != 0)
		return error;
	s->pixel_bytes = r->input_size;
	s->coded_bytes = r->capture_size;
	s->pixels = kmem_alloc(s->pixel_bytes, KM_SLEEP);
	s->coded = kmem_alloc(s->coded_bytes, KM_SLEEP);
	error = cixvpu_m2m_front_read(s->file, &r->job.output, s->pixels, s->pixel_bytes);
	if (error == 0)
		error = cixvpu_frame_prepare_first(n->tag, n->tag64, &plan, n->firmware,
		    n->firmware_bytes, n->pin, s->pixels, s->pixel_bytes, &s->raw, &s->prepared);
	if (error != 0)
		return error;
	struct cixvpu_prepared *borrow = s->prepared;
	error = cixvpu_engine_begin(n->engine, &s->prepared, media_wake, s,
	    &s->lease, &generation);
	mutex_enter(&n->lock);
	s->generation = generation;
	mutex_exit(&n->lock);
	if (error != 0)
		return error;
	if (s->lease == NULL || s->prepared != NULL || generation == 0)
		return EPROTO;
	return cixvpu_m2m_frames_begin(&s->frames, s->file, r, borrow, &id,
	    cixvpu_engine_notify, s->lease, s->coded, s->coded_bytes);
}

static int
media_start(struct media_session *s)
{
	if (s->lease == NULL) {
		uint64_t start = media_now();
		int error = media_first(s);
		s->node->lifecycle_us += media_now() - start;
		return error;
	}
	uint64_t tag;
	int error = cixvpu_frame_tag(&s->node->serial, &tag);
	if (error != 0)
		return error;
	return cixvpu_m2m_frames_next(&s->frames, &s->request,
	    s->pixels, s->pixel_bytes, tag, s->coded, s->coded_bytes);
}

static void
media_done(struct media_session *s)
{
	mutex_enter(&s->node->lock);
	s->busy = false;
	/* The frontend may retry the next frame as soon as CAPTURE returns,
	 * before the current worker has finished announcing completion. */
	if (s->retry && !s->stopping) {
		s->retry = false;
		s->ready = true;
		media_schedule(s);
	}
	mutex_exit(&s->node->lock);
}

/* Run a bounded batch while holding hardware_lock. A WAIT has consumed no
 * event. The caller yields until IRQ or its bounded polling fallback. */
static int
media_pump(struct media_session *s, bool *wait)
{
	struct cixvpu_media *n = s->node;
	*wait = false;
	int status = cixvpu_engine_job_limit(s->lease, &s->frames.pump.one_frame_jobs);
	if (status != 0)
		return status;
	for (unsigned int i = 0; i < 16 && s->frames.active; i++) {
		mutex_enter(&n->lock);
		int error = s->fault;
		mutex_exit(&n->lock);
		if (error != 0)
			return error;
		if (media_frame_time(n) >= s->deadline)
			return ETIMEDOUT;
		struct cixvpu_pump_result ev;
		error = cixvpu_m2m_frames_step(&s->frames, &ev);
		/* INPUT/OUTPUT notifications are consumed inside the pump. Keep
		 * their wire codes as well as events routed to the scheduler. */
		if (error == 0 && ev.event.wire.code)
			s->last_event = ev.event.wire.code;
		if (error == 0 && ev.kind == CIX_PUMP_EVENT)
			error = cixvpu_engine_event(s->lease, &ev.event);
		if (error != 0)
			return error;
		if (ev.kind == CIX_PUMP_WAIT) {
			*wait = true;
			break;
		}
	}
	return 0;
}

static void
media_work(struct work *w, void *arg)
{
	struct cixvpu_media *n = arg;
	struct media_session *s = container_of(w, struct media_session, work);
	mutex_enter(&n->lock);
	s->scheduled = false;
	bool run = s->busy && !s->stopping, ready = s->ready && !s->stopping;
	bool start = s->start;
	s->start = s->ready = false;
	int error = s->fault;
	mutex_exit(&n->lock);
	if (ready)
		cixvpu_m2m_front_ready(s->file);
	if (!run)
		return;
	mutex_enter(&n->hardware_lock);
	struct cixvpu_ticket capture = s->request.job.capture;
	if (error == 0 && s->request.job.drain) {
		/* FE emits drain only after both tickets of the last frame returned. */
		error = media_stop(s);
		if (error == 0) {
			media_done(s);
			error = cixvpu_m2m_front_capture(s->file, &capture, NULL, 0, V4L2_BUF_FLAG_LAST);
		}
	} else {
		if (error == 0 && start) {
			s->deadline = media_frame_time(n) + UINT64_C(5000000);
			s->started_at = media_now();
			s->last_event = 0;
			error = media_start(s);
			s->prepared_at = media_now();
		}
		bool wait = false;
		if (error == 0)
			error = media_pump(s, &wait);
		if (error == 0) {
			if (!s->frames.active) {
				s->completed_frames++;
				media_done(s);
			} else {
				mutex_enter(&n->lock);
				if (wait && !s->stopping)
					callout_schedule(&s->timer, MAX(1, hz / 100));
				else
					media_schedule(s);
				mutex_exit(&n->lock);
			}
		}
	}
	/* Preserve the first frame failure before STREAMOFF reports only
	 * unreleased device credits. Snapshot the pump under hardware_lock. */
	if (error != 0) {
		const struct cixvpu_frame_pump *p = &s->frames.pump;
		aprint_error_dev(n->child, "encoder frame %ux%u generation %llu "
		    "error %d setup %u awaiting %u active %u send input/output %u/%u "
		    "pending input/output %u/%u returned input/end %u/%u bytes %zu pump error %d completed %llu startup us %llu pump us %llu last event %u\n",
		    s->request.layout.width, s->request.layout.height,
		    (unsigned long long)s->generation, error, (unsigned)p->setup,
		    (unsigned)p->awaiting, (unsigned)s->frames.active,
		    (unsigned)p->send_input, (unsigned)p->send_output,
		    (unsigned)p->read_input, (unsigned)p->read_output,
		    (unsigned)p->input_done, (unsigned)p->output_end, p->filled, p->error,
		    (unsigned long long)s->completed_frames,
		    (unsigned long long)(s->prepared_at - s->started_at),
		    (unsigned long long)(media_now() - s->prepared_at), s->last_event);
		if (s->lease != NULL)
			cixvpu_engine_report_stall(s->lease);
	}
	mutex_exit(&n->hardware_lock);
	if (error != 0) {
		mutex_enter(&n->lock);
		if (s->fault == 0)
			s->fault = error;
		s->busy = false;
		mutex_exit(&n->lock);
		(void)cixvpu_m2m_front_error(s->file, &capture, error);
	}
}

static int
media_open(void *cookie, struct cixvpu_m2m_file *f, void **out)
{
	struct cixvpu_media *n = cookie;
	struct media_session *s = kmem_zalloc(sizeof(*s), KM_NOSLEEP);
	if (s == NULL)
		return ENOMEM;
	s->node = n;
	s->file = f;
	callout_init(&s->timer, CALLOUT_MPSAFE);
	callout_setfunc(&s->timer, media_timer, s);
	*out = s;
	return 0;
}

static int
media_submit(void *cookie, const struct cixvpu_m2m_submission *r)
{
	struct media_session *s = cookie;
	struct cixvpu_media *n = s->node;
	mutex_enter(&n->lock);
	int error = 0;
	if (s->stopping)
		error = EBUSY;
	else if (s->fault)
		error = s->fault;
	else if (s->busy) {
		s->retry = true;
		error = EAGAIN;
	} else if (!s->admitted && (n->blocked || n->admissions == CIXVPU_ENGINE_SESSIONS)) {
		if (!s->queued) {
			TAILQ_INSERT_TAIL(&n->waiters, s, wait_link);
			s->queued = true;
		}
		error = EAGAIN;
	} else {
		if (!s->admitted) {
			s->admitted = true;
			n->admissions++;
		}
		s->request = *r;
		s->busy = s->start = true;
		media_schedule(s);
	}
	mutex_exit(&n->lock);
	return error;
}

static int
media_quiesce(void *cookie)
{
	struct media_session *s = cookie;
	struct cixvpu_media *n = s->node;
	mutex_enter(&n->lock);
	s->stopping = true;
	s->retry = s->ready = false;
	if (s->queued) {
		TAILQ_REMOVE(&n->waiters, s, wait_link);
		s->queued = false;
	}
	mutex_exit(&n->lock);
	(void)callout_halt(&s->timer, NULL);
	workqueue_wait(n->wq, &s->work);
	mutex_enter(&n->hardware_lock);
	/* A request that has not reached begin needs no hardware action. When
	 * setup or a frame is already in flight, finish its own credits before
	 * STOP. The frontend keeps its mapped buffers alive until we return. */
	while (s->frames.active) {
		bool wait;
		int progress_error = media_pump(s, &wait);
		if (progress_error != 0)
			break;
		if (wait)
			(void)kpause("cixdrain", false, MAX(1, hz / 100), &n->hardware_lock);
	}
	int error = media_stop(s);
	mutex_exit(&n->hardware_lock);
	if (error == 0) {
		mutex_enter(&n->lock);
		s->busy = s->start = s->stopping = false;
		s->fault = 0;
		mutex_exit(&n->lock);
	}
	return error;
}

static void
media_release(void *cookie)
{
	struct media_session *s = cookie;
	callout_destroy(&s->timer);
	kmem_free(s, sizeof(*s));
}

int
cixvpu_media_attach(device_t dev, const struct acpi_attach_args *aa,
    const struct cixvpu_resources *res, const void *fw, size_t bytes,
    const uint8_t pin[32], struct cixvpu_media **out)
{
	if (dev == NULL || aa == NULL || res == NULL || fw == NULL || bytes == 0 ||
	    pin == NULL || out == NULL || *out != NULL)
		return EINVAL;
	struct cixvpu_media *n = kmem_zalloc(sizeof(*n), KM_SLEEP);
	n->firmware = fw;
	n->firmware_bytes = bytes;
	n->tag = aa->aa_dmat;
	n->tag64 = aa->aa_dmat64;
	memcpy(n->pin, pin, sizeof(n->pin));
	TAILQ_INIT(&n->waiters);
	mutex_init(&n->lock, MUTEX_DEFAULT, IPL_SOFTCLOCK);
	mutex_init(&n->hardware_lock, MUTEX_DEFAULT, IPL_NONE);
	snprintf(n->bus, sizeof(n->bus), "platform:%s", device_xname(dev));
	n->ops = (struct cixvpu_m2m_backend) {
	    .driver = "cixvpu", .card = "CIX P1 HEVC encoder", .bus = n->bus,
	    .open = media_open, .submit = media_submit, .quiesce = media_quiesce, .release = media_release };
	int error = cixvpu_engine_create(dev, aa, res, &n->engine);
	if (error == 0)
		error = workqueue_create(&n->wq, "cixmedia", media_work, n, PRI_NONE, IPL_SOFTCLOCK, WQ_MPSAFE);
	if (error == 0)
		error = cixvpu_m2m_frontend_create(&n->ops, n, media_layouts,
		    __arraycount(media_layouts), &n->front);
	if (error == 0) {
		n->child = video_m2m_attach_mi(&cixvpu_m2m_frontend_hw_if, dev, n->front);
		if (n->child == NULL)
			error = ENXIO;
	}
	if (error != 0) {
		int cleanup = cixvpu_media_detach(&n, 0);
		if (cleanup != 0) {
			*out = n;
			return cleanup;
		}
		return error;
	}
	*out = n;
	return 0;
}

int
cixvpu_media_detach(struct cixvpu_media **owned, int flags)
{
	struct cixvpu_media *n = *owned;
	int error;
	if (n->child != NULL) {
		if ((error = config_detach(n->child, flags)) != 0)
			return error;
		n->child = NULL;
	}
	if (n->front != NULL) {
		if ((error = cixvpu_m2m_frontend_destroy(n->front)) != 0)
			return error;
		n->front = NULL;
	}
	if (n->engine != NULL && (error = cixvpu_engine_destroy(&n->engine)) != 0)
		return error;
	if (n->wq != NULL)
		workqueue_destroy(n->wq);
	mutex_destroy(&n->hardware_lock);
	mutex_destroy(&n->lock);
	kmem_free(n, sizeof(*n));
	*owned = NULL;
	return 0;
}
