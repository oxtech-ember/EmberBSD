# A733 native PowerVR execution

The native driver has an experimental queued compute submission path.
It connects firmware memory, per-file VMs, execution contexts, free lists, and syncobjs.
Production-source contracts pass with native DMA and firmware boundary models.
Three physical Vulkan compute lifecycles pass on Zero 3W.
Offscreen graphics and four hardware KWin/Zink frames also pass within the
[graphics acceptance boundary](a733-pvr-graphics.md#physical-acceptance-boundary).
The diagnostic compute packet and ICD enumeration remain separate checks.
Native HDMI/KMS and a complete accelerated Plasma session remain unaccepted.

## Activation and ownership

Use the measured BXM profile `36.56.104.183` and firmware `1.1.6976702`.
First complete [firmware startup](a733-gpu-fwprobe.md) through stage 17,
or complete the [diagnostic compute check](a733-gpu-fwcompute.md) through stage 21.
Then register the [native render device](a733-pvr-render.md).
Activate execution explicitly:

```sh
sysctl -w hw.sun60igpuid0.exec_attach=1
```

Activation adopts the running firmware and its prepared MIPS address space.
It does not reset or restart the GPU. Diagnostic mutations then return `EBUSY`.
The service allocates coherent native DMA objects in a separate firmware arena.
It preserves the diagnostic heap and checks each allocation's ownership.
Mapping changes require an acknowledged firmware MMUCACHE command before reuse.
An uncertain command or firmware failure stops execution until reboot.
There is no accepted GPU reset or hot-removal path.

The device gate serializes firmware work. The platform gate protects its registers.
Dependency waits release both gates and retain their contexts and syncobjs.
A firmware object allocation holds both gates and waits (`WAITOK`) for single pages.
It can still wait there when no free memory remains; fragmentation no longer causes a wait.
A file can remove a handle without invalidating a retained operation.
Unknown completion retains affected firmware objects, VMs, tables, and GEM references.
The driver does not free memory that the GPU could still access.

## Supported operations

`CREATE_CONTEXT` accepts the fixed-profile render, compute, and transfer contexts.
Mesa needs these contexts even when an application only uses compute.
Static state is copied before decoding. Unsupported layouts fail explicitly.
`DESTROY_CONTEXT` removes the handle and waits for firmware cleanup when required.
A busy cleanup has a bounded retry. Uncertain cleanup retains the owner until reboot.

`CREATE_FREE_LIST` allocates native 4 KiB PM pages and fills the protected backing BO.
One firmware free list can own a BO at a time, including aliases through other VMs.
The owning mapping cannot be removed while the free list is live.
The firmware's maximum page count remains the allocation limit; allocation may fail.
Two-phase free-list growth and device-wide event dispatch have source checks.
Activation registers native GROW callbacks before exposing execution to clients.
Physical GROW handling remains unverified. Reconstruction requests are not implemented.
Such requests stop the firmware service instead of reporting false completion.

`SUBMIT_JOBS` accepts fixed BXM compute, transfer, and paired geometry/fragment streams.
A paired partial render can be followed by one final ordinary fragment.
It requires the current 48-byte job and 16-byte sync-operation layouts.
Unsupported stream extensions and job types return `EOPNOTSUPP`.
HWRT datasets, transfer, and paired execution have source contracts and a bounded physical offscreen check.
See the [graphics ownership and dependency contract](a733-pvr-graphics.md).
All job streams and synchronization records are copied before firmware execution.
The driver acquires context references and prepares timeline storage before submission.
A final fragment uses the pair's context, HWRT dataset, VM, and target index.
It keeps its own external waits, VM synchronization, command, completion, and signals.
The paired partial render alone does not complete the final fragment's signal.
Standalone fragments and longer fragment chains remain unsupported.

Each job waits at most ten seconds for dependencies.
The driver then publishes pending page-table changes and synchronizes mapped buffers.
A compute job publishes a compute command followed by a real firmware UFO update.
A transfer job uses the existing transfer-context sender and its completion checks.
KICK accepts a zero return word or `CMD_EXECUTED`; unknown return bits fail.
Neither word proves job completion. CLEANUP keeps its synchronous return-word check.
Success requires queue consumption, the expected UFO value, and fresh firmware health.
Admission captures all dependencies before publishing any output fences and enqueuing the batch.
On successful admission, `jobs.count` reports the submitted count; it does not report GPU completion.
Admission failure leaves `jobs.count` zero and publishes no output fences.
The worker signals each output after completion, outside the execution gates.
A failed operation signals its remaining batch outputs with a negative error.
Dependency errors, including nested timeline payload errors, use the
[common fence-chain status contract](../../../../external/bsd/drm2/linux/docs/dma-fence-chain.md).
They prevent VM preparation and GPU execution for the dependent job.
An interrupted admission wait returns `EINTR` before publication.

Admission, syncobj capture/publication, limits, waits and cancellation belong to
the [DRM batch scheduler](../../../../external/bsd/drm2/drm/docs/drm-submit.md).
It dispatches through the existing `drmkms_sched` entity and thread, and drains
admission waiters and retained jobs before destruction. PVR supplies hardware
execution units and retains context/VM ownership through retirement or quarantine.

## VM and DMA changes

A firmware memory context holds the native page-catalogue address.
Published VMs retain removed page tables until TLB invalidation completes.
GPU completion precedes POST synchronization and exposure of buffer results.
The last VM reference first quiesces its firmware use, then releases its tables and BOs.
A failed invalidation retains those objects for reboot recovery.
See the [VM ownership contract](a733-pvr-vm.md).

## Source checks

Run the production-source contracts with a supported host sanitizer:

```sh
for name in a733-gpu-mips a733-gpu-fwprobe a733-gpu-fwservice \
    a733-gpu-fwbridge pvr-stream pvr-context pvr-freelist pvr-exec \
    pvr-submit pvr-vm pvr-file pvr-bo pvr-render; do
    CFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer' \
        sh "ember/tools/$name-contract.sh"
done
```

The checks cover actual encoders, queue wrapping, completion order, DMA ownership,
allocation failures, interrupted waits, handle removal, and bounded cleanup.
KICK checks cover both return words, missing UFO or CCCB completion, fresh health failure,
and invalid return bits. A zero CLEANUP return word remains an error.
They do not establish physical DMA behavior or sustained hardware stability.
GCC16 and Clang target analysis and Cppcheck supplement these executable checks.
Recorded fixture path-budget limits and inherited header diagnostics remain separate.
Valgrind does not support the macOS ARM64 test host; ASan/UBSan is a different check.

Ports owns the [Mesa consumer and package](https://github.com/oxtech-ember/EmberBSD-Ports/blob/main/profiles/common-graphics/cross/powervr.md).
A board receipt must include the kernel and module hashes, firmware, DTB,
consumer and Mesa hashes, result bytes, queue completion, and fresh fault counters.
Keep Mesa's `PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1` experimental gate.
A successful compute check does not establish Vulkan conformance or rendering.

## Physical compute boundary


Current hardware evidence and its applicability belong to the [DevBoards profile](https://github.com/oxtech-ember/EmberBSD-DevBoards/blob/main/boards/a733-zero3w/interfaces.md).
The finite compute lifecycle checks output words, fence completion and host readback separately. It does not establish conformance, arbitrary workload recovery or sustained operation.

## Rendering and display boundary

The [graphics guide](a733-pvr-graphics.md) records the native HWRT, paired
submission, transfer and Zink/KWin results. The KWin check uses a virtual
output on the physical A733 GPU. It does not establish HDMI scanout.
The [native DE coordinator](a733-de352-native.md),
[HDMI output provider](a733-hdmi-native.md), and
[DRM/KMS frontend](a733-drm-native.md) have separate admission and ownership
contracts. Native HDMI/KMS, a complete Plasma Desktop session, firmware GROW
events, reset recovery and long-duration stability remain unaccepted.
