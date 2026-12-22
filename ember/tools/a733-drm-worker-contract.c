/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD, AI-assisted. Actual atomic admission and worker checks. */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); abort(); } } while (0)
#define container_of(p,t,m) ((t *)((char *)(p) - offsetof(t,m)))
#define KM_SLEEP 0
#define DRM_FORMAT_XRGB8888 1
#define DRM_FORMAT_ARGB8888 2
#define DRM_FORMAT_YUV420 3
#define DRM_FORMAT_NV12 4
#define DRM_COLOR_YCBCR_BT601 0
#define DRM_COLOR_YCBCR_BT709 1
#define DRM_COLOR_YCBCR_LIMITED_RANGE 0
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define __arraycount(a) (sizeof(a) / sizeof((a)[0]))
typedef unsigned int u_int;
#include "sun60i_a733_de352.h"
#include "sun60i_a733_de352.c"

/* sun60i_a733_drm_frame.h */
static bool
sun60i_a733_drm_format_ok(uint32_t format)
{
	return format == DRM_FORMAT_XRGB8888 || format == DRM_FORMAT_ARGB8888;
}
static bool
sun60i_a733_drm_video_ok(uint32_t format)
{
	return format == DRM_FORMAT_YUV420 || format == DRM_FORMAT_NV12;
}
#define DRM_FORMAT_MOD_LINEAR 0
#define DRM_MODE_ROTATE_0 1
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define ERR_PTR(e) ((void *)(intptr_t)(e))
struct work {
	int unused;
};
struct completion {
	bool initialized, done;
};
struct dma_fence {
	long wait;
	int status;
};
struct drm_format {
	uint32_t format;
};
struct drm_framebuffer {
	const struct drm_format *format;
	uint64_t modifier;
	uint32_t width, height, pitches[4], offsets[4];
};
struct drm_plane {
	int unused;
};
struct drm_crtc {
	int unused;
};
struct drm_connector {
	int unused;
};
struct drm_display_mode {
	unsigned valid;
};
struct drm_plane_state {
	struct drm_framebuffer *fb;
	struct drm_crtc *crtc;
	struct dma_fence *fence;
	uint32_t src_x, src_y, src_w, src_h, crtc_w, crtc_h, rotation;
	int32_t crtc_x, crtc_y;
	int color_encoding, color_range;
};
struct drm_crtc_state {
	bool enable, active;
	struct drm_display_mode mode;
	void *event;
};
struct drm_connector_state {
	struct drm_crtc *crtc;
};
struct drm_atomic_state {
	bool async_update;
	unsigned refs;
	struct drm_plane_state plane;
	struct drm_crtc_state crtc;
	struct drm_connector_state connector;
};
struct drm_device {
	void *dev_private;
	bool event_lock;
};
struct sun60i_a733_output_mode {
	uint32_t hdisplay, vdisplay, pixel_clock_hz, htotal;
};
struct sun60i_a733_de352_state {
	struct sun60i_a733_output_mode mode;
};
struct sun60i_a733_de352_completion {
	uint64_t observed_sequence, observed_time_ns;
};
struct sun60i_a733_drm_frame {
	uint32_t format, width, height, pitch, offset;
	uint64_t modifier;
	struct sun60i_a733_de352_video video;
};
struct drm_gem_cma_object {
	unsigned refs;
};
struct a733_drm_fb {
	struct drm_framebuffer base;
	struct drm_gem_cma_object *object;
};
struct a733_drm {
	struct drm_device *dev;
	struct drm_plane plane;
	struct drm_crtc crtc;
	struct drm_connector connector;
	struct sun60i_a733_de352_state native;
	bool lock, busy;
	unsigned idle;
	int fault;
	void *client, *queue, *worker_cpu;
	bool vblank_irq, vblank_on, fast_flip;
};
typedef int64_t ktime_t;
static int64_t ktime_to_ns(ktime_t t){ return t; }
struct a733_commit {
	struct work work;
	struct completion done;
	struct drm_atomic_state *state;
	bool nonblock;
};
static struct a733_drm *current;
static struct work *pending;
static unsigned allocations, completions, setup_calls, prepare_calls, swap_calls,
         queued, submitted, waits, events, hw_done, cleaned, cleanup_done,
         state_puts, retained_reads;
