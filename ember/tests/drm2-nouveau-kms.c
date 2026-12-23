/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.
 *
 * Record of the words that the display code of nouveau618 writes to its push
 * channels on a GB20x, to compare two builds of the module: each build
 * compiles nouveau618 and this file against one set of the display headers,
 * and the two kernel logs must be identical (sys/modules/nouveau618_test).
 *
 * No GPU is used.  The objects that the display functions dereference are
 * zeroed memory in which this file sets members by name; the channels are
 * arrays.  The function tables are those of the loaded module: the static
 * ones are found in its symbol table.
 *
 * Every line of the log starts with "nvkms:" and holds no address.  All
 * addresses that reach a method are made-up constants of this file.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kmem.h>
#include <sys/ksyms.h>
#include <sys/module.h>

/* Headers of the display in the order of disp.c. */
#include "disp.h"
#include "atom.h"
#include "core.h"
#include "head.h"
#include "wndw.h"
#include "handles.h"

#include <drm/drm_atomic.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_blend.h>
#include <drm/drm_color_mgmt.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_modeset_helper_vtables.h>

#include <nvif/push507c.h>

#include <nvhw/class/cl507a.h>
#include <nvhw/class/cl507c.h>
#include <nvhw/class/cl507d.h>
#include <nvhw/class/cl837d.h>
#include <nvhw/class/cl887d.h>
#include <nvhw/class/cl907d.h>

#include "nouveau_drv.h"
#include "nouveau_bo.h"
#include "nouveau_connector.h"
#include "nouveau_display.h"
#include "nouveau_encoder.h"

MODULE(MODULE_CLASS_MISC, nouveau618_test, "drmkms618,nouveau618");

#define	TK_MODULE	"nouveau618"
#define	TK_RING		2048		/* words of a push channel */
#define	TK_REGS		1024		/* words of a PIO or user area */
#define	TK_LUTSIZE	(16 * 1024)	/* bytes of one LUT buffer */
#define	TK_FILL		0xa5a5a5a5u	/* a word that was not written */
#define	TK_HEADS	2

/* Made-up addresses in video memory. */
#define	TK_SYNC_ADDR	0x0000001200345000ULL
#define	TK_FB_ADDR	0x0000000210000000ULL
#define	TK_CURS_ADDR	0x0000000031000000ULL
#define	TK_LUT_ADDR	0x00100000u

/******************************************************************************
 * Memory
 */

#define	TK_NALLOC	256

static struct {
	void *p;
	size_t n;
} tk_mem[TK_NALLOC];
static int tk_nmem;

static void *
tk_alloc(size_t n)
{
	void *p;

	KASSERT(tk_nmem < TK_NALLOC);
	p = kmem_zalloc(n, KM_SLEEP);
	tk_mem[tk_nmem].p = p;
	tk_mem[tk_nmem].n = n;
	tk_nmem++;
	return p;
}

#define	TK_NEW(p)	((p) = tk_alloc(sizeof(*(p))))

static void
tk_free_all(void)
{

	while (tk_nmem > 0) {
		tk_nmem--;
		kmem_free(tk_mem[tk_nmem].p, tk_mem[tk_nmem].n);
	}
}

/******************************************************************************
 * The world
 */

struct tk_chan {
	char name[8];
	struct nv50_dmac *dmac;
	u32 *ring;
	int kicks;
};

struct tk_fb {
	struct drm_framebuffer fb;
	u64 addr;
};

struct tk_pipe {
	int index;
	struct nv50_head *head;
	struct nv50_wndw *wndw;		/* primary plane */
	struct nv50_wndw *curs;
	u32 *cursregs;
	struct nouveau_encoder *outp;
	struct drm_connector *connector;
	struct nouveau_conn_atom *conn;

	struct nv50_head_atom *harm, *hnew;
	struct nv50_wndw_atom *warm, *wnew;
	struct nv50_wndw_atom *carm, *cnew;
};

static struct drm_device *tk_dev;
static struct nouveau_drm *tk_drm;
static struct nv50_disp *tk_disp;
static struct nv50_core *tk_core;
static u32 *tk_syncpage;
static struct tk_pipe tk_pipes[TK_HEADS];

static struct tk_chan tk_chans[1 + 2 * TK_HEADS];
static int tk_nchan;
static unsigned int tk_total;

static struct nv50_atom *tk_atom;
static struct __drm_crtcs_state tk_crtcs[TK_HEADS];
static struct __drm_planes_state tk_planes[2 * TK_HEADS];
static struct __drm_connnectors_state tk_conns[1];
static struct drm_modeset_acquire_ctx *tk_ctx;

/* The function tables of the loaded module, NULL if not found. */
static const struct nv50_core_func *tk_core_func;
static const struct nv50_wndw_func *tk_wndw_func;
static const struct nv50_wndw_func *tk_curs_func;
static const struct nv50_wimm_func *tk_wimm_func;
static const struct nv50_wimm_func *tk_cursimm_func;
static const struct drm_crtc_helper_funcs *tk_head_help;
static const struct drm_plane_helper_funcs *tk_prim_help;
static const struct drm_plane_helper_funcs *tk_curs_help;

static void *
tk_sym(const char *name)
{
	unsigned long v;

	if (ksyms_getval(TK_MODULE, name, &v, KSYMS_ANY) != 0) {
		printf("nvkms: symbol %s not found in " TK_MODULE "\n", name);
		return NULL;
	}
	return (void *)(uintptr_t)v;
}

static void
tk_lookup(void)
{

	tk_core_func = tk_sym("coreca7d");
	tk_wndw_func = tk_sym("wndwca7e");
	tk_curs_func = tk_sym("curs507a_wndw");
	tk_wimm_func = tk_sym("wimmc37b");
	tk_cursimm_func = tk_sym("cursc37a");
	tk_head_help = tk_sym("nv50_head_help");
	tk_prim_help = tk_sym("nv50_wndw_primary_helper");
	tk_curs_help = tk_sym("nv50_wndw_helper");

	if (tk_core_func != NULL) {
		printf("nvkms: table coreca7d head=headca7d:%d sor=sorc37d:%d\n",
		    tk_core_func->head == &headca7d,
		    tk_core_func->sor == &sorc37d);
	}
	if (tk_wndw_func != NULL) {
		printf("nvkms: table wndwca7e update=wndwc37e_update:%d "
		    "sema_set=%d sema_clr=%d\n",
		    tk_wndw_func->update == wndwc37e_update,
		    tk_wndw_func->sema_set != NULL,
		    tk_wndw_func->sema_clr != NULL);
	}
}

/******************************************************************************
 * Channels and the record
 */

static struct tk_chan *
tk_chan_of(struct nvif_push *push)
{
	int i;

	for (i = 0; i < tk_nchan; i++) {
		if (&tk_chans[i].dmac->push == push)
			return &tk_chans[i];
	}
	panic("nvkms: unknown push channel");
}

static int
tk_push_wait(struct nvif_push *push, u32 size)
{

	printf("nvkms: %s: no room for %u words\n", tk_chan_of(push)->name,
	    size);
	return -ENOSPC;
}

static void
tk_push_kick(struct nvif_push *push)
{

	tk_chan_of(push)->kicks++;
}

static void
tk_push_reset(struct tk_chan *c)
{
	struct nvif_push *push = &c->dmac->push;

	push->bgn = c->ring;
	push->cur = c->ring;
	push->end = c->ring + TK_RING;
	c->kicks = 0;
}

