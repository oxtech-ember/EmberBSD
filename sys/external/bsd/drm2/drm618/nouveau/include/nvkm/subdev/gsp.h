/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_GSP_HOST_INTERFACE_H_
#define _EMBERBSD_GSP_HOST_INTERFACE_H_

#include <core/subdev.h>
#include <core/falcon.h>
#include <core/firmware.h>
#include <linux/idr.h>
#include <linux/workqueue.h>

/* RPC ring and GSP page tables use 4 KiB pages regardless of host pages. */
#define GSP_PAGE_SHIFT 12
#define GSP_PAGE_SIZE (1UL << GSP_PAGE_SHIFT)

struct nvkm_gsp;
struct nvkm_gsp_event;

typedef void (*nvkm_gsp_event_func)(struct nvkm_gsp_event *, void *, u32);
typedef int (*nvkm_gsp_msg_ntfy_func)(void *, u32, void *, u32);

enum nvkm_gsp_rpc_reply_policy {
	NVKM_GSP_RPC_REPLY_NOWAIT,
	NVKM_GSP_RPC_REPLY_NOSEQ,
	NVKM_GSP_RPC_REPLY_RECV,
	NVKM_GSP_RPC_REPLY_POLL
};

/* Kernel bookkeeping. Firmware messages have independent wire definitions. */
struct nvkm_gsp_mem {
	void *data;
	struct device *dev;
	dma_addr_t addr;
	size_t size;
};

struct nvkm_gsp_radix3 {
	struct sg_table lvl2;
	struct nvkm_gsp_mem lvl0;
	struct nvkm_gsp_mem lvl1;
};

struct nvkm_gsp_client;

struct nvkm_gsp_object {
	u32 handle;
	struct nvkm_gsp_client *client;
	struct nvkm_gsp_object *parent;
};

struct nvkm_gsp_client {
	struct nvkm_gsp *gsp;
	struct list_head events;
	struct nvkm_gsp_object object;
};

struct nvkm_gsp_device {
	struct nvkm_gsp_object subdevice;
	struct nvkm_gsp_object object;
};

struct nvkm_gsp_event {
	struct list_head head;
	struct nvkm_gsp_object object;
	nvkm_gsp_event_func func;
	struct nvkm_gsp_device *device;
	u32 id;
};

struct ember_gsp_range {
	u64 size;
	u64 addr;
};

struct ember_gsp_bar_state {
	u64 rm_bar2_pdb;
	u64 rm_bar1_pdb;
};

struct ember_gsp_fb_state {
	struct ember_gsp_range region[16];
	struct ember_gsp_range heap;
	u32 rsvd_size;
	int region_nr;
	u64 addr;
	u64 size;
	struct {
		struct ember_gsp_range vga_workspace;
		u64 size;
		u64 addr;
	} bios;
	struct {
		struct ember_gsp_range boot;
		struct ember_gsp_range elf;
		struct ember_gsp_range frts;
		struct ember_gsp_range heap;
		u64 size;
		u64 addr;
	} wpr2;
};

struct nvkm_gsp_msgq_ntfy {
	nvkm_gsp_msg_ntfy_func func;
	void *priv;
	u32 fn;
};

struct nvkm_gsp_cmdq {
	u32 *wptr;
	u32 *rptr;
	u32 seq;
	u32 cnt;
	struct mutex mutex;
};

struct nvkm_gsp_msgq {
	struct work_struct work;
	struct nvkm_gsp_msgq_ntfy ntfy[16];
	int ntfy_nr;
	u32 *wptr;
	u32 *rptr;
	u32 cnt;
	struct mutex mutex;
};

#ifdef CONFIG_DEBUG_FS
#include <linux/debugfs.h>
#endif

