/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD, AI-assisted. Actual framebuffer, mmap and ioctl checks. */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/mman.h>
static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) { fprintf(stderr,"%d: %s\n",__LINE__,#x);abort();} } while (0)
#define container_of(p,t,m) ((t *)((char *)(p)-offsetof(t,m)))
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define IS_ERR(p) ((uintptr_t)(p)>=(uintptr_t)-4095)
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define DRM_FORMAT_XRGB8888 1
#define DRM_FORMAT_ARGB8888 2
#define DRM_FORMAT_YUV420 4
#define DRM_FORMAT_NV12 5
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
#define DRM_MODE_FB_MODIFIERS 2
#define KM_SLEEP 0
#define PAGE_SIZE 4096u
/* Same definition as the DRM <linux/mm.h> header in the kernel build. */
#define PAGE_MASK (~(PAGE_SIZE - 1))
typedef unsigned u_int;
struct drm_device {
	void *dev_private;
};
struct drm_file {
	void *driver_priv;
};
struct uvm_object {
	int unused;
};
struct drm_gem_object {
	struct drm_device *dev;
	size_t size;
	unsigned refs;
	struct uvm_object gemo_uvmobj;
};
struct map {
	unsigned dm_nsegs;
	uint64_t dm_mapsize;
	struct {
		uint64_t ds_addr, ds_len;
	}      dm_segs[1];
};
struct drm_gem_cma_object {
	struct drm_gem_object base;
	void *dmat;
	struct map *dmamap;
	uint64_t dmasize;
};
struct drm_framebuffer {
	unsigned live;
};
struct drm_framebuffer_funcs {
	void (*destroy) (struct drm_framebuffer *);
	int (*create_handle) (struct drm_framebuffer *, struct drm_file *, unsigned *);
};
struct a733_drm_fb {
	struct drm_framebuffer base;
	struct drm_gem_cma_object *object;
};
struct sun60i_a733_output_mode {
	uint32_t pixel_clock_hz, hdisplay, hsync_start, htotal, vdisplay, vtotal;
};
typedef struct {
	bool held;
} kmutex_t;
struct a733_drm {
	struct {
		struct sun60i_a733_output_mode mode;
		void *dmat;
	}      native;
	kmutex_t lock;
	const struct drm_file *refresh_owner;
	bool vblank_irq;
};
typedef uint32_t __u32;
typedef int32_t __s32;
#include "ember_drm_refresh.h"
#define DRM_UNLOCKED 0x10
struct drm_ioctl_desc {
	int (*func) (struct drm_device *, void *, struct drm_file *);
	int flags;
};
#define DRM_IOCTL_DEF_DRV(name, fn, fl) [DRM_EMBER_REFRESH] = {fn, fl}
static struct a733_drm *locked_sc;
static int line_trim;
static unsigned trim_calls;
static void mutex_enter(kmutex_t *m){
	CHECK(!m->held);
	m->held = true;
}
static void mutex_exit(kmutex_t *m){
	CHECK(m->held);
	m->held = false;
}
static void sun60i_a733_output_set_line_trim(int pixels){
	CHECK(locked_sc->lock.held);
	line_trim = pixels;
	trim_calls++;
}
struct drm_mode_fb_cmd2 {
	uint32_t pixel_format, width, height, handles[4], pitches[4], offsets[4],
	         flags;
	uint64_t modifier[4];
};
static struct drm_gem_cma_object *lookup;
static unsigned lookup_calls, put_calls, allocations, frames;
static int init_error, handle_error;
static void *kmem_zalloc(size_t n, int flag){
	CHECK(flag == KM_SLEEP);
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
static struct drm_gem_object *drm_gem_object_lookup(struct drm_file *f, unsigned handle){
	CHECK(f && handle == 37);
	lookup_calls++;
	if (!lookup)
		return NULL;
	lookup->base.refs++;
	return &lookup->base;
}
static struct drm_gem_cma_object *to_drm_gem_cma_obj(struct drm_gem_object *g){
	return container_of(g, struct drm_gem_cma_object, base);
}
static void drm_gem_object_get(struct drm_gem_object *g){
	CHECK(g->refs);
	g->refs++;
}
static void drm_gem_object_put_unlocked(struct drm_gem_object *g){
	CHECK(g->refs);
	g->refs--;
	put_calls++;
}
static int drm_gem_handle_create(struct drm_file *file, struct drm_gem_object *g, unsigned *h){
	CHECK(file && g && h);
	if (!handle_error) {
		g->refs++;
		*h = 38;
	} return handle_error;
}
static void drm_helper_mode_fill_fb_struct(struct drm_device *d, struct drm_framebuffer *fb, const struct drm_mode_fb_cmd2 *c){
	CHECK(d && fb && (sun60i_a733_drm_video_ok(c->pixel_format) ||
	    (c->width == 640 && c->height == 480)));
}
static int drm_framebuffer_init(struct drm_device *d, struct drm_framebuffer *fb, const struct drm_framebuffer_funcs *f){
	CHECK(d && fb && f && f->destroy && f->create_handle);
	if (!init_error) {
		frames++;
		fb->live = 1;
	} return init_error;
}
static void drm_framebuffer_cleanup(struct drm_framebuffer *fb){
	CHECK(fb->live && frames);
	frames--;
	fb->live = 0;
}
#include "buffer.c"
/* One offset request. The limits are filled only when the call passes them. */
static int
refresh(struct drm_device *dev, struct drm_file *file, uint32_t flags,
    int32_t offset_ns, struct drm_ember_refresh *r)
{
	*r = (struct drm_ember_refresh){.flags = flags, .offset_ns = offset_ns};
	const int error = a733_ioctls[DRM_EMBER_REFRESH].func(dev, r, file);
	CHECK(!locked_sc->lock.held);
	return error;
}

static void
refresh_checks(void)
{
	/* 640x480: the front porch limits the shorter line to 8 pixels. */
	struct a733_drm sc = {.native = {.mode = {
	    .pixel_clock_hz = 25175000, .hdisplay = 640, .hsync_start = 656,
	    .htotal = 800, .vdisplay = 480, .vtotal = 525}}};
	struct drm_device dev = {&sc};
	struct drm_file one = {0}, two = {0};
	struct drm_ember_refresh r;
	const int32_t step = 20854, set = DRM_EMBER_REFRESH_SET;

	locked_sc = &sc;
	/* Only the interrupt can apply a change. */
	CHECK(refresh(&dev, &one, set, step, &r) == -EOPNOTSUPP && !trim_calls);
	sc.vblank_irq = true;
	CHECK(__arraycount(a733_ioctls) == 1 &&
	    a733_ioctls[DRM_EMBER_REFRESH].flags == DRM_UNLOCKED);
	/* A query ignores the offset and changes nothing. */
	CHECK(refresh(&dev, &one, 0, 5 * step, &r) == 0);
	CHECK(r.min_ns == -8 * step && r.max_ns == 16 * step &&
	    r.period_ns == 16683217 && r.step_ns == (uint32_t)step);
	CHECK(!trim_calls && sc.refresh_owner == NULL);
	CHECK(refresh(&dev, &one, 2, 0, &r) == -EINVAL);
	CHECK(refresh(&dev, &one, set | 0x80000000u, step, &r) == -EINVAL);
	CHECK(refresh(&dev, &one, set, 17 * step, &r) == -ERANGE);
	CHECK(refresh(&dev, &one, set, -9 * step, &r) == -ERANGE);
	CHECK(!trim_calls && sc.refresh_owner == NULL);
	/* Both limits apply; a part of a step is dropped. */
	CHECK(refresh(&dev, &one, set, 16 * step, &r) == 0 && line_trim == 16);
	CHECK(refresh(&dev, &one, set, -8 * step, &r) == 0 && line_trim == -8);
	CHECK(refresh(&dev, &one, set, 3 * step + step / 2, &r) == 0 &&
	    line_trim == 3 && sc.refresh_owner == &one && trim_calls == 3);
	/* A second file can query but cannot set, also not zero. */
	CHECK(refresh(&dev, &two, set, step, &r) == -EBUSY);
	CHECK(refresh(&dev, &two, set, 0, &r) == -EBUSY);
	CHECK(refresh(&dev, &two, 0, 0, &r) == 0);
	a733_postclose(&dev, &two);
	CHECK(line_trim == 3 && sc.refresh_owner == &one && trim_calls == 3);
	/* Zero keeps the ownership. The close of the owner resets the period. */
	CHECK(refresh(&dev, &one, set, 0, &r) == 0 && line_trim == 0 &&
	    sc.refresh_owner == &one);
	a733_postclose(&dev, &one);
	CHECK(line_trim == 0 && sc.refresh_owner == NULL && trim_calls == 5);
	CHECK(refresh(&dev, &two, set, -2 * step, &r) == 0 && line_trim == -2 &&
	    sc.refresh_owner == &two);
	a733_postclose(&dev, &two);
	CHECK(line_trim == 0 && sc.refresh_owner == NULL && trim_calls == 7);
	a733_postclose(&dev, &two);
	CHECK(trim_calls == 7 && !sc.lock.held);
}

int
main(void)
{
	struct a733_drm sc = {.native = {.mode = {.hdisplay = 640,
	    .vdisplay = 480}, .dmat = &sc}};
	struct drm_device dev = {&sc}, foreign = {0};
	struct drm_file file = {0};
	const uint64_t bytes = 2560u * 480u;
	for (unsigned bad = 0; bad < 24; bad++) {
		struct map map = {1, bytes, {{0x100000, bytes}}};
		struct drm_gem_cma_object obj = {{&dev, bytes, 1, {0}}, &sc, &map, bytes};
		lookup = &obj;
		struct drm_mode_fb_cmd2 cmd = {.pixel_format = DRM_FORMAT_XRGB8888,.width = 640,.height = 480,.handles = {37},.pitches = {2560}};
		init_error = 0;
		lookup_calls = put_calls = 0;
		int expected = -EINVAL;
		switch (bad) {
		case 0:
			expected = 0;
			break;
		case 1:
			cmd.pixel_format = 3;
			break;
		case 2:
			cmd.width = 639;
			break;
		case 3:
			cmd.height = 479;
			break;
		case 4:
			cmd.offsets[0] = 4;
			break;
		case 5:
			cmd.modifier[0] = 1;
			break;
		case 6:
			cmd.flags = 1;
			break;
		case 7:
			cmd.pitches[0] = 2559;
			break;
		case 8:
			cmd.pitches[0] = 2561;
			break;
		case 9:
			cmd.handles[1] = 2;
			break;
		case 10:
			lookup = NULL;
			expected = -ENOENT;
			break;
		case 11:
			obj.base.dev = &foreign;
			break;
		case 12:
			obj.dmat = &foreign;
			break;
		case 13:
			obj.dmamap = NULL;
			break;
		case 14:
			map.dm_nsegs = 2;
			break;
		case 15:
			obj.base.size--;
			break;
		case 16:
			obj.dmasize--;
			break;
		case 17:
			map.dm_mapsize--;
			break;
		case 18:
			map.dm_segs[0].ds_len--;
			break;
		case 19:
			map.dm_segs[0].ds_addr++;
			break;
		case 20:
			map.dm_segs[0].ds_addr = UINT64_C(0x100000000);
			break;
		case 21:
			map.dm_segs[0].ds_addr = UINT32_MAX - 63;
			break;
		case 22:
			init_error = -ENOMEM;
			expected = -ENOMEM;
			break;
		case 23:
			cmd.flags = DRM_MODE_FB_MODIFIERS;
			expected = 0;
			break;
		}
		struct drm_framebuffer *fb = a733_fb_create(&dev, &file, &cmd);
		CHECK(lookup_calls <= 1);
		if (expected) {
			CHECK(IS_ERR(fb) && PTR_ERR(fb) == expected);
			CHECK(!allocations && !frames && obj.base.refs == 1);
			CHECK(put_calls == (bad >= 11 ? 1u : 0u));
		} else {
			CHECK(!IS_ERR(fb) && fb && allocations == 1 && frames == 1 && obj.base.refs == 2);
			unsigned h = 0;
			handle_error = -ENOMEM;
			CHECK(a733_fb_handle(fb, &file, &h) == -ENOMEM && obj.base.refs == 2);
			handle_error = 0;
			CHECK(a733_fb_handle(fb, &file, &h) == 0 && h == 38 && obj.base.refs == 3);
			drm_gem_object_put_unlocked(&obj.base);
			a733_fb_destroy(fb);
			CHECK(!allocations && !frames && obj.base.refs == 1);
		}
	}
	/* Planar video has its own size and three planes in one object. */
	for (unsigned bad = 0; bad < 12; bad++) {
		const uint64_t need = 115200;
		struct map map = {1, need, {{0x100000, need}}};
		struct drm_gem_cma_object obj = {{&dev, need, 1, {0}}, &sc, &map, need};
		struct drm_mode_fb_cmd2 cmd = {.pixel_format = DRM_FORMAT_YUV420,
		    .width = 320,.height = 240,.handles = {37, 37, 37},
		    .pitches = {320, 160, 160},.offsets = {0, 76800, 96000}};
		lookup = &obj;
		init_error = 0;
		lookup_calls = put_calls = 0;
		switch (bad) {
		case 1: cmd.handles[1] = 2; break;
		case 2: cmd.handles[2] = 2; break;
		case 3: cmd.handles[2] = 0; break;
		case 4: cmd.handles[3] = 37; break;
		case 5: cmd.modifier[1] = 1; break;
		case 6: cmd.pitches[1] = 156; break;
		case 7: cmd.offsets[2] = 96008; break;
		case 8: cmd.width = 319; break;
		case 9: cmd.offsets[0] = 16; break;
		case 10: obj.base.size--; break;
		case 11: cmd.offsets[2] += 16; break;
		}
		struct drm_framebuffer *fb = a733_fb_create(&dev, &file, &cmd);
		if (bad == 0) {
			CHECK(!IS_ERR(fb) && obj.base.refs == 2);
			a733_fb_destroy(fb);
		} else {
			CHECK(IS_ERR(fb) && PTR_ERR(fb) == -EINVAL);
			CHECK(lookup_calls == (bad >= 10 ? 1u : 0u));
		}
		CHECK(!allocations && !frames && obj.base.refs == 1);
	}
	/* NV12 has two planes in one object and no third plane. */
	for (unsigned bad = 0; bad < 8; bad++) {
		const uint64_t need = 115200;
		struct map map = {1, need, {{0x100000, need}}};
		struct drm_gem_cma_object obj = {{&dev, need, 1, {0}}, &sc, &map, need};
		struct drm_mode_fb_cmd2 cmd = {.pixel_format = DRM_FORMAT_NV12,
		    .width = 320,.height = 240,.handles = {37, 37},
		    .pitches = {320, 320},.offsets = {0, 76800}};
		lookup = &obj;
		init_error = 0;
		lookup_calls = put_calls = 0;
		switch (bad) {
		case 1: cmd.handles[1] = 2; break;
		case 2: cmd.handles[2] = 37; break;
		case 3: cmd.pitches[2] = 320; break;
		case 4: cmd.offsets[2] = 96000; break;
		case 5: cmd.modifier[2] = 1; break;
		case 6: cmd.pitches[1] = 312; break;
		case 7: cmd.modifier[1] = 1; break;
		}
		struct drm_framebuffer *fb = a733_fb_create(&dev, &file, &cmd);
		if (bad == 0) {
			CHECK(!IS_ERR(fb) && obj.base.refs == 2);
			a733_fb_destroy(fb);
		} else
			CHECK(IS_ERR(fb) && PTR_ERR(fb) == -EINVAL && !lookup_calls);
		CHECK(!allocations && !frames && obj.base.refs == 1);
	}
	refresh_checks();
	for (unsigned bad = 0; bad < 15; bad++) {
		struct drm_gem_cma_object mapped = {.base = {&dev, 16384, 1, {0}}};
		struct drm_gem_object *obj = &mapped.base;
		off_t off = 4096;
		size_t size = 4096;
		int prot = PROT_READ | PROT_WRITE, flags = MAP_SHARED, advice = 7,
		    maxprot = 99;
		struct uvm_object *uobj = (void *)(uintptr_t) 0x1234;
		bool valid = false;
		switch (bad) {
		case 0:
			valid = true;
			break;
		case 1:
			off = -4096;
			break;
		case 2:
			off = 1;
			break;
		case 3:
			size = 0;
			break;
		case 4:
			size = 4095;
			break;
		case 5:
			off = 16384;
			break;
		case 6:
			off = 12288;
			size = 8192;
			break;
		case 7:
			prot |= PROT_EXEC;
			break;
		case 8:
			flags = MAP_PRIVATE;
			break;
		case 9:
			flags = MAP_SHARED | MAP_PRIVATE;
			break;
		case 10:
			flags = 0;
			break;
		case 11:
			off = 0;
			size = 16384;
			valid = true;
			break;
		case 12:
			off = 12288;
			valid = true;
			break;
		case 13:
			size = SIZE_MAX & ~(size_t) (PAGE_SIZE - 1);
			break;
		case 14:
			off = 0x7ffffffffffff000LL;
			break;
		}
		off_t original = off;
		int original_flags = flags;
		CHECK(a733_prime_mmap(obj, &off, size, prot, &flags, &advice, &uobj, &maxprot) == (valid ? 0 : -EINVAL));
		CHECK(off == original && flags == original_flags && advice == 7);
		if (valid)
			CHECK(obj->refs == 2 && uobj == &obj->gemo_uvmobj && maxprot == (PROT_READ | PROT_WRITE));
		else
			CHECK(obj->refs == 1 && uobj == (void *)(uintptr_t) 0x1234 && maxprot == 99);
	}
	CHECK(allocations == 0);
	printf("PASS %u framebuffer, mmap and refresh checks\n", checks);
	return 0;
}