static void
tk_chan_init(struct nv50_dmac *dmac, const char *name, int n)
{
	struct tk_chan *c = &tk_chans[tk_nchan++];

	if (n < 0)
		snprintf(c->name, sizeof(c->name), "%s", name);
	else
		snprintf(c->name, sizeof(c->name), "%s%d", name, n);
	c->dmac = dmac;
	c->ring = tk_alloc(TK_RING * sizeof(u32));
	dmac->push.wait = tk_push_wait;
	dmac->push.kick = tk_push_kick;
	dmac->push.mem.object.map.ptr = c->ring;
	dmac->base.device = &tk_drm->device;
	dmac->vram.handle = NV50_DISP_HANDLE_VRAM;
	dmac->sync.handle = NV50_DISP_HANDLE_SYNCBUF;
	tk_push_reset(c);
}

static void
tk_words(const char *who, const u32 *w, size_t n)
{
	char line[128];
	size_t i, len = 0;

	for (i = 0; i < n; i++) {
		if (i % 6 == 0)
			len = snprintf(line, sizeof(line), "nvkms: %s:", who);
		len += snprintf(line + len, sizeof(line) - len, " %08x", w[i]);
		if (i % 6 == 5 || i == n - 1)
			printf("%s\n", line);
	}
	tk_total += n;
}

static void
tk_fill(u32 *p, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++)
		p[i] = TK_FILL;
}

static void
tk_regs_reset(u32 *regs)
{

	tk_fill(regs, TK_REGS);
	/* curs507a_space() reads the free count of a PIO channel. */
	regs[NV507A_FREE / 4] = 0x3f;
}

/* The words of a user area or of the sync page that were written. */
static void
tk_written(const char *who, const u32 *p, const u32 *preset, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		u32 was = preset != NULL && i == NV507A_FREE / 4 ?
		    *preset : TK_FILL;

		if (p[i] != was) {
			printf("nvkms: %s: off %03zx %08x\n", who, i * 4, p[i]);
			tk_total++;
		}
	}
}

/* Print what was written since the last call and forget it. */
static void
tk_dump(void)
{
	static const u32 freecount = 0x3f;
	int i;

	for (i = 0; i < tk_nchan; i++) {
		struct tk_chan *c = &tk_chans[i];
		size_t n = c->dmac->push.cur - c->ring;

		if (n != 0 || c->kicks != 0) {
			printf("nvkms: %s: words=%zu kicks=%d\n", c->name, n,
			    c->kicks);
			tk_words(c->name, c->ring, n);
		}
		tk_push_reset(c);
	}
	for (i = 0; i < TK_HEADS; i++) {
		tk_written(i == 0 ? "curs0" : "curs1", tk_pipes[i].cursregs,
		    &freecount, TK_REGS);
		tk_regs_reset(tk_pipes[i].cursregs);
	}
	tk_written("sync", tk_syncpage, NULL, PAGE_SIZE / 4);
	tk_fill(tk_syncpage, PAGE_SIZE / 4);
}

static void
tk_hash(const char *who, int head, const struct nv50_lut *lut)
{
	int b;

	for (b = 0; b < 2; b++) {
		const u8 *p = (const u8 *)lut->mem[b].object.map.ptr;
		u32 h = 2166136261u;
		size_t i;

		for (i = 0; i < TK_LUTSIZE; i++)
			h = (h ^ p[i]) * 16777619u;
		printf("nvkms: lut %s%d buffer %d hash %08x\n", who, head, b,
		    h);
	}
}

/******************************************************************************
 * Setup
 */

static void
tk_lut_init(struct nv50_lut *lut, u32 addr)
{
	int b;

	for (b = 0; b < 2; b++) {
		lut->mem[b].object.map.ptr = tk_alloc(TK_LUTSIZE);
		lut->mem[b].addr = addr + b * 0x10000;
	}
}

static void
tk_pipe_init(struct tk_pipe *p, int index)
{
	static char crtcname[TK_HEADS][8] = { "head-0", "head-1" };
	static char primname[TK_HEADS][8] = { "wndw-0", "wndw-2" };
	static char cursname[TK_HEADS][8] = { "curs-0", "curs-1" };
	struct nv50_head *head;
	struct nv50_wndw *w, *c;

	p->index = index;

	TK_NEW(head);
	p->head = head;
	head->func = &headca7d;
	head->disp = tk_disp;
	head->base.index = index;
	head->base.base.dev = tk_dev;
	head->base.base.index = index;
	head->base.base.name = crtcname[index];
	tk_lut_init(&head->olut, TK_LUT_ADDR + index * 0x100000);

	TK_NEW(w);
	p->wndw = w;
	w->func = tk_wndw_func;
	w->immd = tk_wimm_func;
	w->id = index * 2;
	w->interlock.type = NV50_DISP_INTERLOCK_WNDW;
	w->interlock.data = BIT(index * 2);
	w->interlock.wimm = BIT(index * 2);
	w->plane.dev = tk_dev;
	w->plane.index = index * 2;
	w->plane.name = primname[index];
	w->plane.type = DRM_PLANE_TYPE_PRIMARY;
	w->ntfy = 0x400 + index * 0x40;
	tk_lut_init(&w->ilut, TK_LUT_ADDR + 0x40000 + index * 0x100000);
	tk_chan_init(&w->wndw, "wndw", index * 2);
	tk_chan_init(&w->wimm, "wimm", index * 2);

	TK_NEW(c);
	p->curs = c;
	c->func = tk_curs_func;
	c->immd = tk_cursimm_func;
	c->id = index;
	c->interlock.type = NV50_DISP_INTERLOCK_CURS;
	c->interlock.data = 1 << index;
	c->plane.dev = tk_dev;
	c->plane.index = index * 2 + 1;
	c->plane.name = cursname[index];
	c->plane.type = DRM_PLANE_TYPE_CURSOR;
	p->cursregs = tk_alloc(TK_REGS * sizeof(u32));
	tk_regs_reset(p->cursregs);
	c->wimm.base.user.map.ptr = p->cursregs;
	c->wimm.base.device = &tk_drm->device;

	TK_NEW(p->outp);
	p->outp->base.base.dev = tk_dev;
	p->outp->outp.id = index;
	p->outp->outp.or.id = index;

	TK_NEW(p->connector);
	p->connector->dev = tk_dev;
	p->connector->connector_type = DRM_MODE_CONNECTOR_eDP;
	TK_NEW(p->conn);

	TK_NEW(p->harm);
	TK_NEW(p->hnew);
	TK_NEW(p->warm);
	TK_NEW(p->wnew);
	TK_NEW(p->carm);
	TK_NEW(p->cnew);
}

static void
tk_world_init(void)
{
	struct nouveau_display *display;
	struct nouveau_bo *sync;
	int i;

	TK_NEW(tk_dev);
	TK_NEW(tk_drm);
	TK_NEW(display);
	TK_NEW(tk_disp);
	TK_NEW(tk_core);
	TK_NEW(sync);
	TK_NEW(tk_atom);
	TK_NEW(tk_ctx);

	tk_dev->dev_private = tk_drm;
	tk_drm->dev = tk_dev;
	tk_drm->display = display;
	/* NV_ERROR() reads drm->nvkm->dev. */
	tk_drm->nvkm = tk_alloc(64 * 1024);
	tk_drm->client.device.info.chipset = 0x1a3;
	tk_drm->client.device.info.family = NV_DEVICE_INFO_V0_BLACKWELL;
	display->priv = tk_disp;
	/* disp.c sets this list for a GB20x. */
	display->format_modifiers = wndwca7e_modifiers;

	tk_syncpage = tk_alloc(PAGE_SIZE);
	tk_fill(tk_syncpage, PAGE_SIZE / 4);
	sync->offset = TK_SYNC_ADDR;
	sync->kmap.virtual = tk_syncpage;
	tk_disp->sync = sync;
	tk_disp->core = tk_core;

	tk_core->func = tk_core_func;
	tk_core->disp = tk_disp;
	tk_chan_init(&tk_core->chan, "core", -1);

	for (i = 0; i < TK_HEADS; i++)
		tk_pipe_init(&tk_pipes[i], i);
}

