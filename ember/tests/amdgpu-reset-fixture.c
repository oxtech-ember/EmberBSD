/* SPDX-License-Identifier: BSD-2-Clause */
/* Production AMDGPU code is inserted by amdgpu-reset-contract.py. */
@LICENSES@
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;

enum { CHIP_RAVEN = 1 };
enum { AMDGPU_RING_TYPE_GFX = 1, AMDGPU_RING_TYPE_COMPUTE };

#define atomic_load_relaxed(pointer) __atomic_load_n((pointer), __ATOMIC_RELAXED)
#define atomic_store_relaxed(pointer, value) \
	__atomic_store_n((pointer), (value), __ATOMIC_RELAXED)

struct amdgpu_device {
	bool in_gpu_reset;
	unsigned gpu_reset_counter;
	bool sriov_vf;
	unsigned asic_type;
	struct {
		volatile uint32_t *wb;
	} wb;
};

struct dma_fence {
	bool signaled;
	uint64_t context, seqno;
};

struct amdgpu_ring;
struct amdgpu_ring_funcs {
	unsigned type;
	void (*soft_recovery)(struct amdgpu_ring *, unsigned);
};
struct amdgpu_fence_driver {
	volatile uint32_t *cpu_addr;
	uint32_t last_seq, sync_seq;
};
struct amdgpu_ring {
	const char *name;
	bool use_doorbell;
	struct amdgpu_fence_driver fence_drv;
	struct amdgpu_device *adev;
	const struct amdgpu_ring_funcs *funcs;
};

typedef int64_t ktime_t;
static ktime_t now;
static struct dma_fence completion;
static unsigned attempts, finish_after, logged;
static char diagnostic[256];

static void
record_diagnostic(const char *format, ...) __attribute__((format(printf, 1, 2)));

static void
record_diagnostic(const char *format, ...)
{
	va_list ap;
	int length;

	va_start(ap, format);
	length = vsnprintf(diagnostic, sizeof(diagnostic), format, ap);
	va_end(ap);
	assert(length >= 0 && (size_t)length < sizeof(diagnostic));
	logged++;
}

#define ktime_get() now
#define ktime_add_us(t, us) ((t) + (us))
#define ktime_sub(a, b) ((a) - (b))
#define ktime_to_ns(t) ((t) * 1000)
#define amdgpu_sriov_vf(adev) ((adev)->sriov_vf)
#define dma_fence_is_signaled(f) ((f)->signaled)
#define atomic_inc(p) ((void)++*(p))
#define atomic_read(p) (*(p))
#define READ_ONCE(value) (value)
#define le32_to_cpu(value) (value)
#define amdgpu_ring_get_rptr(ring) ((ring)->adev->wb.wb[0])
#define amdgpu_ring_get_wptr(ring) ((ring)->adev->wb.wb[1])
#define DRM_ERROR(...) record_diagnostic(__VA_ARGS__)

@RECOVERY@

static void
recover(struct amdgpu_ring *ring, unsigned vmid)
{
	assert(ring->adev->gpu_reset_counter != 0);
	assert(vmid == 7);
	now += 1000;
	if (ring->adev->wb.wb) {
		ring->adev->wb.wb[0] += 2;
		ring->adev->wb.wb[1] += 4;
	}
	if (ring->fence_drv.cpu_addr)
		++*ring->fence_drv.cpu_addr;
	ring->fence_drv.last_seq += 2;
	ring->fence_drv.sync_seq += 3;
	if (++attempts == finish_after)
		completion.signaled = true;
}

