/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVKM_RUNLIST_HOST_H_
#define _EMBERBSD_NVKM_RUNLIST_HOST_H_

#include <core/intr.h>
#include <linux/atomic.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>

struct nvkm_cctx;
struct nvkm_cgrp;
struct nvkm_chan;
struct nvkm_engn;
struct nvkm_memory;
struct nvkm_object;
struct nvkm_runl;
struct nvkm_vctx;
enum nvkm_subdev_type;

struct nvkm_runl_func {
	void (*init)(struct nvkm_runl *);
	void (*fini)(struct nvkm_runl *);
	void (*insert_cgrp)(struct nvkm_cgrp *, struct nvkm_memory *, u64);
	void (*insert_chan)(struct nvkm_chan *, struct nvkm_memory *, u64);
	void (*commit)(struct nvkm_runl *, struct nvkm_memory *, u32, int);
	int (*update)(struct nvkm_runl *);
	int (*wait)(struct nvkm_runl *);
	bool (*pending)(struct nvkm_runl *);
	void (*preempt)(struct nvkm_runl *);
	bool (*preempt_pending)(struct nvkm_runl *);
	void (*block)(struct nvkm_runl *, u32);
	void (*allow)(struct nvkm_runl *, u32);
	void (*fault_clear)(struct nvkm_runl *);
	int runqs;
	u8 size;
};

struct nvkm_engn_func {
	int (*ctor)(struct nvkm_engn *, struct nvkm_vctx *);
	int (*ctor2)(struct nvkm_engn *, struct nvkm_vctx *, struct nvkm_chan *);
	void (*bind)(struct nvkm_engn *, struct nvkm_cctx *, struct nvkm_chan *);
	int (*cxid)(struct nvkm_engn *, bool *);
	bool (*chsw)(struct nvkm_engn *);
	int (*nonstall)(struct nvkm_engn *);
	int (*ramht_add)(struct nvkm_engn *, struct nvkm_object *, struct nvkm_chan *);
	void (*ramht_del)(struct nvkm_chan *, int);
	void (*mmu_fault_trigger)(struct nvkm_engn *);
	bool (*mmu_fault_triggered)(struct nvkm_engn *);
};

#define NVKM_CHAN_EVENT_ERRORED (1U << 0)

/* The FIFO provider owns the allocations and serializes runlist updates. */
struct nvkm_runl {
	struct nvkm_fifo *fifo;
	const struct nvkm_runl_func *func;
	struct list_head head;
	struct list_head engns;
	struct list_head cgrps;
	struct nvkm_chid *cgid;
	struct nvkm_chid *chid;
	struct nvkm_runq *runq[2];
	int runq_nr;
	struct nvkm_inth inth;
	struct {
		struct nvkm_inth inth;
		int vector;
	} nonstall;
	struct mutex mutex;
	struct work_struct work;
	struct nvkm_memory *mem;
	atomic_t changed;
	atomic_t rc_triggered;
	atomic_t rc_pending;
	u32 addr;
	u32 offset;
	u32 chan;
	int cgrp_nr;
	int chan_nr;
	int blocked;
	int id;
	u16 doorbell;
};

struct nvkm_engn {
	struct nvkm_runl *runl;
	struct nvkm_engine *engine;
	const struct nvkm_engn_func *func;
	struct list_head head;
	struct {
		u32 desc;
		u32 size;
	} rm;
	int id;
	int fault;
};

#define nvkm_runl_first(fifo) \
	list_first_entry(&(fifo)->runls, struct nvkm_runl, head)
#define nvkm_runl_foreach(item, fifo) \
	list_for_each_entry((item), &(fifo)->runls, head)
#define nvkm_runl_foreach_cond(item, fifo, predicate) \
	nvkm_list_foreach(item, &(fifo)->runls, head, (predicate))
#define nvkm_runl_find_engn(item, list, predicate) \
	nvkm_list_find(item, &(list)->engns, head, (predicate))
#define nvkm_runl_foreach_engn(item, list) \
	list_for_each_entry((item), &(list)->engns, head)
#define nvkm_runl_foreach_engn_cond(item, list, predicate) \
	nvkm_list_foreach(item, &(list)->engns, head, (predicate))
#define nvkm_runl_foreach_cgrp(item, list) \
	list_for_each_entry((item), &(list)->cgrps, head)
#define nvkm_runl_foreach_cgrp_safe(item, next, list) \
	list_for_each_entry_safe((item), (next), &(list)->cgrps, head)

#define RUNL_PRINT(runlist, level, fn, fmt, ...) \
	nvkm_printk__(&(runlist)->fifo->engine.subdev, NV_DBG_##level, fn, \
	    "%06x:" fmt, (runlist)->addr, ##__VA_ARGS__)
#define RUNL_ERROR(r, fmt, ...) RUNL_PRINT(r, ERROR, err, " " fmt "\n", ##__VA_ARGS__)
#define RUNL_DEBUG(r, fmt, ...) RUNL_PRINT(r, DEBUG, info, " " fmt "\n", ##__VA_ARGS__)
#define RUNL_TRACE(r, fmt, ...) RUNL_PRINT(r, TRACE, info, " " fmt "\n", ##__VA_ARGS__)
#define ENGN_PRINT(engn, level, fn, fmt, ...) \
	RUNL_PRINT((engn)->runl, level, fn, "%02d[%8s]:" fmt, (engn)->id, \
	    (engn)->engine->subdev.name, ##__VA_ARGS__)
#define ENGN_DEBUG(e, fmt, ...) ENGN_PRINT(e, DEBUG, info, " " fmt "\n", ##__VA_ARGS__)

struct nvkm_runl * nvkm_runl_new(struct nvkm_fifo *fifo, int runi, u32 addr, int
    id_nr);
struct nvkm_runl * nvkm_runl_get(struct nvkm_fifo *fifo, int runi, u32 addr);
struct nvkm_engn * nvkm_runl_add(struct nvkm_runl *runl, int engi, const struct
    nvkm_engn_func *func, enum nvkm_subdev_type type, int inst);
void nvkm_runl_del(struct nvkm_runl *runl);
void nvkm_runl_fini(struct nvkm_runl *runl);
void nvkm_runl_block(struct nvkm_runl *runl);
void nvkm_runl_allow(struct nvkm_runl *runl);
void nvkm_runl_update_locked(struct nvkm_runl *runl, bool wait);
bool nvkm_runl_update_pending(struct nvkm_runl *runl);
int nvkm_runl_preempt_wait(struct nvkm_runl *runl);
void nvkm_runl_rc_engn(struct nvkm_runl *runl, struct nvkm_engn *engn);
void nvkm_runl_rc_cgrp(struct nvkm_cgrp *cgrp);
struct nvkm_cgrp * nvkm_runl_cgrp_get_cgid(struct nvkm_runl *runl, int id,
    unsigned long *pirqflags);
struct nvkm_chan * nvkm_runl_chan_get_chid(struct nvkm_runl *runl, int id,
    unsigned long *pirqflags);
struct nvkm_chan * nvkm_runl_chan_get_inst(struct nvkm_runl *runl, u64 inst,
    unsigned long *pirqflags);

#endif