/******************************************************************************
 * The tables, called with fixed values
 */

#define	TK_STEP(...)	do {						\
	printf("nvkms: step " __VA_ARGS__);				\
	printf("\n");							\
} while (0)

/* Call, print the result and what was written. */
#define	TK_DO(what, call)	do {					\
	TK_STEP("%s", what);						\
	printf("nvkms: ret %d\n", (int)(call));			\
	tk_dump();							\
} while (0)

static void
tk_direct_core(void)
{
	u32 interlock[NV50_DISP_INTERLOCK__SIZE] = {};
	const struct nv50_core_func *f = tk_core_func;
	int or;

	if (f == NULL) {
		TK_STEP("direct core skipped: no table");
		return;
	}
	TK_DO("direct core init", f->init(tk_core));
	printf("nvkms: assign_windows=%d\n", tk_core->assign_windows);
	tk_core->assign_windows = false;

	TK_STEP("direct core ntfy_init");
	f->ntfy_init(tk_disp->sync, NV50_DISP_CORE_NTFY);
	tk_dump();

	TK_DO("direct core update", f->update(tk_core, interlock, false));
	interlock[NV50_DISP_INTERLOCK_CORE] = 1;
	interlock[NV50_DISP_INTERLOCK_CURS] = 0x3;
	interlock[NV50_DISP_INTERLOCK_WNDW] = 0x5;
	interlock[NV50_DISP_INTERLOCK_WIMM] = 0x5;
	TK_DO("direct core update ntfy", f->update(tk_core, interlock, true));
	TK_DO("direct core wndw.owner", f->wndw.owner(tk_core));

	for (or = 0; or < 4; or++) {
		TK_DO("direct sor ctrl",
		    f->sor->ctrl(tk_core, or, 0x00000801 + or, NULL));
	}
}

static void
tk_direct_head(struct tk_pipe *p)
{
	static const u8 depths[] = { 6, 5, 2, 0 };
	const struct nv50_head_func *f = p->head->func;
	struct nv50_head_atom *a = p->hnew;
	struct nv50_head *head = p->head;
	int i;

	memset(a, 0, sizeof(*a));
	a->view.iW = 1920;
	a->view.iH = 1080;
	a->view.oW = 2560;
	a->view.oH = 1600;
	a->mode.h.active = 2720;
	a->mode.h.synce = 31;
	a->mode.h.blanke = 111;
	a->mode.h.blanks = 2671;
	a->mode.v.active = 1646;
	a->mode.v.synce = 5;
	a->mode.v.blanke = 42;
	a->mode.v.blanks = 1642;
	a->mode.v.blank2s = 1;
	a->mode.v.blank2e = 0;
	a->mode.v.blankus = 446;
	a->mode.clock = 268500;
	a->or.nhsync = 0;
	a->or.nvsync = 1;
	a->or.crc_raster = 2;
	a->dither.enable = 1;
	a->dither.bits = 1;
	a->dither.mode = 2;
	a->procamp.sat.cos = 0x3ff;
	a->procamp.sat.sin = 0x155;
	a->olut.offset = 0x0000000345678900ULL;
	a->olut.handle = NV50_DISP_HANDLE_VRAM;
	a->olut.size = 1029;
	a->olut.mode = 2;
	a->olut.output_mode = 1;
	a->curs.offset = 0x0000000123456700ULL;
	a->curs.handle = NV50_DISP_HANDLE_VRAM;
	a->curs.format = 0xcf;
	a->curs.layout = 1;

	TK_STEP("direct head %d", p->index);
	TK_DO("head view", f->view(head, a));
	TK_DO("head mode", f->mode(head, a));
	for (i = 0; i < (int)__arraycount(depths); i++) {
		a->or.depth = depths[i];
		TK_DO("head or", f->or(head, a));
		a->or.nhsync = !a->or.nhsync;
		a->or.nvsync = !a->or.nvsync;
	}
	TK_DO("head procamp", f->procamp(head, a));
	TK_DO("head dither", f->dither(head, a));
	TK_DO("head olut_set", f->olut_set(head, a));
	TK_DO("head olut_clr", f->olut_clr(head));
	TK_DO("head curs_set", f->curs_set(head, a));
	TK_DO("head curs_clr", f->curs_clr(head));
	TK_DO("head display_id", f->display_id(head, 0x80000001u));

	f->static_wndw_map(head, a);
	printf("nvkms: calc static_wndw_map owned=%08x\n", (u32)a->wndw.owned);
	printf("nvkms: calc ilut_check %d %d %d olut_size=%d identity=%d\n",
	    f->ilut_check(256), f->ilut_check(1024), f->ilut_check(17),
	    f->olut_size, f->olut_identity);
}

#define	V(x)	((long long)(x))

