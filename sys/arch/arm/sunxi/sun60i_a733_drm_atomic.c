/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: EmberBSD, AI-assisted. Bounded native A733 atomic worker. */
#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");
#include <sys/param.h>
#include <sys/container_of.h>
#include <sys/kmem.h>
#include <sys/atomic.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <linux/completion.h>
#include <linux/dma-fence.h>
#include <linux/jiffies.h>
#include <drm/ember_drm_flip.h>
#include <drm/drm_atomic.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_vblank.h>
#include <arm/sunxi/sun60i_a733_drm_frame.h>
#include "sun60i_a733_drm.h"

struct a733_commit {
	struct work work;
	struct completion done;
	struct drm_atomic_state *state;
	bool nonblock;
};

static int
a733_presented_stamp(struct a733_drm *sc,
    const struct sun60i_a733_de352_completion *confirmed,
    struct a733_vblank_stamp *stamp)
{
	struct sun60i_a733_de352_completion later = *confirmed;
	int error;

	if (a733_drm_vblank_stamp(sc, later.observed_sequence, stamp))
		return 0;
	for (unsigned i = 0; i < 2; i++) {
		uint64_t previous = later.observed_sequence;

		error = sun60i_a733_de352_observe_current(sc->client, &later);
		if (error != 0)
			return error;
		if (later.observed_sequence <= previous)
			return EPROTO;
		if (a733_drm_vblank_stamp(sc, later.observed_sequence, stamp))
			return 0;
	}
	return ETIMEDOUT;
}

static int
a733_submit_frame(struct a733_drm *sc, const struct a733_drm_fb *fb,
    const struct sun60i_a733_drm_frame *frame, bool vblank_ref,
    struct sun60i_a733_de352_completion *done)
{
	struct drm_gem_cma_object *src = fb->object;
	int error;

	if (sc->fast_flip && vblank_ref) {
		error = sun60i_a733_drm_frame_direct(sc->client, &sc->native,
		    src, frame, done);
		if (error != EALREADY)
			return error;
		/* The client submitted the visible buffer again. */
	}
	return sun60i_a733_drm_frame_submit(sc->client, &sc->native, src, frame,
	    done);
}

/* The source starts at the top left corner. It can omit decoder padding. */
static void
a733_video(const struct drm_plane_state *plane,
    struct sun60i_a733_drm_frame *frame)
{
	const struct drm_framebuffer *fb = plane->fb;

	frame->width = plane->src_w >> 16;
	frame->height = plane->src_h >> 16;
	frame->video = (struct sun60i_a733_de352_video) {
		.matrix = plane->color_encoding == DRM_COLOR_YCBCR_BT601 ?
		    A733_DE352_BT601 : A733_DE352_BT709,
		.pairs = fb->format->format == DRM_FORMAT_NV12,
		.offset = { fb->offsets[1], fb->offsets[2] },
		.pitch = { fb->pitches[1], fb->pitches[2] },
		.x = plane->crtc_x, .y = plane->crtc_y,
		.width = plane->crtc_w, .height = plane->crtc_h,
	};
}