struct nvkm_gsp {
	struct nvkm_subdev subdev;
	const struct nvkm_gsp_func *func;
	struct nvkm_rm *rm;
	struct nvkm_falcon falcon;
	struct nvkm_firmware fw;
	bool running;
	struct {
		const struct firmware *rm;
		const struct firmware *fmc;
		const struct firmware *bl;
		struct {
			const struct firmware *unload;
			const struct firmware *load;
		} booter;
		struct {
			struct nvkm_falcon_fw sb;
		} falcon;
	} fws;
	struct {
		struct nvkm_falcon_fw unload;
		struct nvkm_falcon_fw load;
	} booter;
	struct {
		u8 *hash;
		u8 *pkey;
		u8 *sig;
		struct nvkm_gsp_mem fw;
		struct nvkm_gsp_mem args;
	} fmc;
	struct {
		u32 app_version;
		u32 code_offset;
		u32 data_offset;
		u32 manifest_offset;
		struct nvkm_gsp_mem fw;
	} boot;
	struct nvkm_gsp_mem sig;
	struct nvkm_gsp_mem wpr_meta;
	struct nvkm_gsp_radix3 radix3;
	struct ember_gsp_bar_state bar;
	struct ember_gsp_fb_state fb;
	struct {
		struct nvkm_gsp_mem meta;
		struct nvkm_gsp_radix3 radix3;
		struct sg_table fbsr;
		struct sg_table sgt;
	} sr;
	struct {
		struct nvkm_gsp_mem mem;
		struct {
			void *ptr;
			u32 size;
		} cmdq, msgq;
		struct {
			u64 *ptr;
			int nr;
			u32 size;
		} ptes;
	} shm;
	struct nvkm_gsp_mem libos;
	struct nvkm_gsp_mem rmargs;
	struct nvkm_gsp_mem loginit;
	struct nvkm_gsp_mem logintr;
	struct nvkm_gsp_mem logrm;
	struct nvkm_gsp_cmdq cmdq;
	struct nvkm_gsp_msgq msgq;
	u32 rpc_seq;
	struct {
		struct nvkm_gsp_client client;
		struct nvkm_gsp_device device;
	} internal;
	struct {
		struct idr idr;
		struct mutex mutex;
	} client_id;
	struct list_head registry_list;
	size_t registry_rpc_size;
	struct {
		int inst;
		enum nvkm_subdev_type type;
		u32 stall;
		u32 nonstall;
	} intr[32];
	int intr_nr;
	struct {
		u8 gpcs;
		u8 tpcs;
	} gr;
#ifdef CONFIG_DEBUG_FS
	struct {
		struct dentry *parent;
		struct dentry *pmu;
		struct dentry *init;
		struct dentry *intr;
		struct dentry *rm;
	} debugfs;
	struct debugfs_blob_wrapper blob_pmu;
	struct debugfs_blob_wrapper blob_init;
	struct debugfs_blob_wrapper blob_intr;
	struct debugfs_blob_wrapper blob_rm;
#endif
};

#define nvkm_gsp(sub) container_of((sub), struct nvkm_gsp, subdev)

int nvkm_gsp_mem_ctor(struct nvkm_gsp *, size_t, struct nvkm_gsp_mem *);
void nvkm_gsp_mem_dtor(struct nvkm_gsp_mem *);
int nvkm_gsp_sg(struct nvkm_device *, u64, struct sg_table *);
void nvkm_gsp_sg_free(struct nvkm_device *, struct sg_table *);
int nvkm_gsp_client_ctor(struct nvkm_gsp *, struct nvkm_gsp_client *);
void nvkm_gsp_client_dtor(struct nvkm_gsp_client *);
int nvkm_gsp_intr_stall(struct nvkm_gsp *, enum nvkm_subdev_type, int);
int nvkm_gsp_intr_nonstall(struct nvkm_gsp *, enum nvkm_subdev_type, int);

int gv100_gsp_new(struct nvkm_device *, enum nvkm_subdev_type, int, struct nvkm_gsp **);
int tu102_gsp_new(struct nvkm_device *, enum nvkm_subdev_type, int, struct nvkm_gsp **);
int tu116_gsp_new(struct nvkm_device *, enum nvkm_subdev_type, int, struct nvkm_gsp **);
int ga100_gsp_new(struct nvkm_device *, enum nvkm_subdev_type, int, struct nvkm_gsp **);
int ga102_gsp_new(struct nvkm_device *, enum nvkm_subdev_type, int, struct nvkm_gsp **);
int gh100_gsp_new(struct nvkm_device *, enum nvkm_subdev_type, int, struct nvkm_gsp **);
int ad102_gsp_new(struct nvkm_device *, enum nvkm_subdev_type, int, struct nvkm_gsp **);
int gb100_gsp_new(struct nvkm_device *, enum nvkm_subdev_type, int, struct nvkm_gsp **);
int gb202_gsp_new(struct nvkm_device *, enum nvkm_subdev_type, int, struct nvkm_gsp **);

#include <rm/rm.h>

static inline bool
nvkm_gsp_rm(struct nvkm_gsp *gsp)
{
	return gsp != NULL && (gsp->fw.img != NULL || gsp->fws.rm != NULL);
}

static inline const struct nvkm_rm_api *
ember_gsp_object_api(struct nvkm_gsp_object *object)
{
	return object->client->gsp->rm->api;
}

static inline void *
nvkm_gsp_rpc_get(struct nvkm_gsp *gsp, u32 opcode, u32 length)
{
	return gsp->rm->api->rpc->get(gsp, opcode, length);
}

static inline void *
nvkm_gsp_rpc_push(struct nvkm_gsp *gsp, void *payload,
    enum nvkm_gsp_rpc_reply_policy policy, u32 length)
{
	return gsp->rm->api->rpc->push(gsp, payload, policy, length);
}

static inline void
nvkm_gsp_rpc_done(struct nvkm_gsp *gsp, void *reply)
{
	gsp->rm->api->rpc->done(gsp, reply);
}

static inline void *
nvkm_gsp_rpc_rd(struct nvkm_gsp *gsp, u32 opcode, u32 length)
{
	void *payload = nvkm_gsp_rpc_get(gsp, opcode, length);

	if (!IS_ERR_OR_NULL(payload))
		payload = nvkm_gsp_rpc_push(gsp, payload, NVKM_GSP_RPC_REPLY_RECV, length);
	return payload;
}