static void
tk_direct_wndw(struct tk_pipe *p)
{
	const struct nv50_wndw_func *f = p->wndw->func;
	struct nv50_wndw *w = p->wndw;
	struct nv50_wndw_atom *a = p->wnew;
	struct drm_color_ctm *ctm;
	u32 interlock[NV50_DISP_INTERLOCK__SIZE] = {};
	static const int sizes[] = { 0, 256, 1024 };
	int i;

	if (f == NULL) {
		TK_STEP("direct wndw skipped: no table");
		return;
	}
	TK_NEW(ctm);
	for (i = 0; i < 9; i++)
		ctm->matrix[i] = ((u64)(i + 1) << 29) |
		    (i % 4 == 2 ? 1ULL << 63 : 0);

	memset(a, 0, sizeof(*a));
	a->state.plane = &w->plane;
	a->state.src_x = 8 << 16;
	a->state.src_y = 4 << 16;
	a->state.src_w = 2560 << 16;
	a->state.src_h = 1600 << 16;
	a->state.crtc_w = 2560;
	a->state.crtc_h = 1600;
	a->image.offset[0] = 0x0000000234567800ULL;
	a->image.handle[0] = NV50_DISP_HANDLE_WNDW_CTX(0);
	a->image.w = 2568;
	a->image.h = 1604;
	a->image.kind = 6;
	a->image.layout = 0;
	a->image.blockh = 4;
	a->image.blocks[0] = 161;
	a->image.pitch[0] = 0;
	a->image.format = 0xcf;
	a->image.colorspace = 0;
	a->image.mode = 0;
	a->image.interval = 1;
	a->ntfy.handle = NV50_DISP_HANDLE_SYNCBUF;
	a->ntfy.offset = 0x420;
	a->ntfy.awaken = true;
	a->blend.depth = 255;
	a->blend.k1 = 0x80;
	a->blend.src_color = 5;
	a->blend.dst_color = 7;
	a->xlut.handle = NV50_DISP_HANDLE_VRAM;
	a->xlut.i.offset = 0x0000000345670000ULL;
	a->point.x = -5;
	a->point.y = 1599;

	TK_STEP("direct wndw %d", p->index);
	TK_DO("wndw image_set blocklinear", f->image_set(w, a));
	a->image.kind = 0;
	a->image.layout = 1;
	a->image.blockh = 0;
	a->image.blocks[0] = 0;
	a->image.pitch[0] = 10240;
	a->image.interval = 0;
	a->image.mode = 1;
	TK_DO("wndw image_set pitch", f->image_set(w, a));
	TK_DO("wndw image_clr", f->image_clr(w));
	TK_DO("wndw ntfy_set", f->ntfy_set(w, a));
	TK_DO("wndw ntfy_clr", f->ntfy_clr(w));
	TK_STEP("wndw ntfy_reset");
	f->ntfy_reset(tk_disp->sync, 0x420);
	tk_dump();

	for (i = 0; i < (int)__arraycount(sizes); i++) {
		memset(&a->xlut.i, 0, sizeof(a->xlut.i));
		f->ilut(w, a, sizes[i]);
		printf("nvkms: calc ilut %d: size=%lld mode=%lld "
		    "output_mode=%lld load=%d\n", sizes[i], V(a->xlut.i.size),
		    V(a->xlut.i.mode), V(a->xlut.i.output_mode),
		    a->xlut.i.load != NULL);
		a->xlut.i.offset = 0x0000000345670000ULL;
		TK_DO("wndw xlut_set", f->xlut_set(w, a));
	}
	TK_DO("wndw xlut_clr", f->xlut_clr(w));

	f->csc(w, a, ctm);
	TK_STEP("wndw csc matrix");
	for (i = 0; i < 12; i++)
		printf("nvkms: calc csc.matrix[%d]=%08x\n", i,
		    (u32)a->csc.matrix[i]);
	TK_DO("wndw csc_set", f->csc_set(w, a));
	TK_DO("wndw csc_clr", f->csc_clr(w));
	TK_DO("wndw blend_set", f->blend_set(w, a));

	TK_DO("wndw update plain", f->update(w, interlock));
	interlock[NV50_DISP_INTERLOCK_CORE] = 1;
	interlock[NV50_DISP_INTERLOCK_CURS] = 0x2;
	interlock[NV50_DISP_INTERLOCK_WNDW] = 0x55;
	interlock[NV50_DISP_INTERLOCK_WIMM] = w->interlock.data;
	TK_DO("wndw update interlocked", f->update(w, interlock));

	/* Not in the GB20x table; wndwc37e and wndwc57e select them. */
	a->sema.handle = NV50_DISP_HANDLE_SYNCBUF;
	a->sema.offset = 0x800;
	a->sema.acquire = 0x12345678;
	a->sema.release = 0x87654321;
	TK_DO("extra wndwc37e sema_set", wndwc37e_sema_set(w, a));
	TK_DO("extra wndwc37e sema_clr", wndwc37e_sema_clr(w));

	if (w->immd != NULL) {
		TK_DO("wimm point", w->immd->point(w, a));
		memset(interlock, 0, sizeof(interlock));
		TK_DO("wimm update", w->immd->update(w, interlock));
		interlock[NV50_DISP_INTERLOCK_WNDW] = w->interlock.data;
		TK_DO("wimm update interlocked",
		    w->immd->update(w, interlock));
	} else
		TK_STEP("wimm skipped: no table");

	if (p->curs->immd != NULL) {
		a->point.x = -17;
		a->point.y = 1583;
		TK_DO("cursor point", p->curs->immd->point(p->curs, a));
		TK_DO("cursor update",
		    p->curs->immd->update(p->curs, interlock));
	} else
		TK_STEP("cursor immediate skipped: no table");
}

/*
 * The kick and the wait of a DMA channel of disp.c: the wait at the end of the
 * buffer writes the jump of push507c.h.
 */
static void
tk_direct_dmac(void)
{
	struct nv50_dmac *dmac;
	u32 *ring, *regs;
	void *wait, *kick;
	int ret;

	wait = tk_sym("nv50_dmac_wait");
	kick = tk_sym("nv50_dmac_kick");
	if (wait == NULL || kick == NULL) {
		TK_STEP("dmac skipped: no symbol");
		return;
	}
	TK_NEW(dmac);
	ring = tk_alloc(64 * sizeof(u32));
	regs = tk_alloc(TK_REGS * sizeof(u32));
	tk_fill(ring, 64);
	tk_fill(regs, TK_REGS);
	regs[NV507C_GET / 4] = 16 << 2;

	dmac->push.wait = (int (*)(struct nvif_push *, u32))(uintptr_t)wait;
	dmac->push.kick = (void (*)(struct nvif_push *))(uintptr_t)kick;
	dmac->push.mem.object.map.ptr = ring;
	dmac->base.user.map.ptr = regs;
	dmac->base.device = &tk_drm->device;
	dmac->max = 63;
	dmac->put = 60;
	dmac->push.bgn = ring + 60;
	dmac->push.cur = ring + 60;
	dmac->push.end = ring + 60;

	TK_STEP("dmac wait at the end of the buffer");
	ret = PUSH_WAIT(&dmac->push, 8);
	printf("nvkms: ret %d cur=%zd end=%zd dmac.cur=%u put=%u\n", ret,
	    dmac->push.cur - ring, dmac->push.end - ring, (u32)dmac->cur,
	    (u32)dmac->put);
	tk_words("jump", &ring[60], 1);
	tk_words("put", &regs[NV507C_PUT / 4], 1);

	if (ret == 0) {
		PUSH_DATA(&dmac->push, 0x11111111);
		PUSH_DATA(&dmac->push, 0x22222222);
		PUSH_DATA(&dmac->push, 0x33333333);
		PUSH_KICK(&dmac->push);
		TK_STEP("dmac kick");
		tk_words("put", &regs[NV507C_PUT / 4], 1);
		tk_words("ring", ring, 3);
	}
}

/******************************************************************************
 * Atomic check and commit of a fake state
 */

struct tk_mode {
	int clock, hd, hss, hse, ht, vd, vss, vse, vt;
	u32 flags;
};

static const struct tk_mode tk_1280 = {
	108000, 1280, 1328, 1440, 1688, 1024, 1025, 1028, 1066,
	DRM_MODE_FLAG_PHSYNC | DRM_MODE_FLAG_PVSYNC
};
static const struct tk_mode tk_1920 = {
	148500, 1920, 2008, 2052, 2200, 1080, 1084, 1089, 1125,
	DRM_MODE_FLAG_PHSYNC | DRM_MODE_FLAG_PVSYNC
};
static const struct tk_mode tk_2560 = {
	268500, 2560, 2608, 2640, 2720, 1600, 1603, 1609, 1646,
	DRM_MODE_FLAG_PHSYNC | DRM_MODE_FLAG_NVSYNC
};

static void
tk_set_mode(struct drm_display_mode *d, const struct tk_mode *m)
{

	memset(d, 0, sizeof(*d));
	d->clock = m->clock;
	d->hdisplay = m->hd;
	d->hsync_start = m->hss;
	d->hsync_end = m->hse;
	d->htotal = m->ht;
	d->vdisplay = m->vd;
	d->vsync_start = m->vss;
	d->vsync_end = m->vse;
	d->vtotal = m->vt;
	d->flags = m->flags;
	d->type = DRM_MODE_TYPE_DRIVER;
}

static struct tk_fb *
tk_fb_new(u32 format, int w, int h, int pitch, u64 modifier, u64 addr)
{
	struct tk_fb *f;

	TK_NEW(f);
	f->fb.dev = tk_dev;
	f->fb.format = drm_format_info(format);
	f->fb.width = w;
	f->fb.height = h;
	f->fb.pitches[0] = pitch;
	f->fb.flags = DRM_MODE_FB_MODIFIERS;
	f->fb.modifier = modifier;
	f->addr = addr;
	return f;
}

