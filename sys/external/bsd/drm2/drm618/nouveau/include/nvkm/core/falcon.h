/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#ifndef EMBER_NVKM_FALCON_HOST_INTERFACE_H
#define EMBER_NVKM_FALCON_HOST_INTERFACE_H

#include <core/firmware.h>
#include <engine/falcon.h>

enum nvkm_falcon_mem { IMEM, DMEM, EMEM };

static inline const char *
nvkm_falcon_mem(enum nvkm_falcon_mem memory)
{
	static const char *const names[] = {
		[IMEM] = "imem", [DMEM] = "dmem", [EMEM] = "emem",
	};

	if (WARN_ON((unsigned int)memory >= ARRAY_SIZE(names)))
		return "unknown Falcon memory";
	return names[memory];
}

struct nvkm_falcon_func_pio {
	void (*rd_init)(struct nvkm_falcon *, u8, u32);
	void (*rd)(struct nvkm_falcon *, u8, const u8 *, int);
	void (*wr_init)(struct nvkm_falcon *, u8, bool, u32);
	void (*wr)(struct nvkm_falcon *, u8, const u8 *, int, u16);
	int min;
	int max;
};

struct nvkm_falcon_func_dma {
	void (*xfer)(struct nvkm_falcon *, u32, u32, u32);
	bool (*done)(struct nvkm_falcon *);
	int (*init)(struct nvkm_falcon *, u64, int, enum nvkm_falcon_mem,
	    bool, u32 *);
};

struct nvkm_falcon_fw;
struct nvkm_vma;

struct nvkm_falcon_fw_func {
	int (*signature)(struct nvkm_falcon_fw *, u32 *);
	int (*setup)(struct nvkm_falcon_fw *);
	int (*reset)(struct nvkm_falcon_fw *);
	int (*load)(struct nvkm_falcon_fw *);
	int (*load_bld)(struct nvkm_falcon_fw *);
	int (*boot)(struct nvkm_falcon_fw *, u32 *, u32 *, u32, u32);
};

/* Host state for loading Falcon firmware. Firmware records own their layout. */
struct nvkm_falcon_fw {
	struct nvkm_firmware fw;
	const struct nvkm_falcon_fw_func *func;
	struct nvkm_falcon *falcon;
	struct nvkm_memory *inst;
	struct nvkm_vmm *vmm;
	struct nvkm_vma *vma;

	u8 *sigs;
	int sig_nr;
	u32 sig_size;
	u32 sig_base_img;
	u32 sig_base_prd;
	u32 sig_base_dbg;
	u32 engine_id;
	u32 ucode_id;
	u32 fuse_ver;

	u8 *boot;
	u32 boot_size;
	u32 boot_addr;

	u32 imem_size;
	u32 imem_base;
	u32 imem_base_img;
	u32 dmem_size;
	u32 dmem_base;
	u32 dmem_base_img;
	u32 dmem_sign;
	u32 nmem_size;
	u32 nmem_base;
	u32 nmem_base_img;
};