static int setup_error, prepare_error, swap_error, submit_error, check_error,
    lookup_error, event_error;
static unsigned lookup_step;
static bool modeset_lock, fail_before_pointer;
static bool caller_released, heap_state, heap_freed;
static char order[32];
static size_t order_length;
static void step(char c){
	CHECK(order_length + 1 < sizeof(order));
	order[order_length++] = c;
	order[order_length] = 0;
}
static void mutex_enter(bool *p){
	CHECK(!*p);
	*p = true;
}
static void mutex_exit(bool *p){
	CHECK(*p);
	*p = false;
}
static void *kmem_zalloc(size_t n, int flags){
	CHECK(flags == KM_SLEEP);
	void *p = calloc(1, n);
	CHECK(p);
	allocations++;
	return p;
}
static void kmem_free(void *p, size_t n){
	CHECK(p && n && allocations);
	allocations--;
	free(p);
}
static void init_completion(struct completion *c){
	CHECK(!c->initialized);
	c->initialized = true;
	completions++;
}
static void destroy_completion(struct completion *c){
	CHECK(c->initialized && completions);
	c->initialized = false;
	completions--;
}
static void complete_all(struct completion *c){
	CHECK(c->initialized && !c->done);
	c->done = true;
}
static unsigned msecs_to_jiffies(unsigned n){
	CHECK(n == 1000);
	return 100;
}
static long dma_fence_wait_timeout(struct dma_fence *f, bool intr, unsigned ticks){
	CHECK(!current->lock && !modeset_lock && !intr && ticks == 100);
	waits++;
	return f->wait;
}
static int
dma_fence_get_status(struct dma_fence *f)
{
	return f->status;
}
static struct drm_plane_state *drm_atomic_get_new_plane_state(struct drm_atomic_state *s, struct drm_plane *p){
	CHECK(p == &current->plane);
	return &s->plane;
}
static struct drm_crtc_state *drm_atomic_get_new_crtc_state(struct drm_atomic_state *s, struct drm_crtc *p){
	CHECK(p == &current->crtc);
	return &s->crtc;
}
static unsigned disabled;
static int sun60i_a733_de352_disable_plane(const void *client,
    struct sun60i_a733_de352_completion *done)
{
 CHECK(client==current->client&&!current->lock&&!modeset_lock);
 disabled++;
 done->observed_sequence=17; done->observed_time_ns=123456789000;
 return submit_error;
}
static unsigned stopped;
static int sun60i_a733_de352_stop(const void *client,
    struct sun60i_a733_de352_completion *done)
{
 CHECK(client==current->client&&!current->lock&&!modeset_lock);
 stopped++;
 done->observed_sequence=17;done->observed_time_ns=123456789000;
 return submit_error;
}
static int
sun60i_a733_drm_frame_submit(void *client, const struct sun60i_a733_de352_state *native, struct drm_gem_cma_object *object, const struct sun60i_a733_drm_frame *f, struct sun60i_a733_de352_completion *done)
{
	CHECK(!current->lock && !modeset_lock && client == current->client && native == &current->native);
	if (f->format == DRM_FORMAT_NV12)
		CHECK(object && f->video.pairs && f->video.offset[0] == 80640 &&
		    f->video.pitch[0] == 336 && f->video.pitch[1] == 0);
	else if (f->format == DRM_FORMAT_YUV420)
		CHECK(!f->video.pairs &&object && f->width == 320 && f->height == 240 &&
		    f->pitch == 336 && f->video.matrix == A733_DE352_BT601 &&
		    f->video.offset[0] == 80640 && f->video.offset[1] == 100800 &&
		    f->video.pitch[0] == 168 && f->video.pitch[1] == 168 &&
		    f->video.x == 0 && f->video.y == 0 &&
		    f->video.width == 640 && f->video.height == 480);
	else
		CHECK(object && f->format == DRM_FORMAT_XRGB8888 && f->width == 640 && f->height == 480 && f->pitch == 2560 && f->offset == 0 && f->modifier == 0);
	submitted++;
	step('S');
	if (!fail_before_pointer) {
		retained_reads++;
		object->refs++;
	}
	if (!submit_error) {
		done->observed_sequence = 17;
		done->observed_time_ns = UINT64_C(123456789000);
	}
	return submit_error;
}
static unsigned vblank_on_calls, vblank_gets, vblank_puts, vblank_counts;
static int vblank_get_error;
static void drm_crtc_vblank_on(struct drm_crtc *c){
	CHECK(c == &current->crtc && current->vblank_irq && !current->lock);
	vblank_on_calls++;
}
static unsigned vblank_off_calls;
static void drm_crtc_vblank_off(const struct drm_crtc *c){
 CHECK(c==&current->crtc&&current->vblank_on&&!current->lock);
 CHECK(vblank_puts==vblank_gets);
 vblank_off_calls++;
}
static int drm_crtc_vblank_get(struct drm_crtc *c){
	CHECK(c == &current->crtc && current->vblank_on && !current->lock);
	if (vblank_get_error == 0)
		vblank_gets++;
	return vblank_get_error;
}
static void drm_crtc_vblank_put(struct drm_crtc *c){
	CHECK(c == &current->crtc && vblank_gets > vblank_puts && events == 0);
	vblank_puts++;
}
static uint64_t drm_crtc_vblank_count_and_time(struct drm_crtc *c, ktime_t *t){
	CHECK(c == &current->crtc && vblank_gets > vblank_puts && (submitted == 1 || stopped == 1 || disabled == 1));
	vblank_counts++;
	*t = INT64_C(987654321000);
	return UINT64_C(0x100000005);
}
struct drm_pending_vblank_event { int unused; };
static struct drm_pending_vblank_event pending_output_event;
#define spin_lock_irqsave(lock, flags) do { (flags)=0; CHECK(!*(lock)); *(lock)=true; } while (0)
#define spin_unlock_irqrestore(lock, flags) do { (void)(flags); CHECK(*(lock)); *(lock)=false; } while (0)
static void
ember_drm_flip_finish(struct drm_crtc *crtc, struct drm_pending_vblank_event **slot, uint64_t sequence, uint64_t time_ns, int error)
{
	struct a733_drm *sc = current;
	CHECK(crtc == &sc->crtc);
	struct drm_pending_vblank_event *event = *slot;
	*slot = NULL;
	CHECK(sc == current && !sc->lock && !modeset_lock);
	CHECK(vblank_puts == vblank_gets && !sc->busy && cleanup_done == 1 && state_puts == 1);
	CHECK(event == &pending_output_event || event == NULL);
	events++;
	event_error = error;
	step('E');
	if (!error && vblank_gets)
		CHECK(sequence == UINT64_C(0x100000005) && time_ns == UINT64_C(987654321000));
	else if (!error)
		CHECK(sequence == 17 && time_ns == UINT64_C(123456789000));
	else
		CHECK(sequence == 0 && time_ns == 0);
}
static int drm_atomic_helper_setup_commit(struct drm_atomic_state *s, bool nb){
	(void)nb;
	CHECK(s->refs == 1 && current->busy);
	setup_calls++;
	return setup_error;
}
static int drm_atomic_helper_prepare_planes(struct drm_device *dev, struct drm_atomic_state *s){
	CHECK(dev == current->dev && s->refs == 1);
	prepare_calls++;
	return prepare_error;
}
static int drm_atomic_helper_swap_state(struct drm_atomic_state *s, bool wait){
	CHECK(!wait && s->refs == 1 && current->busy);
	swap_calls++;
	return swap_error;
}
static void drm_atomic_state_get(struct drm_atomic_state *s){
	CHECK(s->refs == 1);
	s->refs++;
}
static void drm_atomic_helper_commit_hw_done(struct drm_atomic_state *s){
	CHECK(current->busy && s->crtc.event == NULL && s->refs == (caller_released ? 1u : 2u));
	hw_done++;
	step('H');
}
static void drm_atomic_helper_cleanup_planes(struct drm_device *dev, struct drm_atomic_state *s){
	CHECK(dev == current->dev && current->busy);
	(void)s;
	cleaned++;
	step('C');
}
static void drm_atomic_helper_commit_cleanup_done(struct drm_atomic_state *s){
	CHECK(current->busy && s->refs == (caller_released ? 1u : 2u) && hw_done == 1);
	cleanup_done++;
	step('D');
}
static void drm_atomic_state_put(struct drm_atomic_state *s){
	CHECK(current->busy && s->refs == (caller_released ? 1u : 2u) && cleanup_done == 1);
	s->refs--;
	state_puts++;
	step('P');
	if (heap_state && s->refs == 0) {
		free(s);
		heap_freed = true;
	}
}
static void workqueue_enqueue(void *q, struct work *w, void *cpu){
	CHECK(q == current->queue && !cpu && !pending && current->busy);
	pending = w;
	queued++;
}
void a733_drm_work(struct work *, void *);
static void run_worker(void){
	CHECK(pending);
	struct work *w = pending;
	pending = NULL;
	a733_drm_work(w, current);
}
static void wait_for_completion(struct completion *c){
	CHECK(c->initialized && !c->done && pending);
	bool held = modeset_lock;
	modeset_lock = false;
	run_worker();
	modeset_lock = held;
	CHECK(c->done);
}
static struct drm_crtc_state *drm_atomic_get_crtc_state(struct drm_atomic_state *s, struct drm_crtc *p){
	CHECK(p == &current->crtc);
	lookup_step++;
	return lookup_error && lookup_step == 1 ? ERR_PTR(lookup_error) : &s->crtc;
}
static struct drm_plane_state *drm_atomic_get_plane_state(struct drm_atomic_state *s, struct drm_plane *p){
	CHECK(p == &current->plane);
	lookup_step++;
	return lookup_error && lookup_step == 2 ? ERR_PTR(lookup_error) : &s->plane;
}
static struct drm_connector_state *drm_atomic_get_connector_state(struct drm_atomic_state *s, struct drm_connector *p){
	CHECK(p == &current->connector);
	lookup_step++;
	return lookup_error && lookup_step == 3 ? ERR_PTR(lookup_error) : &s->connector;
}
static bool a733_drm_mode_matches(const struct sun60i_a733_output_mode *n, const struct drm_display_mode *m){
	CHECK(n == &current->native.mode);
	return m->valid == 1;
}
static int drm_atomic_helper_check(struct drm_device *d, struct drm_atomic_state *s){
	CHECK(d == current->dev && s->refs == 1);
	return check_error;
}
struct a733_vblank_stamp { uint64_t sequence, time_ns; };
static void a733_drm_vblank_history_reset(struct a733_drm *sc, bool active)
{ CHECK(sc == current && active != sc->vblank_on); }
static unsigned stamps;
static int a733_presented_stamp(struct a733_drm *sc,
    const struct sun60i_a733_de352_completion *done, struct a733_vblank_stamp *out)
{
	CHECK(sc == current && sc->fast_flip && done->observed_sequence == 17);
	stamps++;
	*out = (struct a733_vblank_stamp){ UINT64_C(0x100000005),
	    UINT64_C(987654321000) };
	return 0;
}
static unsigned barriers, directs;
static int direct_error;
static void membar_sync(void)
{
	CHECK(current->fast_flip && !pending);
	barriers++;
}
static int
sun60i_a733_drm_frame_direct(void *client,
    const struct sun60i_a733_de352_state *native,
    struct drm_gem_cma_object *object, const struct sun60i_a733_drm_frame *f,
    struct sun60i_a733_de352_completion *done)
{
	CHECK(!current->lock && !modeset_lock && client == current->client);
	CHECK(native == &current->native && object && f && !submitted);
	directs++;
	if (!direct_error) {
		done->observed_sequence = 17;
		done->observed_time_ns = UINT64_C(123456789000);
	}
	return direct_error;
}