static struct drm_property_blob *
tk_lut_blob(int size, int invert)
{
	struct drm_property_blob *blob;
	struct drm_color_lut *lut;
	int i;

	TK_NEW(blob);
	lut = tk_alloc(size * sizeof(*lut));
	for (i = 0; i < size; i++) {
		int v = i * 0xffff / (size - 1);

		lut[i].red = invert ? 0xffff - v : v;
		lut[i].green = v / 2;
		lut[i].blue = (v * v) >> 16;
	}
	blob->data = lut;
	blob->length = size * sizeof(*lut);
	return blob;
}

/* A new commit on the current state of a pipe. */
static void
tk_begin(struct tk_pipe *p, bool wndw, bool curs, bool conn)
{
	struct drm_atomic_state *state = &tk_atom->state;
	struct drm_crtc *crtc = &p->head->base.base;
	struct nv50_head_atom *h = p->hnew;

	memset(tk_atom, 0, sizeof(*tk_atom));
	memset(tk_crtcs, 0, sizeof(tk_crtcs));
	memset(tk_planes, 0, sizeof(tk_planes));
	memset(tk_conns, 0, sizeof(tk_conns));
	state->dev = tk_dev;
	state->acquire_ctx = tk_ctx;
	state->crtcs = tk_crtcs;
	state->planes = tk_planes;
	state->connectors = tk_conns;
	INIT_LIST_HEAD(&tk_atom->outp);

	*h = *p->harm;
	h->set.mask = 0;
	h->clr.mask = 0;
	h->state.state = state;
	h->state.crtc = crtc;
	h->state.mode_changed = false;
	h->state.active_changed = false;
	h->state.connectors_changed = false;
	h->state.color_mgmt_changed = false;
	h->state.async_flip = false;
	crtc->state = &p->harm->state;
	tk_crtcs[crtc->index].ptr = crtc;
	tk_crtcs[crtc->index].state = &h->state;
	tk_crtcs[crtc->index].old_state = &p->harm->state;
	tk_crtcs[crtc->index].new_state = &h->state;

	if (wndw) {
		int i = p->wndw->plane.index;

		*p->wnew = *p->warm;
		p->wnew->ilut = NULL;
		p->wnew->set.mask = 0;
		p->wnew->clr.mask = 0;
		p->wnew->state.state = state;
		p->wndw->plane.state = &p->warm->state;
		tk_planes[i].ptr = &p->wndw->plane;
		tk_planes[i].state = &p->wnew->state;
		tk_planes[i].old_state = &p->warm->state;
		tk_planes[i].new_state = &p->wnew->state;
	}
	if (curs) {
		int i = p->curs->plane.index;

		*p->cnew = *p->carm;
		p->cnew->ilut = NULL;
		p->cnew->set.mask = 0;
		p->cnew->clr.mask = 0;
		p->cnew->state.state = state;
		p->curs->plane.state = &p->carm->state;
		tk_planes[i].ptr = &p->curs->plane;
		tk_planes[i].state = &p->cnew->state;
		tk_planes[i].old_state = &p->carm->state;
		tk_planes[i].new_state = &p->cnew->state;
	}
	if (conn) {
		p->conn->set.mask = 0;
		p->conn->state.state = state;
		p->conn->state.connector = p->connector;
		p->conn->state.crtc = crtc;
		tk_conns[0].ptr = p->connector;
		tk_conns[0].state = &p->conn->state;
		tk_conns[0].new_state = &p->conn->state;
		state->num_connector = 1;
	}
}

static void
tk_show_head(const struct nv50_head_atom *a)
{

	printf("nvkms: calc view iW=%lld iH=%lld oW=%lld oH=%lld\n",
	    V(a->view.iW), V(a->view.iH), V(a->view.oW), V(a->view.oH));
	printf("nvkms: calc mode clock=%lld interlace=%lld\n",
	    V(a->mode.clock), V(a->mode.interlace));
	printf("nvkms: calc mode.h active=%lld synce=%lld blanke=%lld "
	    "blanks=%lld\n", V(a->mode.h.active), V(a->mode.h.synce),
	    V(a->mode.h.blanke), V(a->mode.h.blanks));
	printf("nvkms: calc mode.v active=%lld synce=%lld blanke=%lld "
	    "blanks=%lld blank2s=%lld blank2e=%lld blankus=%lld\n",
	    V(a->mode.v.active), V(a->mode.v.synce), V(a->mode.v.blanke),
	    V(a->mode.v.blanks), V(a->mode.v.blank2s), V(a->mode.v.blank2e),
	    V(a->mode.v.blankus));
	printf("nvkms: calc or nhsync=%lld nvsync=%lld depth=%lld bpc=%lld\n",
	    V(a->or.nhsync), V(a->or.nvsync), V(a->or.depth), V(a->or.bpc));
	printf("nvkms: calc dither enable=%lld bits=%lld mode=%lld\n",
	    V(a->dither.enable), V(a->dither.bits), V(a->dither.mode));
	printf("nvkms: calc procamp cos=%lld sin=%lld\n",
	    V(a->procamp.sat.cos), V(a->procamp.sat.sin));
	printf("nvkms: calc olut visible=%lld handle=%08llx size=%lld "
	    "mode=%lld output_mode=%lld range=%lld buffer=%lld\n",
	    V(a->olut.visible), V(a->olut.handle), V(a->olut.size),
	    V(a->olut.mode), V(a->olut.output_mode), V(a->olut.range),
	    V(a->olut.buffer));
	printf("nvkms: calc curs visible=%lld format=%lld layout=%lld\n",
	    V(a->curs.visible), V(a->curs.format), V(a->curs.layout));
	printf("nvkms: calc wndw mask=%08llx owned=%08llx olut=%08llx\n",
	    V(a->wndw.mask), V(a->wndw.owned), V(a->wndw.olut));
	printf("nvkms: calc head set olut=%d core=%d curs=%d view=%d mode=%d "
	    "base=%d ovly=%d dither=%d procamp=%d crc=%d or=%d\n",
	    a->set.olut, a->set.core, a->set.curs, a->set.view, a->set.mode,
	    a->set.base, a->set.ovly, a->set.dither, a->set.procamp,
	    a->set.crc, a->set.or);
	printf("nvkms: calc head clr olut=%d core=%d curs=%d\n",
	    a->clr.olut, a->clr.core, a->clr.curs);
}

static void
tk_show_wndw(const char *who, const struct nv50_wndw_atom *a)
{

	printf("nvkms: calc %s visible=%lld ilut=%d\n", who, V(a->visible),
	    a->ilut != NULL);
	printf("nvkms: calc %s image w=%lld h=%lld format=%lld colorspace=%lld "
	    "kind=%lld layout=%lld\n", who, V(a->image.w), V(a->image.h),
	    V(a->image.format), V(a->image.colorspace), V(a->image.kind),
	    V(a->image.layout));
	printf("nvkms: calc %s image blockh=%lld blocks=%lld pitch=%lld "
	    "mode=%lld interval=%lld\n", who, V(a->image.blockh),
	    V(a->image.blocks[0]), V(a->image.pitch[0]), V(a->image.mode),
	    V(a->image.interval));
	printf("nvkms: calc %s blend depth=%lld k1=%lld src=%lld dst=%lld "
	    "point x=%lld y=%lld\n", who, V(a->blend.depth), V(a->blend.k1),
	    V(a->blend.src_color), V(a->blend.dst_color), V(a->point.x),
	    V(a->point.y));
	printf("nvkms: calc %s xlut handle=%08llx size=%lld mode=%lld "
	    "output_mode=%lld csc=%lld\n", who, V(a->xlut.handle),
	    V(a->xlut.i.size), V(a->xlut.i.mode), V(a->xlut.i.output_mode),
	    V(a->csc.valid));
	printf("nvkms: calc %s set ntfy=%d sema=%d xlut=%d csc=%d image=%d "
	    "scale=%d point=%d blend=%d\n", who, a->set.ntfy, a->set.sema,
	    a->set.xlut, a->set.csc, a->set.image, a->set.scale, a->set.point,
	    a->set.blend);
	printf("nvkms: calc %s clr ntfy=%d sema=%d xlut=%d csc=%d image=%d\n",
	    who, a->clr.ntfy, a->clr.sema, a->clr.xlut, a->clr.csc,
	    a->clr.image);
}

