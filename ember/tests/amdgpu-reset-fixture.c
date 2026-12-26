/* SPDX-License-Identifier: BSD-2-Clause */
/* Production AMDGPU code is inserted by amdgpu-reset-contract.py. */
@LICENSES@
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define atomic_load_relaxed(pointer) __atomic_load_n((pointer), __ATOMIC_RELAXED)
#define atomic_store_relaxed(pointer, value) \
	__atomic_store_n((pointer), (value), __ATOMIC_RELAXED)

struct amdgpu_device {
	bool in_gpu_reset;
	unsigned gpu_reset_counter;
};

struct dma_fence {
	bool signaled;
};

struct amdgpu_ring;
struct amdgpu_ring_funcs {
	void (*soft_recovery)(struct amdgpu_ring *, unsigned);
};
struct amdgpu_ring {
	struct amdgpu_device *adev;
	const struct amdgpu_ring_funcs *funcs;
};

typedef int64_t ktime_t;
static ktime_t now;
static struct dma_fence completion;
static unsigned attempts, finish_after;

#define ktime_get() now
#define ktime_add_us(t, us) ((t) + (us))
#define ktime_sub(a, b) ((a) - (b))
#define ktime_to_ns(t) ((t) * 1000)
#define amdgpu_sriov_vf(adev) false
#define dma_fence_is_signaled(f) ((f)->signaled)
#define atomic_inc(p) ((void)++*(p))

@RECOVERY@

static void
recover(struct amdgpu_ring *ring, unsigned vmid)
{
	assert(ring->adev->gpu_reset_counter != 0);
	assert(vmid == 7);
	now += 1000;
	if (++attempts == finish_after)
		completion.signaled = true;
}

static void
check_recovery(struct amdgpu_device *adev)
{
	const struct amdgpu_ring_funcs funcs = { .soft_recovery = recover };
	struct amdgpu_ring ring = { .adev = adev, .funcs = &funcs };

	/* A late completion needs no hardware recovery. */
	completion.signaled = true;
	assert(amdgpu_ring_soft_recovery(&ring, 7, &completion));
	assert(attempts == 0 && adev->gpu_reset_counter == 0);

	completion.signaled = false;
	finish_after = 3;
	assert(amdgpu_ring_soft_recovery(&ring, 7, &completion));
	assert(attempts == 3 && adev->gpu_reset_counter == 1);

	/* An expired recovery must report failure and count only once. */
	completion.signaled = false;
	assert(!amdgpu_ring_soft_recovery(&ring, 7, &completion));
	assert(attempts == 13 && adev->gpu_reset_counter == 2);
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