#define EMBER_FALCON_LOG(controller, level, logger, text, ...) do { \
	const struct nvkm_falcon *const _falcon = (controller); \
	nvkm_printk___(_falcon->owner, _falcon->user, (level), logger, \
	    "%s: " text "\n", _falcon->name, ##__VA_ARGS__); \
} while (0)
#define FLCN_DBG(f, text, ...) \
	EMBER_FALCON_LOG(f, NV_DBG_DEBUG, info, text, ##__VA_ARGS__)
#define FLCN_ERR(f, text, ...) \
	EMBER_FALCON_LOG(f, NV_DBG_ERROR, err, text, ##__VA_ARGS__)
#define FLCN_ERRON(f, condition, text, ...) ({ \
	const bool _failed = (condition); \
	if (_failed) \
		FLCN_ERR(f, text, ##__VA_ARGS__); \
	else \
		FLCN_DBG(f, text, ##__VA_ARGS__); \
	_failed; \
})
#define FLCNFW_DBG(fw_state, text, ...) do { \
	const struct nvkm_falcon_fw *const _state = (fw_state); \
	FLCN_DBG(_state->falcon, "%s: " text, _state->fw.name, ##__VA_ARGS__); \
} while (0)
#define FLCNFW_ERR(fw_state, text, ...) do { \
	const struct nvkm_falcon_fw *const _state = (fw_state); \
	FLCN_ERR(_state->falcon, "%s: " text, _state->fw.name, ##__VA_ARGS__); \
} while (0)

/* Function signatures are taken from the permissively licensed definitions. */
int nvkm_falcon_ctor(const struct nvkm_falcon_func *func, struct nvkm_subdev *subdev, const char *name, u32 addr, struct nvkm_falcon *falcon);
void nvkm_falcon_dtor(struct nvkm_falcon *falcon);
int nvkm_falcon_reset(struct nvkm_falcon *falcon);
int nvkm_falcon_pio_wr(struct nvkm_falcon *falcon, const u8 *img, u32 img_base, u8 port, enum nvkm_falcon_mem mem_type, u32 mem_base, int len, u16 tag, bool sec);
int nvkm_falcon_pio_rd(struct nvkm_falcon *falcon, u8 port, enum nvkm_falcon_mem mem_type, u32 mem_base, const u8 *img, u32 img_base, int len);
int nvkm_falcon_dma_wr(struct nvkm_falcon *falcon, const u8 *img, u64 dma_addr, u32 dma_base, enum nvkm_falcon_mem mem_type, u32 mem_base, int len, bool sec);
bool nvkm_falcon_riscv_active(struct nvkm_falcon *falcon);
void nvkm_falcon_intr_retrigger(struct nvkm_falcon *falcon);
int gm200_flcn_reset_wait_mem_scrubbing(struct nvkm_falcon *falcon);
int gm200_flcn_disable(struct nvkm_falcon *falcon);
int gm200_flcn_enable(struct nvkm_falcon *falcon);
void gm200_flcn_bind_inst(struct nvkm_falcon *falcon, int target, u64 addr);
int gm200_flcn_bind_stat(struct nvkm_falcon *falcon, bool intr);
void gm200_flcn_tracepc(struct nvkm_falcon *falcon);
int gm200_flcn_fw_signature(struct nvkm_falcon_fw *fw, u32 *sig_base_src);
int gm200_flcn_fw_reset(struct nvkm_falcon_fw *fw);
int gm200_flcn_fw_load(struct nvkm_falcon_fw *fw);
int gm200_flcn_fw_boot(struct nvkm_falcon_fw *fw, u32 *pmbox0, u32 *pmbox1, u32 mbox0_ok, u32 irqsclr);
int gp102_flcn_reset_eng(struct nvkm_falcon *falcon);
bool tu102_flcn_riscv_active(struct nvkm_falcon *falcon);
void ga100_flcn_intr_retrigger(struct nvkm_falcon *falcon);
int ga100_flcn_fw_signature(struct nvkm_falcon_fw *fw, u32 *src_base_src);
int ga102_flcn_select(struct nvkm_falcon *falcon);
int ga102_flcn_reset_prep(struct nvkm_falcon *falcon);
int ga102_flcn_reset_wait_mem_scrubbing(struct nvkm_falcon *falcon);
bool ga102_flcn_riscv_active(struct nvkm_falcon *falcon);
int ga102_flcn_fw_load(struct nvkm_falcon_fw *fw);
int ga102_flcn_fw_boot(struct nvkm_falcon_fw *fw, u32 *mbox0, u32 *mbox1, u32 mbox0_ok, u32 irqsclr);
void nvkm_falcon_v1_load_imem(struct nvkm_falcon *falcon, void *data, u32 start, u32 size, u16 tag, u8 port, bool secure);
void nvkm_falcon_v1_load_dmem(struct nvkm_falcon *falcon, void *data, u32 start, u32 size, u8 port);
void nvkm_falcon_v1_start(struct nvkm_falcon *falcon);
int nvkm_falcon_fw_ctor(const struct nvkm_falcon_fw_func *func, const char *name, struct nvkm_device *device, bool dma, const void *src, u32 len, struct nvkm_falcon *falcon, struct nvkm_falcon_fw *fw);
int nvkm_falcon_fw_ctor_hs(const struct nvkm_falcon_fw_func *func, const char *name, struct nvkm_subdev *subdev, const char *bl, const char *img, int ver, struct nvkm_falcon *falcon, struct nvkm_falcon_fw *fw);
int nvkm_falcon_fw_ctor_hs_v2(const struct nvkm_falcon_fw_func *func, const char *name, struct nvkm_subdev *subdev, const char *img, int ver, struct nvkm_falcon *falcon, struct nvkm_falcon_fw *fw);
int nvkm_falcon_fw_sign(struct nvkm_falcon_fw *fw, u32 sig_base_img, u32 sig_size, const u8 *sigs, int sig_nr_prd, u32 sig_base_prd, int sig_nr_dbg, u32 sig_base_dbg);
int nvkm_falcon_fw_patch(struct nvkm_falcon_fw *fw);
void nvkm_falcon_fw_dtor(struct nvkm_falcon_fw *fw);
int nvkm_falcon_fw_oneinit(struct nvkm_falcon_fw *fw, struct nvkm_falcon *falcon, struct nvkm_vmm *vmm, struct nvkm_memory *inst);
int nvkm_falcon_fw_boot(struct nvkm_falcon_fw *fw, struct nvkm_subdev *user, bool release, u32 *pmbox0, u32 *pmbox1, u32 mbox0_ok, u32 irqsclr);
extern const struct nvkm_falcon_func_pio gm200_flcn_imem_pio;
extern const struct nvkm_falcon_func_pio gm200_flcn_dmem_pio;
extern const struct nvkm_falcon_func_pio gp102_flcn_emem_pio;
extern const struct nvkm_falcon_func_dma ga102_flcn_dma;
extern const struct nvkm_falcon_fw_func gm200_flcn_fw;
extern const struct nvkm_falcon_fw_func ga102_flcn_fw;

#endif