/* Atomic check of the planes of the commit and then of the head. */
static bool
tk_check(struct tk_pipe *p, bool wndw, bool curs)
{
	struct drm_atomic_state *state = &tk_atom->state;
	int ret;

	if (wndw) {
		ret = tk_prim_help->atomic_check(&p->wndw->plane, state);
		printf("nvkms: ret wndw atomic_check %d\n", ret);
		if (ret != 0)
			return false;
		tk_show_wndw("wndw", p->wnew);
	}
	if (curs) {
		ret = tk_curs_help->atomic_check(&p->curs->plane, state);
		printf("nvkms: ret curs atomic_check %d\n", ret);
		if (ret != 0)
			return false;
		tk_show_wndw("curs", p->cnew);
	}
	ret = tk_head_help->atomic_check(&p->head->base.base, state);
	printf("nvkms: ret head atomic_check %d\n", ret);
	if (ret != 0)
		return false;
	tk_show_head(p->hnew);
	printf("nvkms: calc lock_core=%d\n", tk_atom->lock_core);
	return true;
}

/* nv50_disp_atomic_commit_core() without the wait for the notifier. */
static void
tk_commit_core(u32 *interlock)
{
	int ret;

	tk_core->func->ntfy_init(tk_disp->sync, NV50_DISP_CORE_NTFY);
	ret = tk_core->func->update(tk_core, interlock, true);
	printf("nvkms: ret core update %d\n", ret);
}

/*
 * The methods of nv50_disp_atomic_commit_tail() in its order, after the work
 * that nv50_disp_atomic_commit() and prepare_fb do on the state.
 */
static void
tk_commit(struct tk_pipe *p, bool wndw, bool curs, bool enable, bool disable,
    bool legacy_cursor)
{
	u32 interlock[NV50_DISP_INTERLOCK__SIZE] = {};
	struct nv50_wndw *wndws[2];
	struct nv50_wndw_atom *atoms[2];
	struct nv50_head_atom *h = p->hnew, *th;
	struct nv50_head *head = p->head;
	struct nv50_wndw_atom *tw;
	int i, n = 0;

	if (wndw) {
		wndws[n] = p->wndw;
		atoms[n++] = p->wnew;
		if (p->wnew->state.fb != NULL) {
			p->wnew->image.offset[0] = container_of(
			    p->wnew->state.fb, struct tk_fb, fb)->addr;
			if (p->wnew->visible)
				p->wnew->image.handle[0] =
				    NV50_DISP_HANDLE_WNDW_CTX(0);
		}
		if (p->wnew->set.image)
			nv50_wndw_ntfy_enable(p->wndw, p->wnew);
		printf("nvkms: calc ntfy handle=%08llx offset=%lld "
		    "awaken=%lld\n", V(p->wnew->ntfy.handle),
		    V(p->wnew->ntfy.offset), V(p->wnew->ntfy.awaken));
	}
	if (curs) {
		wndws[n] = p->curs;
		atoms[n++] = p->cnew;
		if (p->cnew->state.fb != NULL) {
			p->cnew->image.offset[0] = container_of(
			    p->cnew->state.fb, struct tk_fb, fb)->addr;
			if (p->curs->func->prepare != NULL)
				p->curs->func->prepare(p->curs, h, p->cnew);
		}
	}

	if (h->clr.mask) {
		nv50_head_flush_clr(head, h, false);
		interlock[NV50_DISP_INTERLOCK_CORE] |= 1;
	}
	for (i = 0; i < n; i++) {
		if (atoms[i]->clr.mask)
			nv50_wndw_flush_clr(wndws[i], interlock, false,
			    atoms[i]);
	}

	/* The work of nv50_sor_atomic_disable() and _enable() on the core. */
	if (disable || enable) {
		u8 proto = NV887D_SOR_SET_CONTROL_PROTOCOL_DP_A;
		u8 depth = NV837D_SOR_SET_CONTROL_PIXEL_DEPTH_BPP_24_444;

		head->func->display_id(head,
		    enable ? BIT(p->outp->outp.id) : 0);
		/*
		 * As nv50_sor_update() for one head on a SOR.  It has no
		 * second use of its address, so the compiler may change its
		 * arguments: do not call it through the symbol.
		 */
		p->outp->ctrl = 0;
		if (enable) {
			p->outp->ctrl = NVVAL(NV507D, SOR_SET_CONTROL,
			    PROTOCOL, proto) | BIT(head->base.index);
			h->or.depth = depth;
		}
		tk_core->func->sor->ctrl(tk_core, p->outp->outp.or.id,
		    p->outp->ctrl, enable ? h : NULL);
		interlock[NV50_DISP_INTERLOCK_CORE] |= 1;
	}

	if (h->set.mask) {
		nv50_head_flush_set(head, h);
		interlock[NV50_DISP_INTERLOCK_CORE] = 1;
	}

	if (tk_core->assign_windows) {
		tk_core->func->wndw.owner(tk_core);
		tk_commit_core(interlock);
		tk_core->assign_windows = false;
		interlock[NV50_DISP_INTERLOCK_CORE] = 0;
	}

	if (h->set.mask) {
		nv50_head_flush_set_wndw(head, h);
		interlock[NV50_DISP_INTERLOCK_CORE] = 1;
	}

	for (i = 0; i < n; i++) {
		if (!atoms[i]->set.mask && !atoms[i]->clr.mask)
			continue;
		nv50_wndw_flush_set(wndws[i], interlock, atoms[i]);
	}
	for (i = 0; i < n; i++) {
		if ((interlock[wndws[i]->interlock.type] &
		    wndws[i]->interlock.data) &&
		    wndws[i]->func->update != NULL)
			wndws[i]->func->update(wndws[i], interlock);
	}

	if (interlock[NV50_DISP_INTERLOCK_CORE]) {
		if (interlock[NV50_DISP_INTERLOCK_BASE] ||
		    interlock[NV50_DISP_INTERLOCK_OVLY] ||
		    interlock[NV50_DISP_INTERLOCK_WNDW] ||
		    !legacy_cursor)
			tk_commit_core(interlock);
		else
			tk_core->func->update(tk_core, interlock, false);
	}

	printf("nvkms: calc interlock core=%08x curs=%08x base=%08x "
	    "ovly=%08x wndw=%08x wimm=%08x\n",
	    interlock[NV50_DISP_INTERLOCK_CORE],
	    interlock[NV50_DISP_INTERLOCK_CURS],
	    interlock[NV50_DISP_INTERLOCK_BASE],
	    interlock[NV50_DISP_INTERLOCK_OVLY],
	    interlock[NV50_DISP_INTERLOCK_WNDW],
	    interlock[NV50_DISP_INTERLOCK_WIMM]);
	tk_dump();

	/* The new state becomes the current one. */
	th = p->harm;
	p->harm = p->hnew;
	p->hnew = th;
	if (wndw) {
		tw = p->warm;
		p->warm = p->wnew;
		p->wnew = tw;
	}
	if (curs) {
		tw = p->carm;
		p->carm = p->cnew;
		p->cnew = tw;
	}
}