static int hz = 100;
static unsigned ticks;
static unsigned getticks(void) { return ticks; }
static void cv_broadcast(unsigned *cv)
{ CHECK(cv == &current->idle && current->lock && !current->busy); }
static int cv_timedwait(unsigned *cv, bool *lock, unsigned timeout)
{
	CHECK(cv == &current->idle && lock == &current->lock && *lock);
	ticks += timeout;
	return EWOULDBLOCK;
}
static struct drm_plane_state *
drm_atomic_get_old_plane_state(struct drm_atomic_state *state, struct drm_plane *plane)
{ (void)state; (void)plane; return NULL; }

#include "worker.c"
static void
reset(struct a733_drm *sc, struct drm_device *dev, struct drm_atomic_state *state, struct a733_drm_fb *fb, struct drm_gem_cma_object *object)
{
	CHECK(!allocations && !completions && !pending);
	memset(sc, 0, sizeof(*sc));
	memset(state, 0, sizeof(*state));
	*dev = (struct drm_device){
		.dev_private = sc
	};
	sc->dev = dev;
	sc->native.mode = (struct sun60i_a733_output_mode){
		640, 480, 27000000, 858
	};
	sc->queue = sc;
	sc->client = dev;
	current = sc;
	static const struct drm_format format = {DRM_FORMAT_XRGB8888};
	*fb = (struct a733_drm_fb){{
			&format, 0, 640, 480, {
				2560
			}, {
				0
			}
	}, object
	};
	object->refs = 1;
	state->refs = 1;
	state->crtc = (struct drm_crtc_state){
		true, true, {
			1
		}, &pending_output_event
	};
	state->plane = (struct drm_plane_state){
		.fb = &fb->base,.crtc = &sc->crtc,.src_w = 640u << 16,.src_h = 480u << 16,.crtc_w = 640,.crtc_h = 480,.rotation = 1
	};
	state->connector.crtc = &sc->crtc;
	setup_calls = prepare_calls = swap_calls = queued = submitted = waits = events = hw_done = cleaned = cleanup_done = state_puts = retained_reads = 0;
	setup_error = prepare_error = swap_error = submit_error = check_error = lookup_error = event_error = 0;
	lookup_step = 0;
	fail_before_pointer = false;
	caller_released = heap_state = heap_freed = false;
	modeset_lock = false;
	order_length = 0;
	order[0] = 0;
	vblank_on_calls = vblank_gets = vblank_puts = vblank_counts = 0;
	vblank_off_calls = stopped = disabled = 0;
	vblank_get_error = 0;
	stamps = barriers = directs = 0;
	direct_error = 0;
}
int
main(void)
{
	struct a733_drm sc;
	struct drm_device dev;
	struct drm_atomic_state state;
	struct a733_drm_fb fb;
	struct drm_gem_cma_object object;
	for (unsigned mode = 0; mode < 3; mode++)
	for (unsigned nb = 0; nb < 2; nb++)
		for (unsigned scenario = 0; scenario < 11; scenario++) {
			reset(&sc, &dev, &state, &fb, &object);
			/* 0: polled. 1: vblank IRQ. 2: IRQ with a failed reference. */
			sc.vblank_irq = mode != 0;
			vblank_get_error = mode == 2 ? -EINVAL : 0;
			struct dma_fence fence = {1, 1};
			state.plane.fence = &fence;
			int expected = 0;
			bool admission = false;
			switch (scenario) {
			case 1:
				setup_error = -ENOMEM;
				expected = ENOMEM;
				admission = true;
				break;
			case 2:
				prepare_error = -ENOMEM;
				expected = ENOMEM;
				admission = true;
				break;
			case 3:
				swap_error = -EIO;
				expected = EIO;
				admission = true;
				break;
			case 4:
				fence.wait = 0;
				expected = ETIMEDOUT;
				break;
			case 5:
				fence.wait = -EINTR;
				expected = EINTR;
				break;
			case 6:
				fence.status = -EIO;
				expected = EIO;
				break;
			case 7:
				fence.status = 0;
				expected = EIO;
				break;
			case 8:
				submit_error = EIO;
				expected = EIO;
				break;
			case 9:
				submit_error = ENOMEM;
				expected = ENOMEM;
				fail_before_pointer = true;
				break;
			case 10:
				state.plane.fence = NULL;
				break;
			}
			modeset_lock = true;
			CHECK(a733_drm_atomic_commit(&dev, &state, nb) == (admission ? -expected : 0));
			modeset_lock = false;
			if (!admission && nb) {
				CHECK(sc.busy && pending && state.refs == 2);
				CHECK(a733_drm_atomic_commit(&dev, &state, true) == -EBUSY);
				CHECK(queued == 1);
				run_worker();
			}
			CHECK(!sc.busy && !allocations && !completions && !pending && state.refs == 1 && !sc.lock);
			if (admission) {
				CHECK(!queued && !events && !submitted && !sc.fault && !state_puts);
				CHECK(cleaned == (scenario == 3));
			} else {
				CHECK(queued == 1 && events == 1 && event_error == expected && sc.fault == expected);
				CHECK(hw_done == 1 && cleaned == 1 && cleanup_done == 1 && state_puts == 1);
				CHECK(strcmp(order, submitted ? "SHCDPE" : "HCDPE") == 0);
				CHECK(retained_reads == ((scenario == 0 || scenario == 8 || scenario == 10) ? 1u : 0u));
				CHECK(object.refs == 1 + retained_reads);
				bool fenced = scenario < 4 || scenario > 7;
				CHECK(vblank_on_calls == (mode != 0 && fenced ? 1u : 0u));
				CHECK(sc.vblank_on == (mode != 0 && fenced));
				CHECK(vblank_gets == (mode == 1 && fenced ? 1u : 0u));
				CHECK(vblank_puts == vblank_gets);
				CHECK(vblank_counts == (mode == 1 && expected == 0 ? 1u : 0u));
				if (expected)
					CHECK(a733_drm_atomic_commit(&dev, &state, true) == -expected);
			}
		}
	for (unsigned bad = 0; bad < 17; bad++) {
		reset(&sc, &dev, &state, &fb, &object);
		int expected = -EINVAL;
		switch (bad) {
		case 0:
			expected = 0;
			break;
		case 1:
			state.async_update = true;
			expected = -EOPNOTSUPP;
			break;
		case 2:
			state.crtc.active = false;
			expected = 0;
			break;
		case 3:
			state.crtc.enable = false;
			expected = -EINVAL;
			break;
		case 4:
			state.plane.fb = NULL;
			expected = -EOPNOTSUPP;
			break;
		case 5:
			state.plane.crtc = NULL;
			expected = -EOPNOTSUPP;
			break;
		case 6:
			state.connector.crtc = NULL;
			expected = -EOPNOTSUPP;
			break;
		case 7:
			state.crtc.mode.valid = 0;
			break;
		case 8:
			state.plane.src_x = 1;
			break;
		case 9:
			state.plane.src_w--;
			break;
		case 10:
			state.plane.crtc_h++;
			break;
		case 11:
			state.plane.rotation = 2;
			break;
		case 12:
			fb.base.modifier = 4;
			break;
		case 13:
			fb.base.offsets[0] = 4;
			break;
		case 14:
			check_error = -EDEADLK;
			expected = -EDEADLK;
			break;
		case 15:
			sc.fault = EIO;
			expected = -EIO;
			break;
		case 16:
			lookup_error = -ENOMEM;
			expected = -ENOMEM;
			break;
		}
		CHECK(a733_drm_atomic_check(&dev, &state) == expected);
		CHECK(!queued && !submitted && !sc.busy && !allocations);
	}
	/* Video: the source omits decoder padding and fills the screen. */
	static const struct drm_format planar = {DRM_FORMAT_YUV420};
	for (unsigned bad = 0; bad < 2; bad++) {
		reset(&sc, &dev, &state, &fb, &object);
		fb.base = (struct drm_framebuffer){&planar, 0, 336, 240,
		    {336, 168, 168}, {0, 80640, 100800}};
		state.plane.src_w = 320u << 16;
		state.plane.src_h = 240u << 16;
		state.plane.color_encoding = DRM_COLOR_YCBCR_BT601;
		if (bad) {
			state.plane.src_w = 336u << 16;
			state.plane.crtc_w = 160;
			CHECK(a733_drm_atomic_check(&dev, &state) == -EINVAL);
			continue;
		}
		CHECK(a733_drm_atomic_check(&dev, &state) == 0);
		CHECK(a733_drm_atomic_commit(&dev, &state, true) == 0);
		run_worker();
		CHECK(submitted == 1 && !sc.fault && !sc.busy);
	}
	static const struct drm_format pairs = {DRM_FORMAT_NV12};
	reset(&sc, &dev, &state, &fb, &object);
	fb.base = (struct drm_framebuffer){&pairs, 0, 336, 240,
	    {336, 336}, {0, 80640}};
	state.plane.src_w = 320u << 16;
	state.plane.src_h = 240u << 16;
	CHECK(a733_drm_atomic_check(&dev, &state) == 0);
	CHECK(a733_drm_atomic_commit(&dev, &state, true) == 0);
	run_worker();
	CHECK(submitted == 1 && !sc.fault && !sc.busy);
	reset(&sc, &dev, &state, &fb, &object);
	state.async_update = true;
	CHECK(a733_drm_atomic_commit(&dev, &state, true) == -EOPNOTSUPP && !allocations && !sc.busy);
	/* The nonblocking ioctl can drop its state before the worker runs. */
	for (unsigned fail = 0; fail < 2; fail++) {
		struct drm_atomic_state *heap = calloc(1, sizeof(*heap));
		CHECK(heap != NULL);
		reset(&sc, &dev, heap, &fb, &object);
		heap_state = true;
		submit_error = fail ? EIO : 0;
		CHECK(a733_drm_atomic_commit(&dev, heap, true) == 0);
		CHECK(heap->refs == 2);
		heap->refs--;
		caller_released = true;
		run_worker();
		CHECK(heap_freed && !pending && !sc.busy);
		CHECK(!allocations && !completions && state_puts == 1);
		CHECK(object.refs == 2 && retained_reads == 1);
	}
	for (unsigned failure=0; failure<2; failure++) {
		reset(&sc,&dev,&state,&fb,&object);
		state.plane.fb=NULL;state.plane.crtc=NULL;
		CHECK(a733_drm_atomic_check(&dev,&state)==0);
		disabled=0;submit_error=failure?EIO:0;
		CHECK(a733_drm_atomic_commit(&dev,&state,true)==0);
		run_worker();
		CHECK(disabled==1&&submitted==0&&retained_reads==0&&waits==0);
		CHECK(!sc.busy&&cleanup_done==1&&state_puts==1);
		CHECK(sc.fault==(failure?EIO:0));
	}
	for(unsigned irq=0;irq<2;irq++)
	for(unsigned failure=0;failure<2;failure++)
	for(unsigned dpms=0;dpms<2;dpms++) {
		reset(&sc,&dev,&state,&fb,&object);
		sc.vblank_irq=irq!=0;
		state.crtc.active=false;
		if(!dpms) {
			state.crtc.enable=false;state.plane.fb=NULL;
			state.plane.crtc=NULL;state.connector.crtc=NULL;
		}
		struct dma_fence fence={-EINVAL,-EINVAL};
		state.plane.fence=&fence;
		CHECK(a733_drm_atomic_check(&dev,&state)==0);
		submit_error=failure?EIO:0;
		CHECK(a733_drm_atomic_commit(&dev,&state,true)==0);
		run_worker();
		CHECK(stopped==1&&submitted==0&&disabled==0&&waits==0);
		CHECK(retained_reads==0&&cleanup_done==1&&!sc.busy);
		CHECK(vblank_off_calls==((irq&&!failure)?1u:0u));
		CHECK(sc.vblank_on==(irq&&failure));
	}
	reset(&sc, &dev, &state, &fb, &object);
	sc.fast_flip = true;
	sc.busy = true;
	state.crtc.active = false;
	CHECK(a733_drm_atomic_commit(&dev, &state, false) == -ETIMEDOUT);
	CHECK(sc.busy && !sc.lock && !pending && !setup_calls);
	sc.fault = EIO;
	CHECK(a733_drm_atomic_commit(&dev, &state, false) == -EIO);
	CHECK(setup_calls == 0);
	/* Only EALREADY from the fast path falls back, exactly once. */
	static const int results[] = { 0, EALREADY, EIO };
	for (unsigned fast = 0; fast < 2; fast++)
	for (unsigned irq = 0; irq < 2; irq++)
	for (unsigned r = 0; r < 3; r++)
	for (unsigned failure = 0; failure < 2; failure++) {
		reset(&sc, &dev, &state, &fb, &object);
		sc.fast_flip = fast != 0;
		sc.vblank_irq = irq != 0;
		direct_error = results[r];
		submit_error = failure ? EALREADY : 0;
		const bool direct = fast && irq;
		const bool guarded = !direct || direct_error == EALREADY;
		const int expected = guarded ? submit_error : direct_error;
		CHECK(a733_drm_atomic_commit(&dev, &state, true) == 0);
		run_worker();
		CHECK(directs == (direct ? 1u : 0u));
		CHECK(submitted == (guarded ? 1u : 0u));
		CHECK(barriers == fast && sc.fault == expected);
		CHECK(event_error == expected && !sc.busy);
		CHECK(stamps == (fast && irq && !expected ? 1u : 0u));
	}
	printf("PASS %u bounded worker and atomic admission checks\n", checks);
	return 0;
}