static inline int
nvkm_gsp_rpc_wr(struct nvkm_gsp *gsp, void *payload, enum nvkm_gsp_rpc_reply_policy policy)
{
	return PTR_ERR_OR_ZERO(nvkm_gsp_rpc_push(gsp, payload, policy, 0));
}

static inline void *
nvkm_gsp_rm_ctrl_get(struct nvkm_gsp_object *object, u32 command, u32 length)
{
	return ember_gsp_object_api(object)->ctrl->get(object, command, length);
}

static inline int
nvkm_gsp_rm_ctrl_push(struct nvkm_gsp_object *object, void *payload_cell, u32 length)
{
	void *payload;
	int error;

	/* Callers store the reply pointer in a cell typed for the RPC message. */
	memcpy(&payload, payload_cell, sizeof(payload));
	error = ember_gsp_object_api(object)->ctrl->push(object, &payload, length);
	memcpy(payload_cell, &payload, sizeof(payload));
	return error;
}

static inline void
nvkm_gsp_rm_ctrl_done(struct nvkm_gsp_object *object, void *reply)
{
	ember_gsp_object_api(object)->ctrl->done(object, reply);
}

static inline void *
nvkm_gsp_rm_ctrl_rd(struct nvkm_gsp_object *object, u32 command, u32 length)
{
	void *response = nvkm_gsp_rm_ctrl_get(object, command, length);

	int error;

	if (IS_ERR(response))
		return response;
	error = nvkm_gsp_rm_ctrl_push(object, &response, length);
	if (error == 0)
		return response;

	/* A successful transport may carry an RM error and an owned reply. */
	if (response != NULL)
		nvkm_gsp_rm_ctrl_done(object, response);
	return ERR_PTR(error);
}

static inline int
nvkm_gsp_rm_ctrl_wr(struct nvkm_gsp_object *object, void *payload)
{
	return nvkm_gsp_rm_ctrl_push(object, &payload, 0);
}

static inline void *
nvkm_gsp_rm_alloc_get(struct nvkm_gsp_object *parent, u32 handle, u32 class,
    u32 length, struct nvkm_gsp_object *object)
{
	void *payload;

	*object = (struct nvkm_gsp_object) {
		.handle = handle,
		.client = parent->client,
		.parent = parent,
	};
	payload = ember_gsp_object_api(object)->alloc->get(object, class, length);
	if (IS_ERR_OR_NULL(payload))
		object->client = NULL;
	return payload;
}

static inline void *
nvkm_gsp_rm_alloc_push(struct nvkm_gsp_object *object, void *payload)
{
	void *reply = ember_gsp_object_api(object)->alloc->push(object, payload);

	if (IS_ERR(reply))
		object->client = NULL;
	return reply;
}

static inline int
nvkm_gsp_rm_alloc_wr(struct nvkm_gsp_object *object, void *payload)
{
	return PTR_ERR_OR_ZERO(nvkm_gsp_rm_alloc_push(object, payload));
}

static inline void
nvkm_gsp_rm_alloc_done(struct nvkm_gsp_object *object, void *reply)
{
	ember_gsp_object_api(object)->alloc->done(object, reply);
}

static inline int
nvkm_gsp_rm_alloc(struct nvkm_gsp_object *parent, u32 handle, u32 class,
    u32 length, struct nvkm_gsp_object *object)
{
	void *payload = nvkm_gsp_rm_alloc_get(parent, handle, class, length, object);

	if (payload == NULL)
		return -EIO;
	if (IS_ERR(payload))
		return PTR_ERR(payload);
	return nvkm_gsp_rm_alloc_wr(object, payload);
}

static inline int
nvkm_gsp_rm_free(struct nvkm_gsp_object *object)
{
	int error;

	if (object->client == NULL)
		return 0;
	error = ember_gsp_object_api(object)->alloc->free(object);
	object->client = NULL;
	return error;
}

static inline int
nvkm_gsp_device_ctor(struct nvkm_gsp_client *client, struct nvkm_gsp_device *device)
{
	return client->gsp->rm->api->device->ctor(client, device);
}

static inline void
nvkm_gsp_device_dtor(struct nvkm_gsp_device *device)
{
	if (device->object.client != NULL)
		ember_gsp_object_api(&device->object)->device->dtor(device);
}

static inline int
nvkm_gsp_client_device_ctor(struct nvkm_gsp *gsp, struct nvkm_gsp_client *client,
    struct nvkm_gsp_device *device)
{
	int error = nvkm_gsp_client_ctor(gsp, client);

	if (error)
		return error;
	error = nvkm_gsp_device_ctor(client, device);
	if (error)
		nvkm_gsp_client_dtor(client);
	return error;
}

static inline int
nvkm_gsp_device_event_ctor(struct nvkm_gsp_device *device, u32 handle, u32 id,
    nvkm_gsp_event_func notify, struct nvkm_gsp_event *event)
{
	return ember_gsp_object_api(&device->object)->device->event.ctor(
	    device, handle, id, notify, event);
}

static inline void
nvkm_gsp_event_dtor(struct nvkm_gsp_event *event)
{
	struct nvkm_gsp_device *device = event->device;

	if (device != NULL)
		ember_gsp_object_api(&device->object)->device->event.dtor(event);
}

#endif