/* The properties that nouveau_connector.c sets on a new connector state. */
static void
tk_conn_defaults(struct nouveau_conn_atom *c)
{

	memset(c, 0, sizeof(*c));
	c->dither.mode = DITHERING_MODE_AUTO;
	c->dither.depth = DITHERING_DEPTH_AUTO;
	c->scaler.mode = DRM_MODE_SCALE_NONE;
	c->scaler.underscan.mode = UNDERSCAN_OFF;
	c->procamp.color_vibrance = 150;
	c->procamp.vibrant_hue = 90;
}

static void
tk_crtc_on(struct nv50_head_atom *h, const struct tk_mode *user,
    const struct tk_mode *out)
{

	h->state.enable = true;
	h->state.active = true;
	h->state.mode_changed = true;
	h->state.active_changed = true;
	h->state.connectors_changed = true;
	tk_set_mode(&h->state.mode, user);
	tk_set_mode(&h->state.adjusted_mode, out);
	/* from the atomic check of the output */
	h->or.bpc = 8;
	h->base.depth = 24;
}

static void
tk_plane_on(struct nv50_wndw *w, struct nv50_wndw_atom *a,
    struct drm_crtc *crtc, struct tk_fb *fb, int x, int y, int width,
    int height)
{

	a->state.plane = &w->plane;
	a->state.crtc = crtc;
	a->state.fb = &fb->fb;
	a->state.crtc_x = x;
	a->state.crtc_y = y;
	a->state.crtc_w = width;
	a->state.crtc_h = height;
	a->state.src_x = 0;
	a->state.src_y = 0;
	a->state.src_w = width << 16;
	a->state.src_h = height << 16;
	a->state.alpha = 0xffff;
	a->state.pixel_blend_mode = DRM_MODE_BLEND_PREMULTI;
	a->state.rotation = DRM_MODE_ROTATE_0;
	a->state.normalized_zpos =
	    w->plane.type == DRM_PLANE_TYPE_CURSOR ? 255 : 0;
}

static void
tk_plane_off(struct nv50_wndw_atom *a)
{

	a->state.crtc = NULL;
	a->state.fb = NULL;
}

/* The calculations of the atomic check of a head, without a commit. */
static void
tk_calc_head(struct tk_pipe *p)
{
	static const struct {
		const char *name;
		const struct tk_mode *user;
		int scale;
		bool full;
		int underscan, hborder, vborder;
		int bpc, depth, dither, ditherdepth, vibrance, hue;
	} c[] = {
		{ "scale none", &tk_1920, DRM_MODE_SCALE_NONE, false,
		  UNDERSCAN_OFF, 0, 0, 8, 24, -1, -1, 150, 90 },
		{ "scale full panel", &tk_1920, DRM_MODE_SCALE_NONE, true,
		  UNDERSCAN_OFF, 0, 0, 8, 30, -1, -1, 100, 90 },
		{ "scale aspect", &tk_1920, DRM_MODE_SCALE_ASPECT, false,
		  UNDERSCAN_OFF, 0, 0, 6, 24, -1, -1, 0, 180 },
		{ "scale aspect 5:4", &tk_1280, DRM_MODE_SCALE_ASPECT, false,
		  UNDERSCAN_OFF, 0, 0, 10, 30, DITHERING_MODE_STATIC2X2, -1,
		  200, 0 },
		{ "scale center", &tk_1280, DRM_MODE_SCALE_CENTER, false,
		  UNDERSCAN_OFF, 0, 0, 6, 18, DITHERING_MODE_TEMPORAL,
		  DITHERING_DEPTH_6BPC, 150, 90 },
		{ "underscan", &tk_1920, DRM_MODE_SCALE_FULLSCREEN, false,
		  UNDERSCAN_ON, 0, 0, 8, 24, DITHERING_MODE_OFF, -1, 150, 90 },
		{ "underscan borders", &tk_1920, DRM_MODE_SCALE_FULLSCREEN,
		  false, UNDERSCAN_ON, 32, 16, 8, 24, DITHERING_MODE_DYNAMIC2X2,
		  DITHERING_DEPTH_8BPC, 150, 90 },
	};
	int i;

	for (i = 0; i < (int)__arraycount(c); i++) {
		struct nv50_head_atom *h;

		TK_STEP("calc head %s", c[i].name);
		memset(p->harm, 0, sizeof(*p->harm));
		tk_conn_defaults(p->conn);
		tk_begin(p, false, false, true);
		h = p->hnew;
		tk_crtc_on(h, c[i].user, &tk_2560);
		h->or.bpc = c[i].bpc;
		h->base.depth = c[i].depth;
		p->conn->scaler.mode = c[i].scale;
		p->conn->scaler.full = c[i].full;
		p->conn->scaler.underscan.mode = c[i].underscan;
		p->conn->scaler.underscan.hborder = c[i].hborder;
		p->conn->scaler.underscan.vborder = c[i].vborder;
		if (c[i].dither >= 0)
			p->conn->dither.mode = c[i].dither;
		if (c[i].ditherdepth >= 0)
			p->conn->dither.depth = c[i].ditherdepth;
		p->conn->procamp.color_vibrance = c[i].vibrance;
		p->conn->procamp.vibrant_hue = c[i].hue;
		tk_check(p, false, false);
		tk_dump();
	}
}

/* One commit: check, then the methods. */
#define	TK_COMMIT(p, wndw, curs, enable, disable, legacy)	do {	\
	if (tk_check((p), (wndw), (curs)))				\
		tk_commit((p), (wndw), (curs), (enable), (disable),	\
		    (legacy));						\
	else								\
		printf("nvkms: commit skipped\n");			\
} while (0)