static void
check_recovery(struct amdgpu_device *adev)
{
	struct amdgpu_ring_funcs funcs = {
		.type = AMDGPU_RING_TYPE_GFX,
		.soft_recovery = recover,
	};
	uint32_t wb[] = { 0x10, 0x20, 30 };
	struct amdgpu_ring ring = {
		.name = "gfx",
		.use_doorbell = true,
		.fence_drv = {
			.cpu_addr = &wb[2],
			.last_seq = 40,
			.sync_seq = 50,
		},
		.adev = adev,
		.funcs = &funcs,
	};

	adev->asic_type = CHIP_RAVEN;
	adev->wb.wb = wb;
	completion.context = UINT64_C(4294967296);
	completion.seqno = UINT64_C(4294967297);

	/* A late completion needs no hardware recovery. */
	completion.signaled = true;
	assert(amdgpu_ring_soft_recovery(&ring, 7, &completion));
	assert(attempts == 0 && adev->gpu_reset_counter == 0);
	assert(logged == 1);
	assert(strstr(diagnostic, "vmid=7 attempted=0 signaled=1"));
	assert(strstr(diagnostic, "rptr32=10->10 wptr32=20->20 wb=30->30 "
	    "last=40->40 emitted=50->50"));

	completion.signaled = false;
	finish_after = 3;
	assert(amdgpu_ring_soft_recovery(&ring, 7, &completion));
	assert(attempts == 3 && adev->gpu_reset_counter == 1);
	assert(logged == 2);
	assert(strstr(diagnostic, "fence=4294967296:4294967297 vmid=7"));
	assert(strstr(diagnostic, "attempted=1 signaled=1"));
	assert(strstr(diagnostic, "rptr32=10->16 wptr32=20->2c wb=30->33 "
	    "last=40->46 emitted=50->59"));

	/* An expired recovery must report failure and count only once. */
	completion.signaled = false;
	assert(!amdgpu_ring_soft_recovery(&ring, 7, &completion));
	assert(attempts == 13 && adev->gpu_reset_counter == 2);
	assert(logged == 3);
	assert(strstr(diagnostic, "attempted=1 signaled=0"));
	assert(strstr(diagnostic, "rptr32=16->2a wptr32=2c->54 wb=33->43 "
	    "last=46->66 emitted=59->89"));

	/* Unsupported writeback paths may still perform recovery. */
	completion.signaled = true;
	adev->asic_type = 0;
	assert(amdgpu_ring_soft_recovery(&ring, 7, &completion));
	adev->asic_type = CHIP_RAVEN;
	funcs.type = AMDGPU_RING_TYPE_COMPUTE;
	assert(amdgpu_ring_soft_recovery(&ring, 7, &completion));
	funcs.type = AMDGPU_RING_TYPE_GFX;
	ring.use_doorbell = false;
	assert(amdgpu_ring_soft_recovery(&ring, 7, &completion));
	ring.use_doorbell = true;
	adev->wb.wb = NULL;
	assert(amdgpu_ring_soft_recovery(&ring, 7, &completion));
	adev->wb.wb = wb;
	ring.fence_drv.cpu_addr = NULL;
	assert(amdgpu_ring_soft_recovery(&ring, 7, &completion));
	ring.fence_drv.cpu_addr = &wb[2];

	adev->sriov_vf = true;
	assert(!amdgpu_ring_soft_recovery(&ring, 7, &completion));
	adev->sriov_vf = false;
	funcs.soft_recovery = NULL;
	assert(!amdgpu_ring_soft_recovery(&ring, 7, &completion));
	funcs.soft_recovery = recover;
	assert(!amdgpu_ring_soft_recovery(&ring, 7, NULL));
	assert(logged == 3 && attempts == 13 && adev->gpu_reset_counter == 2);
}

@UAPI_FLAG@
@HELPERS@

static uint64_t
query_reset_flags(struct amdgpu_device *adev)
{
	struct {
		struct {
			uint64_t flags;
		} state;
	} result = { 0 }, *out = &result;

	@QUERY_BRANCH@
	return out->state.flags;
}

int
main(void)
{
	struct amdgpu_device adev = { .in_gpu_reset = false };
	uint64_t flag = AMDGPU_CTX_QUERY2_FLAGS_RESET_IN_PROGRESS;

	amdgpu_set_in_reset(&adev, true);
	assert(query_reset_flags(&adev) == flag);
	amdgpu_set_in_reset(&adev, false);
	assert(query_reset_flags(&adev) == 0);
	check_recovery(&adev);
	puts("AMDGPU reset flag and ring recovery contract: PASS");
	return 0;
}