void
a733_drm_work(struct work *work, void *cookie)
{
	struct a733_commit *job = container_of(work, struct a733_commit, work);
	struct a733_drm *sc = cookie;
	struct drm_atomic_state *state = job->state;
	struct drm_plane_state *plane;
	struct drm_crtc_state *crtc;
	struct drm_pending_vblank_event *event;
	unsigned long flags;
	struct sun60i_a733_de352_completion done = {0};
	uint64_t sequence = 0, time_ns = 0;
	ktime_t time;
	bool vblank_ref = false;
	int error;

	plane = drm_atomic_get_new_plane_state(state, &sc->plane);
	crtc = drm_atomic_get_new_crtc_state(state, &sc->crtc);

	/* This worker holds no modeset, reservation or provider lock. */
	error = crtc->active && plane->fb != NULL ?
	    ember_drm_flip_wait_producer(plane->fence) : 0;
	/* A vblank reference keeps the DRM count current through the flip. */
	if (error == 0 && sc->vblank_irq) {
		if (!sc->vblank_on) {
			drm_crtc_vblank_on(&sc->crtc);
			a733_drm_vblank_history_reset(sc, true);
			sc->vblank_on = true;
		}
		vblank_ref = drm_crtc_vblank_get(&sc->crtc) == 0;
	}
	if (error == 0) {
		if (!crtc->active)
			error = sun60i_a733_de352_stop(sc->client, &done);
		else if (plane->fb == NULL)
			error = sun60i_a733_de352_disable_plane(sc->client, &done);
		else {
			struct a733_drm_fb * const fb =
			    container_of(plane->fb, struct a733_drm_fb, base);
			struct sun60i_a733_drm_frame frame = {
				.format = plane->fb->format->format,
				.modifier = plane->fb->modifier,
				.width = plane->fb->width,
				.height = plane->fb->height,
				.pitch = plane->fb->pitches[0],
				.offset = plane->fb->offsets[0],
			};

			if (sun60i_a733_drm_video_ok(frame.format))
				a733_video(plane, &frame);

			error = a733_submit_frame(sc, fb, &frame, vblank_ref,
			    &done);
		}
	}
	if (error == 0 && vblank_ref && crtc->active && plane->fb != NULL &&
	    sc->fast_flip) {
		struct a733_vblank_stamp stamp;

		error = a733_presented_stamp(sc, &done, &stamp);
		if (error == 0) {
			sequence = stamp.sequence;
			time_ns = stamp.time_ns;
		}
	} else if (error == 0 && vblank_ref) {
		sequence = drm_crtc_vblank_count_and_time(&sc->crtc, &time);
		time_ns = (uint64_t)ktime_to_ns(time);
	} else if (error == 0) {
		/* Polled observation count without the vblank interrupt. */
		sequence = done.observed_sequence;
		time_ns = done.observed_time_ns;
	}
	if (error != 0) {
		mutex_enter(&sc->lock);
		if (sc->fault == 0)
			sc->fault = error;
		mutex_exit(&sc->lock);
	}
	if (vblank_ref)
		drm_crtc_vblank_put(&sc->crtc);
	if (error == 0 && !crtc->active && sc->vblank_on) {
		a733_drm_vblank_history_reset(sc, false);
		drm_crtc_vblank_off(&sc->crtc);
		sc->vblank_on = false;
	}
	/*
	 * Close can unlink the pending event under event_lock. The worker
	 * still owns it and its completion reference until send or cancel.
	 * Consume the CRTC pointer before hw_done, but deliver the event
	 * after cleanup and reopening admission for the next flip.
	 */
	spin_lock_irqsave(&sc->dev->event_lock, flags);
	event = crtc->event;
	crtc->event = NULL;
	spin_unlock_irqrestore(&sc->dev->event_lock, flags);
	drm_atomic_helper_commit_hw_done(state);
	drm_atomic_helper_cleanup_planes(sc->dev, state);
	drm_atomic_helper_commit_cleanup_done(state);
	drm_atomic_state_put(state);
	mutex_enter(&sc->lock);
	sc->busy = false;
	cv_broadcast(&sc->idle);
	mutex_exit(&sc->lock);
	ember_drm_flip_finish(&sc->crtc, &event, sequence, time_ns, error);
	if (job->nonblock) {
		destroy_completion(&job->done);
		kmem_free(job, sizeof(*job));
	} else {
		complete_all(&job->done);
	}
}

/* The selected removal stays current under the caller's modeset locks. */
static int
a733_drain(struct a733_drm *sc)
{
	const unsigned start = getticks(), budget = 3 * hz;

	while (sc->busy && sc->fault == 0) {
		const unsigned elapsed = (unsigned)getticks() - start;
		int error;

		if (elapsed >= budget)
			return ETIMEDOUT;
		error = cv_timedwait(&sc->idle, &sc->lock, budget - elapsed);
		if (error != 0 && error != EWOULDBLOCK)
			return error;
	}
	return sc->fault;
}

int
a733_drm_atomic_commit(struct drm_device *dev, struct drm_atomic_state *state,
    bool nonblock)
{
	struct a733_drm *sc = dev->dev_private;
	struct a733_commit *job;
	const struct drm_crtc_state *crtc;
	const struct drm_plane_state *plane, *old_plane;
	bool removal;
	int error;

	if (state->async_update)
		return -EOPNOTSUPP;
	crtc = drm_atomic_get_new_crtc_state(state, &sc->crtc);
	plane = drm_atomic_get_new_plane_state(state, &sc->plane);
	old_plane = drm_atomic_get_old_plane_state(state, &sc->plane);
	removal = !nonblock && ((crtc != NULL && !crtc->active) ||
	    (plane != NULL && plane->fb == NULL && old_plane != NULL &&
	    old_plane->fb != NULL));
	mutex_enter(&sc->lock);
	error = removal && sc->fast_flip ? -a733_drain(sc) :
	    sc->fault != 0 ? -sc->fault : sc->busy ? -EBUSY : 0;
	if (error == 0)
		sc->busy = true;
	mutex_exit(&sc->lock);
	if (error != 0)
		return error;
	job = kmem_zalloc(sizeof(*job), KM_SLEEP);
	init_completion(&job->done);
	job->state = state;
	job->nonblock = nonblock;
	if (sc->fast_flip && crtc != NULL && crtc->active) {
		/* Complete caller CPU stores before the worker starts. */
		membar_sync();
	}
	error = drm_atomic_helper_setup_commit(state, nonblock);
	if (error != 0)
		goto fail;
	error = drm_atomic_helper_prepare_planes(dev, state);
	if (error != 0)
		goto fail;
	/*
	 * One admitted job remains busy through cleanup_done. Prior work is
	 * done.
	 */
	error = drm_atomic_helper_swap_state(state, false);
	if (error != 0) {
		drm_atomic_helper_cleanup_planes(dev, state);
		goto fail;
	}
	drm_atomic_state_get(state);
	workqueue_enqueue(sc->queue, &job->work, sc->worker_cpu);
	if (!nonblock) {
		/* The worker does not acquire the caller's modeset locks. */
		wait_for_completion(&job->done);
		destroy_completion(&job->done);
		kmem_free(job, sizeof(*job));
	}
	/*
	 * The state is already swapped. Errors are in the output fence and
	 * fault.
	 */
	return 0;
fail:
	destroy_completion(&job->done);
	kmem_free(job, sizeof(*job));
	mutex_enter(&sc->lock);
	sc->busy = false;
	cv_broadcast(&sc->idle);
	mutex_exit(&sc->lock);
	return error;
}