/* The life of one head: mode set, flips, cursor, LUTs, disable. */
static void
tk_scenario(struct tk_pipe *p, const struct tk_mode *m)
{
	struct drm_crtc *crtc = &p->head->base.base;
	const int w = m->hd, h = m->vd, pitch = roundup(m->hd * 4, 256);
	struct tk_fb *lin, *tiled, *deep, *curs64, *curs256;
	struct drm_property_blob *gamma256, *gamma1024, *degamma, *ctmblob;
	struct drm_color_ctm *ctm;
	int i;

	lin = tk_fb_new(DRM_FORMAT_XRGB8888, w, h, pitch,
	    DRM_FORMAT_MOD_LINEAR, TK_FB_ADDR);
	tiled = tk_fb_new(DRM_FORMAT_XRGB8888, w, h, pitch,
	    DRM_FORMAT_MOD_NVIDIA_BLOCK_LINEAR_2D(0, 1, 2, 0x06, 4),
	    TK_FB_ADDR + 0x02000000);
	deep = tk_fb_new(DRM_FORMAT_XBGR2101010, w, h, pitch,
	    DRM_FORMAT_MOD_NVIDIA_BLOCK_LINEAR_2D(0, 1, 2, 0x06, 4),
	    TK_FB_ADDR + 0x04000000);
	curs64 = tk_fb_new(DRM_FORMAT_ARGB8888, 64, 64, 64 * 4,
	    DRM_FORMAT_MOD_LINEAR, TK_CURS_ADDR);
	curs256 = tk_fb_new(DRM_FORMAT_ARGB8888, 256, 256, 256 * 4,
	    DRM_FORMAT_MOD_LINEAR, TK_CURS_ADDR + 0x40000);
	gamma256 = tk_lut_blob(256, 0);
	gamma1024 = tk_lut_blob(1024, 1);
	degamma = tk_lut_blob(256, 1);
	TK_NEW(ctm);
	for (i = 0; i < 9; i += 4)
		ctm->matrix[i] = 1ULL << 31;
	TK_NEW(ctmblob);
	ctmblob->data = ctm;
	ctmblob->length = sizeof(*ctm);

	memset(p->harm, 0, sizeof(*p->harm));
	memset(p->warm, 0, sizeof(*p->warm));
	memset(p->carm, 0, sizeof(*p->carm));
	p->wndw->ntfy = 0x400 + p->index * 0x40;
	tk_core->assign_windows = true;
	tk_conn_defaults(p->conn);
	p->outp->ctrl = 0;

	TK_STEP("head %d %dx%d enable", p->index, w, h);
	tk_begin(p, true, false, true);
	tk_crtc_on(p->hnew, m, m);
	if (p->head->func->static_wndw_map != NULL)
		p->head->func->static_wndw_map(p->head, p->hnew);
	tk_plane_on(p->wndw, p->wnew, crtc, lin, 0, 0, w, h);
	TK_COMMIT(p, true, false, true, false, false);
	tk_hash("olut", p->index, &p->head->olut);
	tk_hash("ilut", p->index, &p->wndw->ilut);

	TK_STEP("head %d flip", p->index);
	tk_begin(p, true, false, false);
	tk_plane_on(p->wndw, p->wnew, crtc, tiled, 0, 0, w, h);
	TK_COMMIT(p, true, false, false, false, false);

	TK_STEP("head %d async flip", p->index);
	tk_begin(p, true, false, false);
	p->hnew->state.async_flip = true;
	tk_plane_on(p->wndw, p->wnew, crtc, lin, 0, 0, w, h);
	TK_COMMIT(p, true, false, false, false, false);

	TK_STEP("head %d flip to 10 bits", p->index);
	tk_begin(p, true, false, false);
	tk_plane_on(p->wndw, p->wnew, crtc, deep, 0, 0, w, h);
	TK_COMMIT(p, true, false, false, false, false);

	TK_STEP("head %d plane move", p->index);
	tk_begin(p, true, false, false);
	tk_plane_on(p->wndw, p->wnew, crtc, deep, 16, 8, w, h);
	TK_COMMIT(p, true, false, false, false, false);

	if (p->curs->func != NULL && tk_curs_help != NULL) {
		TK_STEP("head %d cursor set", p->index);
		tk_begin(p, false, true, false);
		tk_plane_on(p->curs, p->cnew, crtc, curs64, 100, 200, 64, 64);
		TK_COMMIT(p, false, true, false, false, false);

		TK_STEP("head %d cursor move", p->index);
		tk_begin(p, false, true, false);
		tk_plane_on(p->curs, p->cnew, crtc, curs64, -10, h - 9, 64,
		    64);
		TK_COMMIT(p, false, true, false, false, true);

		TK_STEP("head %d cursor update", p->index);
		tk_begin(p, false, true, false);
		tk_plane_on(p->curs, p->cnew, crtc, curs256, -10, h - 9, 256,
		    256);
		TK_COMMIT(p, false, true, false, false, false);

		TK_STEP("head %d cursor clear", p->index);
		tk_begin(p, false, true, false);
		tk_plane_off(p->cnew);
		TK_COMMIT(p, false, true, false, false, false);

		TK_STEP("head %d cursor set again", p->index);
		tk_begin(p, false, true, false);
		tk_plane_on(p->curs, p->cnew, crtc, curs256, 0, 0, 256, 256);
		TK_COMMIT(p, false, true, false, false, false);
	} else
		TK_STEP("cursor skipped: no table");

	TK_STEP("head %d gamma 256", p->index);
	tk_begin(p, true, false, false);
	p->hnew->state.gamma_lut = gamma256;
	p->hnew->state.color_mgmt_changed = true;
	TK_COMMIT(p, true, false, false, false, false);
	tk_hash("olut", p->index, &p->head->olut);

	TK_STEP("head %d gamma 1024", p->index);
	tk_begin(p, true, false, false);
	p->hnew->state.gamma_lut = gamma1024;
	p->hnew->state.color_mgmt_changed = true;
	TK_COMMIT(p, true, false, false, false, false);
	tk_hash("olut", p->index, &p->head->olut);

	TK_STEP("head %d degamma and ctm", p->index);
	tk_begin(p, true, false, false);
	p->hnew->state.degamma_lut = degamma;
	p->hnew->state.ctm = ctmblob;
	p->hnew->state.color_mgmt_changed = true;
	TK_COMMIT(p, true, false, false, false, false);
	tk_hash("ilut", p->index, &p->wndw->ilut);

	TK_STEP("head %d luts removed", p->index);
	tk_begin(p, true, false, false);
	p->hnew->state.gamma_lut = NULL;
	p->hnew->state.degamma_lut = NULL;
	p->hnew->state.ctm = NULL;
	p->hnew->state.color_mgmt_changed = true;
	TK_COMMIT(p, true, false, false, false, false);

	TK_STEP("head %d plane disable", p->index);
	tk_begin(p, true, false, false);
	tk_plane_off(p->wnew);
	TK_COMMIT(p, true, false, false, false, false);

	TK_STEP("head %d disable", p->index);
	tk_begin(p, false, p->curs->func != NULL && tk_curs_help != NULL,
	    false);
	p->hnew->state.enable = false;
	p->hnew->state.active = false;
	p->hnew->state.mode_changed = true;
	p->hnew->state.active_changed = true;
	p->hnew->state.connectors_changed = true;
	if (p->curs->func != NULL && tk_curs_help != NULL) {
		tk_plane_off(p->cnew);
		TK_COMMIT(p, false, true, false, true, false);
	} else
		TK_COMMIT(p, false, false, false, true, false);
}

static void
tk_run(void)
{
	int i;

	tk_nmem = 0;
	tk_nchan = 0;
	tk_total = 0;

	tk_lookup();
	tk_world_init();

	tk_direct_core();
	for (i = 0; i < TK_HEADS; i++)
		tk_direct_head(&tk_pipes[i]);
	for (i = 0; i < TK_HEADS; i++)
		tk_direct_wndw(&tk_pipes[i]);
	tk_direct_dmac();

	if (tk_core_func == NULL || tk_wndw_func == NULL ||
	    tk_head_help == NULL || tk_prim_help == NULL) {
		TK_STEP("atomic check and commit skipped: a table is missing");
	} else {
		tk_calc_head(&tk_pipes[0]);
		tk_scenario(&tk_pipes[0], &tk_1280);
		tk_scenario(&tk_pipes[0], &tk_1920);
		tk_scenario(&tk_pipes[0], &tk_2560);
		tk_scenario(&tk_pipes[1], &tk_2560);
	}

	printf("nvkms: done %u words\n", tk_total);
	tk_free_all();
}

static int
nouveau618_test_modcmd(modcmd_t cmd, void *arg __unused)
{

	switch (cmd) {
	case MODULE_CMD_INIT:
		tk_run();
		return 0;
	case MODULE_CMD_FINI:
		return 0;
	default:
		return ENOTTY;
	}
}