/* The display engine scales video into a rectangle on a black screen. */
static bool
a733_video_ok(const struct drm_plane_state *plane,
    const struct sun60i_a733_output_mode *mode)
{
	const uint32_t width = plane->src_w >> 16, height = plane->src_h >> 16;

	return ((plane->src_w | plane->src_h) & 0x1ffff) == 0 &&
	    width >= 16 && width <= plane->fb->width &&
	    height >= 16 && height <= plane->fb->height &&
	    plane->crtc_x >= 0 && plane->crtc_y >= 0 &&
	    plane->crtc_w >= 16 && plane->crtc_h >= 16 &&
	    plane->crtc_w <= mode->hdisplay && plane->crtc_h <= mode->vdisplay &&
	    (uint32_t)plane->crtc_x <= mode->hdisplay - plane->crtc_w &&
	    (uint32_t)plane->crtc_y <= mode->vdisplay - plane->crtc_h &&
	    width <= 2 * plane->crtc_w && height <= 2 * plane->crtc_h &&
	    plane->color_range == DRM_COLOR_YCBCR_LIMITED_RANGE &&
	    sun60i_a733_de352_video_rate_ok(width, height, plane->crtc_h,
	    mode->pixel_clock_hz, mode->htotal);
}

static bool
a733_rgb_ok(const struct drm_plane_state *plane,
    const struct sun60i_a733_output_mode *mode)
{
	return plane->src_w == (mode->hdisplay << 16) &&
	    plane->src_h == (mode->vdisplay << 16) &&
	    plane->crtc_x == 0 && plane->crtc_y == 0 &&
	    plane->crtc_w == mode->hdisplay && plane->crtc_h == mode->vdisplay &&
	    plane->fb->width == mode->hdisplay &&
	    plane->fb->height == mode->vdisplay &&
	    sun60i_a733_drm_format_ok(plane->fb->format->format);
}

int
a733_drm_atomic_check(struct drm_device *dev, struct drm_atomic_state *state)
{
	struct a733_drm *sc = dev->dev_private;
	struct drm_crtc_state *crtc;
	const struct drm_plane_state *plane;
	const struct drm_connector_state *connector;
	const struct sun60i_a733_output_mode *mode = &sc->native.mode;
	int error;

	if (state->async_update)
		return -EOPNOTSUPP;
	mutex_enter(&sc->lock);
	error = sc->fault;
	mutex_exit(&sc->lock);
	if (error != 0)
		return -error;
	crtc = drm_atomic_get_crtc_state(state, &sc->crtc);
	if (IS_ERR(crtc))
		return PTR_ERR(crtc);
	plane = drm_atomic_get_plane_state(state, &sc->plane);
	if (IS_ERR(plane))
		return PTR_ERR(plane);
	connector = drm_atomic_get_connector_state(state, &sc->connector);
	if (IS_ERR(connector))
		return PTR_ERR(connector);
	if (!crtc->enable) {
		if (crtc->active || plane->fb != NULL || plane->crtc != NULL ||
		    connector->crtc != NULL)
			return -EINVAL;
		return drm_atomic_helper_check(dev, state);
	}
	if (connector->crtc != &sc->crtc)
		return -EOPNOTSUPP;
	if (!a733_drm_mode_matches(mode, &crtc->mode))
		return -EINVAL;
	if (plane->fb == NULL && plane->crtc == NULL)
		return drm_atomic_helper_check(dev, state);
	if (plane->fb == NULL || plane->crtc != &sc->crtc)
		return -EOPNOTSUPP;
	if (plane->src_x != 0 || plane->src_y != 0 ||
	    plane->rotation != DRM_MODE_ROTATE_0 ||
	    !(sun60i_a733_drm_video_ok(plane->fb->format->format) ?
	    a733_video_ok(plane, mode) : a733_rgb_ok(plane, mode)) ||
	    plane->fb->modifier != DRM_FORMAT_MOD_LINEAR || plane->fb->offsets[0] != 0)
		return -EINVAL;
	return drm_atomic_helper_check(dev, state);
}
