# CIX P1 H.265 codec foundations

Status: diagnostic ACPI attachment and checked source foundations.
The hardware driver is incomplete.
Origin: EmberBSD contributors, AI-assisted.

EmberBSD identifies the CIX P1 codec and validates its ACPI descriptions.
The optional resource query does not activate the codec or establish its power state.
There is no video device or M2M interface.
The manual allocation and preparation profiles read an image into CPU memory.
An explicit boot trial publishes the prepared root and starts the engine.
Firmware readiness and frame encoding remain unqualified.
The target is Orange Pi 6 Plus with CIX CD8180 and stock ACPI firmware.
The OS owns firmware, DMA, interrupts, power/reset and the application API.
Ports owns FFmpeg and GStreamer consumers.

## Implemented scope

The independent BSD source in `sys/dev/ic` implements bounded foundations:

| Source | Contract | Remaining caller responsibility |
|---|---|---|
| `cixvpu_fw.[ch]` | Validate the protocol 3 firmware header, text extent, BSS bitmap and shared-region layout. Reject invalid input without publishing partial output. | Select an authorized blob, allocate pages and load/boot firmware. Structural validity is not authentication. |
| `cixvpu_ring.[ch]` | Pack and unpack bounded message rings, including the selected `-sum` firmware's asymmetric checksum framing. | Own coherent snapshots, locking, DMA synchronization, barriers and index publication. |
| `cixvpu_command.[ch]` | Serialize JOB and selected option payloads. Decode bounded control replies without losing option failures or missing indices. | Own session policy, ring framing, command submission, response matching and DMA synchronization. |
| `cixvpu_buffer.[ch]` | Serialize closed NV12 and empty BITSTREAM descriptors. Check returned identity, geometry and byte bounds against known slots. | Prove page ownership, perform DMA synchronization, submit queues and interpret completion separately. |
| `cixvpu_mmu.[ch]` | Encode 40-bit bus addresses and checked two-level page entries. Reject invalid permissions, occupied entries and stale removals. | Allocate/map DMA memory, stop the device and manage caches/TLBs. Removal is not safe during active DMA. |
| `cixvpu_fw_plan.[ch]` | Plan protocol-3 backing owners and firmware VA mappings without allocation. Check the text offset, BSS bounds, aliases, table coverage and page quota. | Allocate validated DMA backing, copy data, synchronize and publish only after stopped-device checks. |
| `cixvpu_dma.[ch]` | Allocate one native `bus_dma` owner per backing page. Seal moved ownership, synchronize unique maps and reject release after recorded exposure. | Keep addresses hidden. Qualify the hardware handoff, runtime synchronization and eventual teardown separately. |
| `cixvpu_prepare.[ch]` | Recheck the image pin and plan, verify CPU tables and move ownership. Offer initial synchronization, fixed boot messages and a guarded root capability. | End all mutable borrows before preparation. Serialize access and retain every exposed owner until a qualified teardown exists. |

The attachment selects the header parser, layout planner and CPU-only allocator.
The kernel also links CPU preparation, MMU and ring helpers. The explicit manual
preparation profile calls ordinary CPU preparation. A separate manual boot
profile calls the typed constructor, root publication and receive helpers.
`sys/videoio.h` adds the standard `V4L2_PIX_FMT_HEVC` fourcc without changing
structure layout or ioctl numbers. The existing `video(4)` driver remains
capture-only; the presence of M2M declarations does not implement two queues.

## Diagnostic ACPI attachment

`cixvpu_acpi` matches `CIXH3010`. `EMBER64` selects this diagnostic attachment.
It parses `_CRS` through the standard ACPI resource parser and evaluates `_CCA`.
Before that parse, an ACPICA resource walk rejects unsupported descriptor types.
Only `Memory32Fixed`, `ExtendedInterrupt` and `EndTag` are accepted.
This prevents the common parser from silently dropping extra unsupported resources.
The independent BSD validator in `sys/dev/ic/cixvpu_resources.[ch]` requires:

- Exactly two fixed memory resources and one interrupt, without I/O, variable
  memory ranges or DMA-channel resources.
- Each memory span has at least 64 KiB and four-byte aligned addresses and length.
- Each inclusive end fits in 64 bits. Bus spans and translated CPU spans do not overlap.
- CPU addresses do not wrap below their bus addresses during unsigned translation.
- The interrupt is a standard GIC SPI, GSI 32 through 1019, with level triggering.
- `_CCA` exists and is an integer with value zero or one. No coherence default is assumed.

The validator does not use a fixed physical-address allowlist.
It accepts relocated and adjacent disjoint spans, including a span ending at `UINT64_MAX`.
The attachment prints validated addresses, interrupt and coherence information.
Malformed or missing descriptions produce an error. Parsed lists are always released.
The standard parser supplies triggering but does not preserve interrupt polarity
or sharing in `struct acpi_irq`; this stage does not claim to validate those fields.
It does not accept extended GIC SPIs or variable placement requirements.

Firmware tables from one Orange Pi 6 Plus, CIX CD8180, A4 PHECDA-Rev A,
`BiosV1.5-W20260706-e321056a`, describe two 64 KiB `Memory32Fixed` windows,
GSI 358 and `_CCA = 0`. This is firmware evidence, not codec execution.
The driver reads the running firmware's descriptions rather than copying those addresses.

EMBER64 uses `flags 0x0`: the driver prints the descriptions only.
This mode is not an autoconfiguration error.
`flags 0x1` defers a checked resource query until the ACPI providers have
attached. It validates the CLKT/RSTL/_PR0/_PR3 references, claims the
providers, reads GCLK and releases untouched claims. On the observed UEFI
V1.4 and V1.5 firmware, the GCLK rate of clock 67 returns SCMI `NOT_FOUND`
([clock provider](cix-platform.md#clock-provider)). Neither mode operates
reset, activates VPU power, maps VPU MMIO, allocates DMA, loads firmware,
establishes an interrupt handler or registers a video device.
An explicit `flags 0x2` enables the bounded [identity probe](cix-platform.md);
it still does not start DMA or firmware.
The separate native profile uses SCMI128 and VPU3. One physical diagnostic boot
accepts clock67 enable/disable and reads ID `0x56648002`, four cores and four slots.
Checked reset/clock/power cleanup releases the controls. This does not qualify
per-core memory repair, device-visible DMA, firmware execution or video queues.
A separate [manual native hardware profile](cix-platform.md#manual-native-hardware-profile)
adds seven fixed raw state reads under the same controls. Its physical trial
reports a valid snapshot and checked cleanup on the observed board.
Parsing descriptions alone does not establish power, clock or reset ownership.
The manual allocation profile below uses the parser, planner and allocator.
The preparation profile also uses the page-entry encoders. Neither uses the ring.

The selected `-sum` protocol adds a cumulative checksum word between the TX
header and payload. That word is outside the header's payload size.
RX messages have no inline checksum. Their validation uses the entire committed
snapshot, prior consumed total and three published cumulative totals.
The helpers preserve payload bytes and checksum state on malformed input or
insufficient space. A short receive buffer can report the required payload length.
They do not emulate firmware or publish device-visible indices.

## Typed control command codec

The pure `cixvpu_command` codec writes protocol payloads, without native submission.
JOB accepts representable core and frame counts, including zero frames for unlimited
work, and the defined boundary-manager flag. The one-frame fixture uses cores 1,
frames 1 and flags 0. Hardware core limits remain caller policy.
The scalar option allowlist contains NALU format index 1, P-frame count index 16,
B-frame count index 17 and fixed-QP index 56. Counts use the full uint32 range;
fixed QP accepts the closed HEVC range 0 through 51. Wire validity does not
establish that the selected firmware accepts an option.

A typed helper emits HEVC Main profile 1 and one of the 13 explicit main-tier
level tokens. These are protocol values, not HEVC level_idc. No runtime level,
frame geometry, frame rate, QP or output capacity is selected by the codec.
Separate INPUT helpers emit FRAME_RATE type 9 with nonzero raw Q16 data, or
RATE_CONTROL type 10 with mode, target and maximum bitrate all zero. These
8-byte and 16-byte payloads use INPUT queue code 3003. They are not MESSAGE
SET_OPTION requests and do not create an option-confirmation transaction.
Global fixed QP remains an 8-byte MESSAGE option 56, separate from RC_OFF.

The response decoder distinguishes confirmation, option failure, fatal error,
state change and job dequeue. The reference describes both empty and indexed
confirmations. The decoder accepts exactly zero or four bytes and reports
`index_valid`; an absent index does not imply a matching pending option.
State replies accept STOPPED 0 or RUNNING 2. Failure text remains 128 bounded raw
bytes, without an assumed NUL terminator. Malformed recognized replies and
unknown codes fail without changing output.

The actual-source contract uses independent literal bytes and the existing ring
codec. It checks endian layout, bounds, aliases, unaligned wire bytes, short
buffers, failure semantics, ring wrap and checksum wrap. CI runs the portable
sources with GCC16 analysis, Cppcheck, CSA, sanitizers and Linux Memcheck.
The manual first-frame policy uses this codec through the opaque bridge.
The codec adds no MMIO, DMA owner or interrupt handling. Physical one-frame
encoding and independent decode remain pending.

```sh
CC=gcc-16 CFLAGS=-fanalyzer CIXVPU_COMMAND_ANALYZE=1 \
    sh ember/tools/cixvpu-command-contract.sh
```

## Closed buffer descriptor codec

The pure `cixvpu_buffer` codec emits fixed 72-byte FRAME and 40-byte BITSTREAM
payloads. The first FRAME profile is progressive, positive even NV12 geometry,
with separate Y/UV strides and capacity spans. It checks each full plane span,
wide stride products and disjoint capacities. Unused fields remain zero.
This is a closed local profile, not a statement that firmware rejects other formats.
BITSTREAM serialization creates an empty output descriptor for a known slot.

Return decoders require the expected handle, tag, firmware VA and capacity.
For BITSTREAM, the caller supplies the correlated outstanding INPUT
`user_data_tag` as the expected tag. It need not equal the empty output
submission tag. The output slot still determines the handle, VA and capacity.
FRAME also checks every geometry and unused byte, except its raw flags.
The result preserves raw flags and separate rejected/corrupt indicators.
BITSTREAM bounds offset and filled length by the remaining capacity, without
wrapping their sum. Flags, frame type, transform and remaining kilobytes are
numeric observations. Parsing success does not mean consumption, a complete
access unit, successful encoding or permission to release an exposed owner.

The aperture checks do not prove mapped backing or authorize an address.
The [stopped slot layout foundation](#stopped-slot-layout-foundation) excludes
existing RPC logical reservations. An explicit CPU constructor checks owner
binding; native queue authorization remains separate. No physical geometry or buffer capacity is
selected here. The module does not access pixel/encoded data, modify page tables,
synchronize DMA, submit native queues or issue GO.

Tests use independent literal payloads and actual TX checksum/RX plain ring
helpers. They cover identity, reserved bytes, aliases, full capacity spans,
wide-product overflow and returned-length overflow. Target GCC16 static assertions
check the pinned reference v2/v3 layouts. The VPU workflow configures GCC16 analysis,
Cppcheck, CSA, sanitizers and Linux Memcheck for the portable module and contract.
These source and layout checks do not qualify a hardware encoder.

```sh
CC=gcc-16 CFLAGS=-fanalyzer CIXVPU_BUFFER_ANALYZE=1 \
    sh ember/tools/cixvpu-buffer-contract.sh
```

## Stopped slot layout foundation

`cixvpu_fw_plan_build_frame_slots` adds an inactive one-core protocol3.5 layout.
The caller supplies even NV12 geometry, both strides and BITSTREAM capacity.
The planner computes required plane bytes and rounds each storage span to pages.
Y starts at firmware VA `0x70000000`; UV follows its rounded storage.
BITSTREAM starts at `0x24400000`. Each plane and BITSTREAM remains bounded to
4 MiB; the contiguous Y+UV range uses one or two 4 MiB FRAME leaves as needed.
Leaf selection follows each page VA, including UV crossing a leaf boundary.
These addresses are local layout policy, not bus addresses or hardware defaults.

The full first RPC reservation `[0x20000000,0x24000000)` stays excluded,
including invalid holes. The second 16 KiB RPC object also stays separate.
The selected bootstrap's 390 owners and 385 mappings become `391+L+P` owners
and `385+P` mappings, where `P` counts all slot pages and `L` is the required
one or two FRAME leaves. ROOT and leaves occupy `6+L` tables; BITSTREAM retains
its separate leaf. The unchanged 2048-owner quota includes every table and data
owner. Other images use their validated base count.

The stopped source mechanism can represent 2048×1500 NV12 with strides 2048:
Y occupies 750 pages and UV 375, starting at `0x702ee000`. UV shares the first
FRAME leaf, then uses 101 pages of the second at `0x70400000`. With an explicit
64 KiB test output, this image uses 1534 owners, 1526 mappings and eight tables.
That output size is a contract fixture, not qualified encoder capacity. The
existing native 128×128 and CPU-only profiles retain their layouts and counts;
this mechanism does not select a larger native experiment.

Slot accessors return checked VA spans and unique backing indices. They do
not allocate, copy pixels, build live PTEs, synchronize DMA or grant ownership.
Ordinary plans keep their existing indices and mappings with slots disabled.
The allocator accepts the explicit slot roles. Ordinary CPU constructors still
reject all slot metadata before page borrows, writes or ownership movement.
Only the explicit slot constructor described below accepts this layout. A manual
CPU-only probe selects it. Command submission, output refill and one-frame encoding
remain outside that probe. The bridge below supplies the transport for the
separate manual first-frame source policy. Physical frame acceptance is pending.

Actual-source tests compose MMU tables with discontiguous synthetic bus pages.
They check literal slot spans, zero tails, full reserve exclusion, exact quotas,
invalid metadata and ordinary constructors' refusal before side effects.

```sh
CC=gcc-16 CFLAGS=-fanalyzer CIXVPU_PLAN_ANALYZE=1 \
    sh ember/tools/cixvpu-fw-plan-contract.sh
```

## Stopped CPU slot preparation

`cixvpu_prepare_frame_slots_cpu` takes a validated slot plan, the trusted full
firmware pin and two immutable CPU plane spans. Each span must have the exact
required length, including row padding. Both source planes are copied before
seal. Storage tails and the complete BITSTREAM backing stay zero.

The constructor checks known input/handle/owner spans and all loaded page
metadata before writing. It builds and verifies seven or eight stopped page tables,
seeds the existing PING, then seals and moves the owner. Errors preserve both
handles but can leave dirty CPU pages; free that stopped allocation instead of
retrying it. Success exposes no mutable page view.

Initial sync publishes each unique data page before leaves and root. Input
planes use PREWRITE. Output uses PREWRITE|PREREAD, so bounce memory receives its
initial zeros. Pre-exposure cancellation matches those masks. Every free remains
forbidden after recorded exposure. No runtime output-byte getter or native
submission is added.

Actual-source contracts check distinct source patterns, page tails, PTEs,
poisoned bounce memory, aliases, failures before effects, last-fallible seal and
retained exposure. No firmware-active profile, pixel format conversion, hardware
frame completion or output capacity is qualified.

## Closed active queue bridge

The opaque prepared owner has typed MESSAGE, INPUT and OUTPUT queue
operations. `cixvpu_prepared_queue_open` requires this exposed slot owner's
acknowledged SWITCHED_IN/core0 and PONG. It binds immutable frame/output handles
and one input tag. Geometry and storage come from the checked constructor.
The bridge inherits the seeded TX checksum and consumed RX cursor. It never
resets a queue. Legacy boot receive returns EBUSY after handover; closed RPC
stepping retains its existing three tuples and sixteen DEBUG replies.

Typed commands use the existing payload codecs. Setup ordering, confirmation
matching, deadlines and total budgets remain caller responsibilities. A successful
publication requires one caller notification before another queue or RPC step.
These APIs perform no MMIO and select no profile, runtime policy or allocation.

One notification gives one matching buffer-return credit. Input submits once.
Output return validates the fixed handle, correlated input tag, VA, capacity
and subtraction bounds. All maps and caller spans are checked before output
POSTREAD. Pagewise copy to caller-owned storage completes before BUFFER ACK.
Short capacity preserves the buffer, credit and caller outputs. Refill rearms
every output page with PREREAD before descriptor publication. EOF blocks refill.
The destination is not retained and survives hold or reuse of device storage.
No mutable view, DMA address getter or extraction service is exposed.

Malformed identities, shapes, checksums, cursors and retained maps fail closed.
A parsed fatal/option-failed event is returned once, then work stays held.
Hold is irreversible. STOP, FLUSH and IRQ masking do not permit exposed-owner
free. Unknown RPC tuples gain no allocation, PTE change or retry path.

Actual-source contracts use independent literal descriptors, poisoned bounce
pages, consumer/producer interleavings, cross-page partial-tail copy, queue
wrap/full conditions and fault injection. Only the separate manual first-frame
policy selects active operations. The CPU-only probe and strict bootstrap
profiles keep their existing behavior.
The physical CIX P1 trial below exercised the active queues and returned
one independently decoded diagnostic frame. Reuse of an exposed owner and
sustained encoding still require board qualification.

## Manual first-frame experiment

A trial configuration with SCMI flags 0x80 and VPU flags 0xa on `EMBER64`
selects the opt-in single-frame test. On 2026-11-20 the board exported
389 bytes of HEVC for the fixed NV12 fixture. An independent decoder
returned the expected pixels. Preserve working default and recovery entries.
Do not reuse a boot-long held owner.

The selected synthetic fixture is 128×128 progressive NV12 with both strides 128.
Y uses `16+28*((x/16+2*(y/16))%8)`; UV pairs use 90,160. The 24576-byte fixture
SHA256 is `30e6c0ed6b3eba1891dd011bfdc98641689a21c5ed40b731c6e589229fc66e40`.
The checked plan has 414 owners,407 mappings and 7 tables, with a 65536-byte OUTPUT
slot. Firmware and pixel staging are freed after typed preparation and before
initial DMA sync. CPU-only mode 9 retains its separate 2×4 padded fixture.

A fresh boot policy waits for both acknowledged SWITCHED_IN/PONG and all three
committed bootstrap RPC replies. It does not reset those budgets. It then sends
JOB_ONE; NALU start codes, HEVC Main/token13, P0, B0 and QP26; GO; PING;
FRAME_RATE 30<<16; RC_OFF; one FORCE_IDR+EOS input; and one empty output slot.
Only one option waits for CONFIRM. An indexed CONFIRM must match it.
The firmware sends IDLE again after each IDLE_ACK while it has no work.
On the Orange Pi 6 Plus this exchange used all 32 publications before the
first option (2026-11-17, `frame action 1 option 0`, primary 7).
A command therefore goes before a pending IDLE_ACK. Each command permits one
IDLE_ACK at most. The IDLE that answers an IDLE_ACK gets no answer.
The host model uses 18 publications for this sequence: 13 commands and one
IDLE_ACK in each CONFIRM wait. Debug RPC replies use the same 32 publications;
16 of them with this sequence exceed the limit.
On 2026-11-20 the physical frame probe reached FRAME_RUN and recorded action
11 after the option sequence. The action counter identifies an attempted
operation. Successful output submission requires a separate completion result.
Every committed publication gets one notification before another operation.

The open frame queue can respond to four ordered region-zero ALLOC requests
with 4 KiB alignment. Initial/maximum sizes in bytes are 19176/1733208,
128/65536 and two instances of 384/24576. Before exposure the planner maps
five pages at 0x24004000 and one each at 0x241ac000, 0x241bc000 and 0x241c2000. Each base follows
the preceding object's full page-rounded virtual reservation. The remaining
PTEs in these reservations stay invalid. The bootstrap-only profile retains
its original page layout. Unknown requests or unsupported growth stop the
diagnostic and preserve the captured request.


The active phase allows 5001 visits, 5 seconds, 128 messages, 32 publications,
65536 received protocol bytes, 4 output returns and 262144 accumulated host bytes.
Each visit allows 16 protocol actions and 4096 bytes. RPC work runs first.
At publication credit zero, a fresh read-only gate permits bounded final RX
drain under FREE/RETURN. A new PARAM is held without response or notification.
The gate observes one advisory header copy and the private MESSAGE consumer;
it does not ACK, store, notify or create a transaction-stability guarantee.

Output copy completes before ACK. CODECCONFIG bytes are retained. Up to three
refills rearm output with PREREAD before publication. Completion requires an
accepted input return and correlated EOF/BSEOF with a nonempty result.
A JOB_DEQUEUED, STATE or PONG event alone is not frame completion.
Unknown RPC tuples, malformed metadata, timeout and clock/IRQ faults fail closed.
All exposure-success outcomes hold owners, claims and handlers permanently.
No automatic STOP, reset, free, new allocation or PTE growth occurs.

One successful constructor consumes the sole frame-export claim for that boot.
Constructor failure removes its owned sysctl nodes before freeing host storage.
After terminal freeze, `hw.cixvpu0.frame_status` exports 96 bytes: 24 LE32 words.
They are version 1, length 96, primary, cleanup, last stage, action, option,
transport-complete, byte count, output-return count, input/output flags, visits,
messages, received bytes, host publications/notifications, RPC commits/notifications,
IRQ seen/unexpected masks, and RPC state/call/size. Every byte is initialized.
This status is not a native struct or an address getter.

`hw.cixvpu0.hevc_frame` exports only the immutable host copy. Before freeze,
reads return EAGAIN. An empty result returns ENODATA. A failed nonempty prefix
remains readable; inspect status before using it. Owned child discovery preserves
native scalar metadata and clears pointer fields. Discovery supports current
ABI flags with node version zero. Nonzero node versions and emulation overlays
return ENOTSUP. It copies the request once; concurrent user changes cannot
redirect a second read into native versioned-query handling. Generic root/hw metadata retains its native sysctl ABI.
The callback permits a short copy; the user wrapper returns ENOMEM with required
size after a successful short copy. EFAULT does not guarantee required size.

For a reviewed physical trial, extract with `sysctl -b hw.cixvpu0.hevc_frame`.
Check exit status, complete length and SHA256 separately from encoder status.
Transfer the exact bytes to the development host. Require a real HEVC decoder
to produce exactly one 128×128 frame, then measure per-plane error and spatial
variation against the retained fixture. Lossy QP26 does not imply byte equality.
The bounded synthetic host contracts do not prove that real firmware accepts
this setup, tag policy, output capacity or post-GO closed RPC reserve.

Full 2048×1500 NV12 needs 4608000 bytes. The stopped planner/preparer can map
its two FRAME leaves, but this 128×128 experiment does not qualify team geometry,
two streams, 9 fps,
sustained operation, runtime DMA teardown or the public M2M interface.

## Manual CPU-only slot probe

A trial configuration
uses plain EMBER64, which has the UART2 console gate, and VPU `flags 0x9`.
It selects no SCMI service. Keep the working default and recovery entries.
This manual diagnostic passed a full GCC16 kernel build and one physical warm
boot on CIX P1 CD8180 with PHECDA UEFI 1.5 and EC 1.15.
The tested source is `d956044f7fe434e535b5ab6044f1c9627d73f3af`.
The running revision was checked through UART and authenticated SSH; FFS was clean.

The existing mountroot callback reads, closes and hashes the same local
user-provided firmware file. The synthetic CPU fixture uses width 2, height 4,
strides 4097/2051 and output capacity 4097 bytes. These are test values, not an
encoder geometry or capacity recommendation. Its plan has 401 owners,
394 mappings and 7 stopped page tables.

The callback audits every allocated page is zero. It keeps both source planes
and firmware staging alive through the typed constructor. It then frees staging,
performs one initial sync, and checks prepared cleanup with matching cancellation.
A failed cleanup retains its owner and reports the error. No automatic retry
occurs. Modes 0 through 8 keep their existing behavior.

No root address is published or printed. The probe makes no VPU MMIO access,
IRQ registration, clock/power request, firmware command or GO submission.
It does not qualify device coherency, firmware-visible pixel bytes or encoding.
Actual-source orchestration tests check no hardware calls, exact source lifetime,
all 401 zero-page views, once-only callbacks, sync ordering and retained failures.
The separate IC tests check copied bytes, PTE words and poisoned bounce buffers.

The native run checked all 401 zero pages, 394 mappings and 7 page tables.
Preparation, initial sync, primary/close results and both cleanup results were zero.
Neither DMA nor prepared owners remained. The kernel gzip SHA256 is
`18e3e872d0d631f413f313512941054c99b0a8dec906a3e98ad7376782819f11`.
This accepts native CPU preparation and pre-exposure cancellation only.
It does not qualify device-visible pixels, an encoded frame or a cold/default boot.

## Manual CPU-only allocation probe



A trial configuration
includes ordinary EMBER64 and selects VPU `flags 0x4`, without an SCMI service.
Select it manually and retain the working default and recovery kernels.
After root mounts, one `config_mountroot` callback calls
`firmware_open("cixvpu", "hevcenc.fwb", ...)`.
Supply a user-provided local file, normally at
`/libdata/firmware/cixvpu/hevcenc.fwb`, under its applicable terms.
The profile provides no downloader, package or firmware blob.
The applicable individual firmware licence remains unestablished.

The callback requires exactly 420736 bytes and the SHA256 recorded below.
It reads and closes the file, hashes all bytes, and calls the actual parser
and layout planner. The one-core fixture has 256 unique backing owners for
this image; it is not a claim about runtime geometry on the four-core device.
Staging is freed before native `bus_dma` allocation. The callback checks each
CPU page for zeros, reports role counts, then performs checked cleanup.
A cleanup failure retains the owner.
It prints no DMA addresses. It does not call VPU controls, access VPU MMIO,
copy firmware into DMA pages, build PTEs, synchronize or expose addresses.
Allocation has a bounded page quota; WAITOK is not a wall-clock deadline.

Source `61c007019a992103eced1adead758c881b14822a` passes 2194 actual-attachment
checks with GCC16 path analysis, Cppcheck, CSA and host ASan/UBSan.
Firmware, hash and DMA services are modeled; the parser and planner are real.
The separate actual-source allocator passes 3276792 checks, including 665
acquisition failures. The accepted physical manual kernel below links with GCC16.2.
The physical CPU preparation fixture below also exercises native allocation.
Device DMA data correctness, firmware readiness and video queues remain unqualified.

## Fixed bootstrap memory reserve

`cixvpu_fw_plan_build_boot_rpc` selects a separate one-core protocol-3.5 plan.
The ordinary builder keeps `boot_rpc` zero. The selected plan uses value one.
It maps 128 zeroed `RPC_DATA` pages at firmware VA `0x20000000` and reserves
`[0x20000000,0x24000000)` for the observed 64 MiB logical capacity.
The initial ALLOC remains 128 KiB. The measured RESIZE backing is 512 KiB.
Two extra leaves link root slots128 and144. The second object has four zeroed
SHARED_RW/WRITE pages at `[0x24000000,0x24004000)`, after the first logical reserve.
This host placement follows the reference's capacity cursor inside the v3
protected VA region. It is not a firmware-specified or physically accepted VA.
The observed image shape has 390 owners, 385 mappings and five tables in this
plan. The ordinary plan remains 256 owners/253 mappings.

Unused leaf and root entries stay invalid zero. This differs from the vendor
NOACCESS dummy-page encoding; identical fault behavior is not claimed.
Memory between 128 and 512 KiB is RW before exposure. The reference instead grows
backing and changes live PTEs. This closed profile does neither after exposure.
CPU preparation rebuilds the selected plan and compares its semantic fields
before writes. It checks all table entries, zeroed data and unique loaded bus
addresses. Initial data PREWRITE|PREREAD precedes leaf and root PREWRITE.
Never-exposed cleanup and irreversible exposed hold keep their existing rules.

The planner contract passes 682182 checks. Actual preparation passes 15724748
checks with GCC16 path analysis, configured Cppcheck/CSA and ASan/UBSan.
Causal runtime mutations cover the new boundaries.
Only the separate manual RPC profile selects this plan. Default and strict
manual profiles keep the ordinary plan. A physical run on 2026-11-20 confirmed
the bootstrap ALLOC, RESIZE and second ALLOC, followed by three frame ALLOC
replies. The firmware issued another 384-byte call with the same 24576-byte
maximum after the first such return. The new second-instance grant has
source-level coverage.
General allocation, resize/free, live PTE changes and safe DMA teardown
remain unqualified.

## CPU preparation and opaque ownership

`cixvpu_prepare_cpu` takes an existing CPU-only allocator owner, an immutable
image and plan, and a trusted SHA256 pin. It hashes the full image, rebuilds
the plan and compares semantic fields. It validates all loaded bus addresses,
CPU spans and handle storage before writes. It then zeroes pages, copies only
planned text bytes, builds leaf entries and root links with the real MMU helper,
and verifies every table slot, including unmapped holes.

Success moves the allocation into an opaque prepared owner. The caller's
allocator handle becomes NULL. No mutable getter exists. This ordinary constructor
does not enable the separate boot root capability described below.
Failure preserves caller handles, but CPU bytes may be partially changed.
The caller must free that allocation. It must not retry or publish those bytes.
`cixvpu_prepared_free` retains the complete owner if cleanup fails.
The allocator seals ownership before the move. Public page access and free
reject old aliases which still name that live sealed allocation.
Raw saved CPU views and pointers to freed objects remain invalid by contract.
The caller must serialize access and end all mutable borrows before preparation.

Source `75c59de2e3d76ae51fc1c3de564719749dab0c99` passes 13057225 checks
with GCC16 path analysis, host Cppcheck/CSA and ASan/UBSan. The tests execute
actual preparation, allocator, parser, planner and MMU source. Native services,
including SHA, are modeled; this is not cryptographic or physical acceptance.
Five compiled causal mutations are detected. The native GCC16 object and CSA
have no findings. Native Cppcheck retains 403 header-baseline diagnostics and
two exported-API unused-function hints in the isolated source unit.
No synchronization, MMIO, address publication or firmware execution occurs.

## Initial DMA synchronization and lifetime guard

`cixvpu_prepared_sync_initial` offers one initial synchronization of a prepared
owner. It validates all maps, loaded segments, roles, plan records and allocation
capacity before the first native sync. Every unique data map is synchronized
once, followed by all leaves and the root last. Offsets are map-relative zero;
each operation covers the complete 4096-byte page.

Text, host-written pages and tables use PREWRITE. Device-written data pages
also use PREREAD. PREWRITE initializes possible bounce backing, including zeros.
No DMA address is returned. The CPU-only preparation callback does not call this
API. The separate manual firmware trial invokes it through the boot context.

Cleanup of a synchronized, never-exposed owner validates all receipts before
matching POST operations and release. A private irreversible exposure marker
closes every release path. There is no reset, timeout or caller-boolean bypass.
The typed root publication API uses this marker. Physical handoff is unverified.
The guard does not implement a global stale-pointer registry or internal locking.

Source `ea410dcd9b33ecf57fee7d86594454799ac776b3` passes 13349515 preparation
checks with GCC16 path analysis, host Cppcheck/CSA and ASan/UBSan. The tests
execute actual allocator, preparer, parser, planner and MMU source. Native
services are modeled, with separate poisoned bounce backing. Ten causal mutations
are detected, including an ASan reproduction of an allocation-capacity overrun.
Native GCC16 and CSA pass. Native Cppcheck reports no warning, performance or
portability findings in the changed DMA/preparer scope. These checks do not
qualify physical cache behavior, routing or DMA.

## Typed boot preparation and receive

`cixvpu_prepare_boot_cpu` shares the ordinary constructor and accepts one core
with protocol3.5/r0p0-sum0005. The caller supplies the trusted full-image pin.
It seeds fixed zero-payload PING1006 through the actual checksum-ring helper
before seal, ownership transfer and initial synchronization. It does not start
firmware or accept an arbitrary message, queue or mutable page request.

After initial synchronization, `cixvpu_prepared_publish_root` checks output
storage against known prepared, DMA, page and native-map storage. It marks
irreversible exposure before returning the encoded root word. Failed validation
or marking leaves output unchanged. Every later free remains EBUSY, even if
no MMIO write occurs. This is a conservative capability boundary, not a claim
that hardware received the address. No general kernel-pointer authentication exists.

`cixvpu_prepared_boot_receive` copies one SWITCHED_IN2001/core0 or PONG2009 reply.
It checks the fixed RPC header and brackets a MESSAGE-page acquisition with
independent control acquisitions before and after. All three control tuples must
match, with at most four attempts. Native services acquire/return MVE ownership
through POSTREAD/PREREAD. There is no stale MVE PREWRITE.
The real ring parser checks framing and checksum before the HOST cursor commit.
Only that two-byte HOST field uses POSTWRITE/store/PREWRITE.

`cixvpu_prepared_boot_rpc_header` returns the cached 12-byte RPC observation.
It uses the existing context and output-storage guards without device I/O.
The boot report prints raw state, call ID, size and a separate getter error.
Reported size never authorizes an arbitrary read or copy length.
Validity means one copy completed, not an atomic firmware transaction.
Sticky retries retain the observation. A new read or retained-map fault
invalidates it until another copy; argument and alias errors preserve it.
Unsupported RPC still stops with ENOTSUP before any response or message ACK.

Exact PARAM1/call3/size8 also permits a fixed eight-byte diagnostic copy.
A matching header recheck sets `resize_valid`; the cached VPU address and
new size remain advisory uint32 values. The native report prints them without
new device I/O. Header drift invalidates the fields while preserving ENOTSUP.
This adds no resize response, memory allocation, PTE change or notification.

Empty or unstable snapshots return EAGAIN without output or cursor advancement.
Malformed data, unsupported RPC and retained-map faults stop further protocol I/O.
Argument and output-alias errors before I/O preserve state. Caller serialization
and normal C object lifetime rules remain required. No post-exposure reclamation,
reset, clock release, GO, framebuffer, dynamic RPC or IRQ operation is implemented.

The actual-source preparation suite passes 13499552 checks, and the standalone
allocator passes 2338334 checks with 629 acquisition failures. GCC16 path analysis,
host Cppcheck/CSA and ASan/UBSan cover the production bodies and modeled services.
Ten causal mutations are detected. Native GCC16/CSA pass; all-category Cppcheck
retains header, informational and isolated unused-API findings without suppression.
These results do not establish a hardware firmware boot or physical DMA.

## Inactive DEBUGPARAM response

`cixvpu_prepared_boot_debugparam` is a closed primitive for a fresh published
boot owner. The boot coordinator does not call it. Legacy receive and
the strict `flags 0x7` profile still reject nonzero RPC state with sticky ENOTSUP.
The primitive cannot resume a failed boot epoch.

The helper acquires two fixed 12-byte RPC headers, with at most four pairs.
FREE and RETURN return IDLE and PENDING without writes; stale call/size fields
are ignored. Stable PARAM with call ID 1 and size at most 1012 returns REPLIED.
Only its aligned little-endian state word changes to RETURN. No payload is read
or logged. Other calls and malformed headers stop further protocol I/O.
Unstable observations return nonsticky EAGAIN. Errors preserve caller output;
an existing sticky error prevents all native I/O.

The accepted response ends the prior PREWRITE phase for state with POSTWRITE.
It re-arms unchanged call/size words before the release-ordered state store,
then synchronizes only the four-byte state with PREWRITE|PREREAD.
The payload and page tail remain untouched. Cached diagnostics retain the
observed request. No IRQ notification, message ACK, allocation or release occurs.
A future caller must notify firmware after REPLIED before another step.
Matching observations rely on committed PARAM remaining immutable until RETURN;
they do not prove an atomic transaction or physical cache correctness.

Actual-source suites pass 13647963 preparation checks, 28357 composed boot checks
and 2338334 allocator checks, including 629 acquisition-failure positions.
GCC16 path analysis, configured Cppcheck, CSA and ASan/UBSan cover the change.
Seven compiled runtime mutations are detected. Native GCC16 and CSA have no
diagnostics. All-category Cppcheck retains its baseline and adds one isolated
unused-export hint in each changed native unit; it is not reported clean.
The poisoned bounce model checks that all 4092 bytes after state stay unchanged.
Complete RPC service and firmware readiness still require physical acceptance.

## Closed bootstrap RPC service

`cixvpu_prepared_boot_rpc_step` and `cixvpu_prepared_boot_receive_rpc` are
separate plan1-only APIs. They cannot resume an owner with a sticky error.
Fresh bounded observations accept two exact MEM_ALLOC tuples, one fixed RESIZE
and at most sixteen DEBUG calls. RESIZE requires the accepted first allocation,
base `0x20000000` and new_size 524288. Its backing is prepared before exposure.
The second allocation requires committed RESIZE, size=max_size 16384, region 0
and log2_alignment 12. It returns VA `0x24000000`; its backing and leaf already
exist before exposure. A consumed but uncommitted resize cannot authorize it.
Each allocation or resize slot is consumed before its first response store.
The fixed VA and payload size 4 become visible before the release RETURN store.
Partial DMA synchronization preserves unchanged request and neighboring bytes.
No runtime allocation, live PTE change, heap view, general resize or free occurs.
Wrong tuples fail closed; a duplicate allocation or resize returns EBUSY.

FREE and RETURN do not repeat a response. Receive permits their ordinary queue
progress; a newly observed PARAM defers without reading or advancing that queue.
The manual native coordinator services RPC before messages and issues exactly
one IRQHOST notification after each commit. Reports count commits, notifications
and first allocation, resize and second allocation replies separately.
The maximum is 19 committed replies.
Unexpected IRQs before or after notification
retain ownership and stop the epoch. Transient EAGAIN waits for the next visit
within the original one-second/1001-visit bound. Terminal errors are not retried.

Actual-source preparation passes 15724748 checks. The composed native contract
passes 39952 checks, including 13510 attachment checks, with GCC16 path analysis,
configured Cppcheck/CSA and ASan/UBSan. Causal runtime mutations detect missing
or repeated notification and faults around commit. Native analysis uses modeled
bus-DMA, ACPI and IRQ services. These are models, not physical firmware readiness.

## Dedicated native boot epoch source

`cixvpu_acpi_boot.[ch]` implements a separate opaque manual boot context.
The manual firmware profile calls it after root mounts. It accepts a fresh
SEALED owner from the typed boot constructor. Initial DMA synchronization occurs before
ownership transfer or resource acquisition. A failed synchronization preserves
the caller's handle and consumes the attempt without automatic cleanup.

The fixed profile validates both resource windows, identity, all four core
power references and the native clock67 provider. It reserves the exclusive
initially masked IRQ before activation or main reset. Handler state is ready
before unmask. Only the LSID0 cause is acknowledged; other causes become a
held fault. No parser, DMA synchronization or AML runs in the handler.

Core power API success and raw repair words are advisory. Cached ON can skip
AML, and firmware repair methods can return after a timeout. This source does
not prove fresh repair, electrical power, functional clock271 or exclusive
ownership against unknown firmware. Saved IRQ polarity/sharing is a manual
profile qualification; the common resource object retains number/trigger only.

The source issues the root capability before MMIO publication and immediately
records irreversible exposure. All later outcomes retain pages, maps, claims
and handler for the rest of the boot. Terminal outcomes mask the owned IRQ
once. Before exposure, checked rollback can release ownership; a rollback
failure retains the remaining resources. There is no qualified hot detach,
runtime teardown, suspend, retry or warm-reboot reclamation protocol.

TERMINATE polling is limited to 100 ms and 10001 reads. Reply polling is limited
to one second and 1001 visits, with message limits and finite counter fallbacks.
These limits cover device polls. Inherited native GIC and AML waits do not have
those wall-clock guarantees. Fixed SWITCHED_IN and PONG are separate results;
no GO, codec job, framebuffer or arbitrary RPC is sent.

Run `sh ember/tools/cixvpu-boot-contract.sh` from the repository root.
`CIXVPU_BOOT_ANALYZE=1` adds Cppcheck and host CSA. `CC`, `CFLAGS` and
`TEST_RUNNER` select compilation and execution. `CIXVPU_BOOT_EVIDENCE` preserves
a fresh output directory, and `CIXVPU_BOOT_SOURCE` selects a source-copy mutant.
The linked fixture executes the actual native control and boot bodies plus
actual DMA, preparation, MMU and ring helpers. Native platform services alone
are modeled. It passes 28357 reported checks, including 9094 attachment checks;
the imported DMA fixture also has fail-fast internal assertions.

GCC16 path analysis, host CSA and ASan/UBSan pass. Seven compiled runtime
mutations are detected. Native GCC16 passes; native CSA retains four inherited
bitops findings per unit. All-category Cppcheck retains explicit header,
isolated export and native-service signature findings. No category is disabled.
These are source results. The separate physical diagnostic boundary below
records the limited IRQ observation and an incomplete firmware handshake.

## Manual firmware handshake trial

A trial configuration selects VPU `flags 0x7` with SCMI `flags 0x80`. Build it with GCC16. Select its kernel manually and preserve the
working default and recovery kernels. Qualify the physical resource profile,
DMA address limits and CPU preparation before this trial.

When the observed firmware loses SPCR, the [UART2 console gate](../../../stand/efiboot/docs/cix-spcr.md#kernel-console-on-a-known-cix-dsdt)
of `EMBER64` keeps the console. It does not change the RPC policy or exposure lifetime.

A trial configuration
selects the separate fixed RPC policy with VPU `flags 0x8` and SCMI `flags 0x80`.
It preserves the UART2 console gate and all boot-long exposure rules.
Its source checks pass, including both exact ALLOCs, fixed RESIZE, notifications
and the modeled SWITCHED_IN/PONG exchange. The physical diagnostic below also
completes those three replies and receives SWITCHED_IN and PONG.
Runtime codec operations and safe post-exposure teardown remain unqualified.
The complete firmware handshake remains unqualified.

The once-only mountroot callback reuses the fixed local image pin, exact size,
one-core plan and zero-page audit. It calls `cixvpu_prepare_boot_cpu`, then frees
the staging image before creating and invoking the dedicated boot context.
Only that context performs initial DMA synchronization and hardware handoff.
An error before context invocation uses checked, never-exposed cleanup.
After invocation, the callback retains both a preserved caller handle and any
context-owned resources. It never infers that a failed attempt permits release.

Saved reports distinguish attempt, ownership transfer, exposure, held resources,
stage, primary and cleanup errors, identity, core power status, IRQ observations,
SWITCHED_IN and PONG. They do not print a root address. A message or interrupt
alone does not establish successful encoding.

This is a boot-long diagnostic profile. After exposure, keep the current boot
and resources intact while collecting results. Use a full power cycle before
reusing them. Warm reboot, hot detach and runtime reclamation are unqualified.
No GO, frame, video stream or general RPC is submitted. The physical trial below
reaches exposed ownership and an initial IRQ, then stops before a valid handshake.

## Initially masked native IRQ registration

The ARM PIC API `intr_establish_xname_masked` reserves an exclusive native
source with one initial mask reference. It blocks before source publication
and skips the initial direct or multiprocessor enable operation. A caller must
publish its returned cookie and ready context before `intr_unmask` releases
that reference. A pending line can dispatch immediately during that unmask.
An occupied source is rejected without changing the existing owner.

The controller configure callback must preserve the mask. The inspected GICv3
wired SPI path meets that requirement. Other controllers and all-CPU PPI
unmask affinity are not qualified. Existing establish APIs retain their event
order; mask counting and native teardown remain unchanged. Establish and
teardown still require caller serialization. This is not firmware ownership,
DMA drain or a generic replacement for pending-dispatch synchronization.

Run the actual-source ordering contracts from the repository root:

```sh
PIC_ESTABLISH_ANALYZE=1 sh ember/tools/pic-establish-contract.sh \
  sys/arch/arm/pic/pic.c /tmp/pic-establish-new
sh ember/tools/pic-teardown-contract.sh \
  sys/arch/arm/pic/pic.c /tmp/pic-teardown-new
```

Use fresh output paths. `CC`, `CFLAGS` and `TEST_RUNNER` select the establish
fixture compiler, flags and execution wrapper. UP418 and MP420 checks pass,
as do ASan/UBSan and the unchanged teardown contract. Five causal mutations
are detected. Native GCC16 passes; all-category Cppcheck and native CSA retain
explicit inherited diagnostics. The manual VPU boot context uses this API.
The physical diagnostic boundary below records an initial IRQ observation.
Complete interrupt behavior remains unqualified.

## Manual CPU preparation probe

A trial configuration
includes ordinary EMBER64 and selects VPU `flags 0x5`, without an SCMI service.
Build it with the common GCC16 toolchain. Select its kernel manually and retain
the working default and recovery kernels.
It uses the same local firmware path, exact size, SHA256 and one-core fixture
as the allocation probe. It preserves that profile's zero-page audit.

This mode keeps staging until `cixvpu_prepare_cpu` returns. Successful
preparation moves ownership before staging is freed. The callback then calls
`cixvpu_prepared_free`. Failed preparation keeps the allocator handle for cleanup.
Separate output fields report the primary, close, preparation and cleanup errors,
and both retained-owner states. A cleanup error retains the corresponding owner.
The callback runs once. It performs no VPU control, MMIO, DMA synchronization,
address publication or firmware execution.

Source `1d68984bbe4be838906d34af68e4bd92f46cb533` passes 4254 attachment checks
with GCC16 path analysis, Cppcheck, CSA and host ASan/UBSan. Six compiled causal
mutations are detected. The callback test models the preparation service and
checks its inputs and ownership transfer; it does not emulate page-table work.
The separate actual-source preparation contract checks that work.
On the observed board, GCC16 kernel
`07f2ddf493d1b701de8163e51d76bc7cd9c9ff9f` allocates and zero-checks all
256 pages, prepares the pinned image and tables, and releases both owners.
Primary, close, preparation and both cleanup results are zero.
With the firmware file naturally absent, the same kernel reports ENOENT,
zero pages, no preparation and no retained owner. These are CPU-side checks;
the profile performs no device-visible DMA or firmware execution.

## Source and firmware provenance

The OS baseline is `7fac11898f3451472b6288d84ea3fdc87ca4f808`.
The maintained reference is Sky1 Linux 6.18 LTS at
`57e018a398248d7e5e4d798610df79a557c0629f`, principally its CIX codec patch.
The retired DKMS repository is historical evidence only.
The helpers are original BSD implementations of functional wire formats.
No GPL implementation was imported or relabelled. Arm China/CIX reference
copyright and licence terms remain with their original sources.

The locally inspected firmware is Sky1-Linux/sky1-firmware at
`dd81690747ddb092bcc2a221daa0f8f679ee4bc4`, `firmware/hevcenc.fwb`:

```text
SHA256 2f745394cc8700233448d74cf4fb14d18eba547d2259de5e0bbf825a1efef56d
size 420736 bytes; protocol 3.5; version r0p0-sum0005
text 103 pages; BSS 34 pages; shared 6 pages; private 9 pages
```

The parser accepts this actual image's layout. It does not execute the image.
Upstream describes proprietary redistributable firmware, but the applicable
individual licence has not been established. No blob is included in this
repository or authorized for a new package by these source checks.

## Reproduce the source checks

From the repository root, use GCC 16.2.0 on a supported build host:

```sh
CC=gcc CFLAGS='-O2 -g -fanalyzer' sh ember/tools/cixvpu-fw-test.sh
CC=gcc CFLAGS='-O2 -g -fanalyzer' sh ember/tools/cixvpu-ring-contract.sh
CC=gcc CFLAGS='-O2 -g -fanalyzer' sh ember/tools/cixvpu-mmu-contract.sh
CC=gcc CFLAGS='-O2 -g -fanalyzer' sh ember/tools/cixvpu-resources-contract.sh
CC=gcc CFLAGS='-O2 -g -fanalyzer' sh ember/tools/cixvpu-fw-plan-contract.sh
CC=gcc CFLAGS='-O2 -g -fanalyzer' CIXVPU_DMA_ANALYZE=1 sh ember/tools/cixvpu-dma-contract.sh
CC=gcc CFLAGS='-O2 -g -fanalyzer' CIXVPU_PREPARE_ANALYZE=1 sh ember/tools/cixvpu-prepare-contract.sh
```

The firmware script prints its build directory and retains its CLI and fixtures.
Run `cixvpu-fw-check /absolute/path/to/hevcenc.fwb` to inspect an independently
obtained image. Missing files, truncated input and directories must fail.
No check downloads or redistributes firmware.

The resource contract removes its temporary directory on exit.
Set `CIXVPU_RESOURCES_OUTPUT` to an explicit path to retain the executable.
Set `CIXVPU_COMPILE_ONLY=1` when cross-compiling without an execution runner.
On macOS, pass `-isysroot` with an installed macOS SDK to the host GCC16 compiler.
For an AArch64 target executable, pass the EmberBSD sysroot through `CFLAGS`.

For cross-builds, compile each test with its actual `sys/dev/ic/cixvpu_*.c`
implementation. Select the common GCC16 cross compiler and an explicit EmberBSD
sysroot. For example, set `TARGET_CC` and `TARGET_SYSROOT`, then build:

```sh
"$TARGET_CC" --sysroot="$TARGET_SYSROOT" -std=c11 -O2 -g \
  -Wall -Wextra -Werror -Isys/dev/ic \
  sys/dev/ic/cixvpu_ring.c ember/tools/cixvpu-ring-contract.c \
  -o cixvpu-ring-contract
```

Execute target programs on EmberBSD; do not install build tools on the target.
The [source CI](../../../../.github/workflows/cix-vpu.yml) uses a pinned official GCC16
image. Its host contracts and memory analysis do not establish kernel attachment.

## Recorded verification and limits


The reproducible source checks above execute the production firmware, ring, page-entry, resource, layout and ownership code.
They cover malformed data, wraparound, transactional failure, descriptor rejection, duplicate bus pages and acquisition rollback.
Mutation controls must fail before the corrected implementation passes.

Kernel-mode builds use actual EmberBSD/AArch64 headers and GCC16 arguments. GCC path analysis, CSA and Cppcheck supplement host ASan/UBSan and Linux Memcheck.
Target Cppcheck retains inherited header findings and callback-const suggestions incompatible with the autoconfiguration signature.
Address-specific standard-header suppressions cover only `__zeroll`, `__zeroull` and `__sputc`; no project diagnostic category is disabled.
Host memory analysis does not establish live kernel DMA, cache behavior or firmware execution.

The planner's mapping list may alias backing. Free allocation owners, never mappings. Synthetic bus addresses remain fixture data.
The allocator validates loaded bus segments independently of CPU physical addresses and child-tag bounds.
A coherent CPU mapping hint does not change `_CCA` or prepare a bounce buffer for device use.
No runtime reclamation exists for exposed owners.

[Ports diagnostics](https://github.com/oxtech-ember/EmberBSD-Ports/tree/main/profiles/common-media/cix-vpu) own FFmpeg/GStreamer consumer checks and their retained findings.
A VM's missing-device rejection or software fallback cannot establish a usable codec.
See [DevBoards](https://github.com/oxtech-ember/EmberBSD-DevBoards/blob/main/boards/cix-p1-orangepi6plus/interfaces.md) for resource, identity, native control and closed-bootstrap hardware boundaries.

## Remaining driver work

The reference ACPI identifier is `CIXH3010`. Read the target's actual ACPI
resources; do not assume a Linux DTS register range or interrupt number.
Establish clock/reset and power ownership before touching the block.
The [native CIX clock/reset providers](cix-platform.md) now have checked source
contracts and passive registration. The optional `flags 0x1` query consumes and
releases untouched provider claims. The optional identity probe uses native power
ownership and checked cleanup. Neither path implements full SCMI support.
The VPU has its own MMU. Use bus_dma for any platform translation; do not
assume IOMMU bypass or infer a mandatory external SMMU from another device.

Replace the diagnostic attachment with an operational driver only after power,
clock and reset ownership is established. Implement firmware page loading,
MMIO, interrupt handling, bounded waits and DMA synchronization.
Add native M2M input/output queues, controls, buffers, poll and stream lifetime.
Reset and close during a frame must stop DMA before releasing resources.
Late completion must not reach a closed or reused session.
Then connect the real device to FFmpeg/GStreamer and qualify the complete packages.
Device DMA data correctness and codec execution require separate board acceptance.

## Physical diagnostic boundary


Current hardware evidence and its applicability belong to the [DevBoards profile](https://github.com/oxtech-ember/EmberBSD-DevBoards/blob/main/boards/cix-p1-orangepi6plus/interfaces.md).
The accepted closed bootstrap performs no GO or codec frame. Exposed prepared owners, power claims and IRQ registration remain held with IRQ masked.
A full power cycle is required before another epoch. Warm retry, DMA drain and post-exposure reclamation remain unqualified.
The closed allocation/resize policy above is not a general allocator, FREE service or video queue.

## Observe firmware stop after one frame

A local trial can select the existing one-frame profile with VPU flags
`0xb` and SCMI flags `0x80`. After both input and output have returned,
the output ends a frame and the message queue was read empty, this mode
publishes one STOP. It records a subsequent STATE/STOPPED (state zero).
A STOPPED message read before the command cannot satisfy the observation.
The original message, publication and time limits still apply. A timeout,
unexpected buffer return or firmware error ends the trial with its error.

Read the UART lines `firmware STOP published` and `STOPPED observed`.
After STOPPED the driver samples CORELSID and JOBQUEUE. These are two
successive scheduler register reads. No read proves that outstanding DMA
has drained. The terminal path retains all exposed resources and masks the
IRQ on success and failure. Use the same full power-cycle recovery as the
one-frame trial. The 96-byte frame status keeps its layout. Its last stage
is 16 while sending or waiting for STOP, and 17 after observing STOPPED.
Flags `0xa` still finish at the completed frame.

## Observe LSID0 termination after firmware stop

The local trial with VPU flags `0xc` and SCMI flags `0x80` continues after
the stage 17 firmware reply. It accepts only the original one-core LSID0
job and idle slots on this four-core board profile. It compares the retained
MMU_CTRL with its own root control word and checks the current non-protected
allocation before pause, while paused and immediately before termination.
UART exports only the match flag. It checks for foreign
work again after confirming the scheduling pause by readback, removes its own
job and checks the queue readback. It restores scheduling and reads it back. It then writes LSID0 TERMINATE once
and waits at most 100 ms and 10,001 reads for self-clear.

Stage 18 covers scheduler removal, termination and status checks. Stage 19
records four idle core slots, four invalid job slots and a zero raw IRQ
sample after termination. UART reports whether termination was requested
and cleared, followed by the sampled registers when available. An unexpected
IRQ, occupied slot or timeout leaves the trial in quarantine. The pages,
LSID allocation, interrupt handler, power and clocks remain owned after every
post-exposure outcome. Before freezing the report, the driver closes interrupt
admission, masks its interrupt and waits for all CPUs to pass the native PIC
dispatch barrier. A handler already in flight can still contribute the final
error. The board must cold-start before another trial.

An RPC or message error records its operation on UART. A rejected decoded
message records its numeric code and payload length. EVENT records its
subtype. These opt-in stop trials also print up to the first twelve bytes of
a rejected, size-checked response on UART, including unsolicited replies. The bounded frame loop
accepts two PROCESSED forms. A CIX P1 running the pinned HEVC firmware
sent only the four-byte discriminator after EOF on 2026-12-03. The full
76-byte form adds the protocol 3.5 performance counters. Both carry the
same advisory subtype and neither grants frame or stop completion.

A physical CIX P1 subsequently returned SWITCHED_OUT (2002, twelve bytes)
after both buffer returns. The driver accepts one such core-zero transition
and one matching SWITCHED_IN (2001, four bytes). A pending STOP can wake the
same non-protected LSID: after confirming idle cores, it pauses the scheduler,
rejects foreign or malformed jobs and adds at most one one-core job to an
empty queue. It reads back the job and restored scheduler. Raw switch reasons,
whether a wake was attempted and the next switch-in are recorded. The STOPPED
state reply must still arrive after STOP. PONG, IDLE, JOB_DEQUEUED, the sized
PROCESSED event and the three-word TRACE (embedded header, checksum and count) remain advisory. Stream-error events
fail the session. DUMP/DEBUG and FLUSH replies require requests this profile
did not publish. Decoder allocation, reference-release and optional tracing
features are outside this fixed encode trial.

The [Sky1 driver](https://github.com/Sky1-Linux/linux-sky1/blob/57e018a398248d7e5e4d798610df79a557c0629f/patches/0010-media-cix-Add-Sky1-video-codec-VPU-driver.patch)
groups product ID `0x5664` with the V52/V76 register family. The
[Arm LSID RFC](https://lore.kernel.org/all/20261119153758.1426673-17-charvi.mehta@arm.com/)
and [single-session scheduler RFC](https://lore.kernel.org/all/20261119153758.1426673-18-charvi.mehta@arm.com/)
describe queue removal followed by termination and reset on timeout for
the Mali-V76 decoder. Neither source establishes a CIX interconnect drain
predicate. The CPU dispatch barrier covers in-flight IRQ handlers. A platform
transaction-completion predicate is still needed for DMA reclamation.

## Gate scheduling for the terminated LSID

VPU flags `0xd` with SCMI flags `0x80` extend the termination trial. After
stage 19, stage 20 checks that LSID0 remains allocated in non-protected
mode with the retained MMU root, four idle cores, four invalid job slots and
no raw IRQ. If LSID0 SCHED is 1, the driver writes zero once. If SCHED is
already 0 it skips the write. A second full sample must still match the
same allocation, protection and root with SCHED=0, idle cores and slots and
no raw IRQ to reach stage 21. UART reports the last sample and whether the
driver wrote SCHED. The global scheduler keeps its
prior state. This gate preserves the LSID allocation, its address space and
all quarantined resources until a cold boot.

## Check both firmware port flushes

VPU flags `0xe` with SCMI flags `0x80` select a one-frame shutdown trial.
The CIX reference handles each JOB_DEQUEUED by queuing another firmware job.
On 2026-12-03 the single-frame trial observed SWITCHED_IN after waking LSID0
for STOP, but received no STOPPED reply before timeout. This profile supplies
one additional one-core, one-frame firmware job after EOF and SWITCHED_OUT,
before STOP. It supplies no further input or output buffer. UART reports the
number of job-dequeue notices, the command producer after STOP, and the last
observed firmware consumer and host producer. Cursors are diagnostic only.

After a fresh STOPPED reply, the driver sends INPUT_FLUSH, waits for a fresh
zero-length INPUT_FLUSHED reply, sends OUTPUT_FLUSH and waits for its distinct
OUTPUT_FLUSHED reply. Stages 22 and 23 cover the per-port waits. Each pending
command permits at most one scheduler wake. Only both matched replies permit
the termination and per-LSID scheduling-gate checks. Unsolicited, duplicate,
malformed and missing acknowledgements retain the mappings. No second frame
or session is submitted. The final raw interrupt sample follows the CPU
dispatch barrier and preserves unexpected pending bits without acknowledging them.

On 2026-12-03 a CIX P1 with kernel `951a5ed97e24` returned the 389-byte
128×128 HEVC frame, a fresh STOPPED and both port flush acknowledgements.
LSID0 TERMINATE self-cleared. The four cores and job slots were idle, with
zero raw IRQ. SCHED read zero after termination with ALLOC=1, NPROT=1
and the original MMU root. That kernel returned EBUSY in stage 20 before
a SCHED write. The run retained all device-visible storage and IRQ ownership.

The pinned Sky1 source, `mvx_session_streamoff`, waits for pending commands,
requests STOP, flushes each active port and waits for the corresponding
replies. `mvx_v4l2_release` releases both vb2 queues before dropping the
session reference. `release_fw_bin` invokes `mvx_fw_destruct` and unmaps
firmware storage before unregistering the session. Unregister removes the
scheduler session, terminates and unmaps its LSID, then drops the runtime-PM
reference. The top-level MMU is destroyed afterwards. The scheduler timeout
path logs the timeout and can continue. These separate resource lifetimes do
not provide a common bus-completion acknowledgement.

## Return the scheduler slot while retaining its address space

VPU flags `0xf` perform the complete `0xe` probe, mask the interrupt and
wait for dispatched CPU handlers. Stage 24 checks an empty firmware
command ring, zero raw IRQ, the original allocated non-protected MMU
root, SCHED=0, TERMINATE=0 and empty scheduler slots. It writes ALLOC=0
once to LSID0, as in the Sky1 driver and the Arm scheduler RFC. Stage 25
requires ALLOC=0, SCHED=0, TERMINATE=0, idle cores and jobs and zero raw
IRQ. An inconclusive readback ends the trial without retry. The experiment
pins the old RAM, translations, interrupt and power resources until cold
boot on every path. The hardware scheduler slot and DMA pages have
different lifetimes.

## Run two retained synthetic owners

VPU flags `0x10` with SCMI flags `0x80` prepare two independent 128×128
NV12 images and firmware/MMU owners before the first DMA sync. A uses
handles 1 and 2 and tag 3. Its complete `0xf` shutdown, empty command
cursor, deallocated scheduler slot and masked interrupt are prerequisites
for B. B uses handles 4 and 5 and tag 6. It checks for a different root
before allocating the hardware slot. It confirms the new allocation,
self-clearing startup termination and programmed MMU identity before
submitting its one-core job. The sixth board run completed A's stage 25 with both ports flushed and
LSID0 freed. B reached setup and returned EBUSY. The old status export did
not distinguish register conditions before and after startup TERMINATE.
The driver now samples the first owner's cold allocation and reset on the
same silicon. Before B's termination it admits zero, A's retained root or the
same cold MMU value with no address or access permission. It admits an initial
SCHED=1 only when the cold allocation had that value and all slots are idle.
If termination is already pending it waits for self-clear without a second write.
After self-clear the root may still match or have reset to the known empty
value. Both phases require ALLOC=1, NPROT=1, idle jobs/cores and zero IRQ.
UART records the actual two register snapshots and root equality without
printing any DMA address. Before writing CTRL and again before changing the
root, the driver requires the exact post-termination root, an
allocated non-protected slot, disabled LSID scheduling, cleared termination,
an enabled global scheduler, idle cores and queues, and zero raw IRQ. Before
pausing the scheduler it checks the same idle state with B's root and enabled
LSID scheduling. The original handler stays masked and B
polls its own raw IRQ and command rings within the same finite budgets.
The first host copy and its status remain immutable, and both DMA owners
are retained until cold boot after exposure. Any mismatch ends the trial.

On unit zero, read A at `hw.cixvpu0.frame_status` and
`hw.cixvpu0.hevc_frame`. Read B at `hw.cixvpu0_b.frame_status` and
`hw.cixvpu0_b.hevc_frame`. Both exports use the existing 96-byte status.
B's luma is 240 minus A's luma. Its NV12 U/V values are 166/96 rather
than A's 90/160. Decode both copies independently to compare the images.

The [CIX BSP LSID implementation](https://github.com/minisforum-cix-p1-repo/cix_opensource__vpu_driver/blob/66180b68ba259c230613bb7dd1634ce4b5ad3716/driver/dev/mvx_lsid.c#L206)
saves the disabled slot and then writes ALLOC_FREE. The BSP's normal
session teardown and the Arm RFC also destroy firmware buffers. The exact
CIX interconnect completion semantics of outstanding writes and page walks
remain unresolved. bus_dma(9) POSTREAD/POSTWRITE synchronize memory after
a DMA access. The two-owner trial keeps both address spaces valid across
slot reassignment.

On 2026-12-03 the next physical run encoded both synthetic inputs. After
B's ALLOC the hardware already reported TERMINATE=1. Waiting for self-clear
left A's retained root unchanged, with B's slot allocated and non-protected.
Both owners reached stage 25 with a 389-byte HEVC frame and independent
decoders produced their two expected, distinct images.

## Exercise normal DMA reclamation with a returned output buffer

VPU flags `0x11` and SCMI flags `0x80` run the same two synthetic owners.
After A has returned its input and final output, acknowledged STOP and both
port flushes, terminated its slot and read back ALLOC_FREE, the driver fills
A's returned 64 KiB CAPTURE payload with a deterministic pattern. Its remaining
DMA allocations, firmware/MMU data and frozen host bitstream stay intact.
B encodes its separate input with its own storage, root, handles and tag.

Reclamation requires the same confirmed shutdown from B, the original
masked and drained CPU interrupt, an empty scheduler and command ring,
zero raw IRQ and a byte-for-byte reread of A's output canary. Both complete
DMA maps must validate. All four scheduler slots must read free, including
dormant slots absent from CORELSID and JOBQUEUE. The two DMA owners bind
one private backend authority before publishing either root. A consumed key,
a key from another pair, an incomplete normal stop or partial controls teardown
cannot authorize a native unload. The diagnostic backend then asserts the block reset,
disestablishes the IRQ, stops the functional clock, releases its four core
power leases and checks the top-level power/control teardown. A second
POSTREAD then verifies all canary bytes again. The intervening PREREAD
allows observation of late writes without rewriting the pattern. It completes
role-specific bus_dma POST operations and unloads, unmaps and frees the two
sets of backing pages. Final UART reports canary status, control release and
the actual counts. The expected successful result is 679 pages per owner.
Each frozen bitstream remains in separate CPU-owned memory for export.
Any failed check retains the DMA allocations for diagnosis until cold boot.

The vendor V4L2 stop callback specifies when returned buffers cease to be
device-accessible. Its session teardown drops the firmware and scheduler
ownership and returns page tables to the allocator. The diagnostic additionally
observes both port replies and slot readbacks, performs the controlled payload
reuse under B and stops the powered block. Its canary covers A's returned
payload over this interval. No independent AXI transaction counter is sampled.
[Vendor V4L2 stop](https://github.com/minisforum-cix-p1-repo/cix_opensource__vpu_driver/blob/66180b68ba259c230613bb7dd1634ce4b5ad3716/driver/if/v4l2/mvx_v4l2_vidioc.c#L481)
and [session destructor](https://github.com/minisforum-cix-p1-repo/cix_opensource__vpu_driver/blob/66180b68ba259c230613bb7dd1634ce4b5ad3716/driver/if/mvx_session.c#L3481).

On 2026-12-03 the physical P1 at source `7b55861f2b05` completed the
two-owner profile. Both canary comparisons passed, the hardware controls
were released, and both owners returned 679 DMA pages. The board also
completed a normal reboot after the trial.

## Reopen after returning all DMA and power resources

VPU flags `0x12` and SCMI flags `0x80` start a third owner after the
complete release above. C reopens and validates the firmware file, allocates
its own CPU and DMA storage, and acquires a fresh masked interrupt, clock
and power leases. It samples all four hardware slots after power-on, confirms
the allocator, protection and scheduler states, and accepts only an empty
or previously observed attribute-only reset MMU word. It waits for any
already-pending startup termination and checks those states again before
programming its root. The UART reports both startup samples. The firmware
sees a new queue identity (input handle 7,
output handle 8, input tag 9). The 128×128 NV12 input has luma
`16 + 28 * ((x / 16 + y / 16) % 8)` using integer division; U and V are
110 and 140. Unit zero exports its frozen stream at `hw.cixvpu0_c.hevc_frame`
and its 96-byte status at `hw.cixvpu0_c.frame_status`. The original A and
B exports remain readable throughout.

C must return both buffers, complete the normal STOP and two flushes,
terminate and free its slot, and drain the CPU interrupt. Releasing C's
DMA also requires checking all four idle slots, verifying its own returned
output canary, retiring the new interrupt and power leases, and repeating
the complete canary comparison after power-off. The UART line beginning
`new session after release` records C's last hardware stage, individual
handshakes, output length, controls release, actual freed pages and final
error. A successful run reports stage 25 and 679 pages for C. A failure
after exposure retains that generation's mappings.

## Physical acceptance and recovery

Record board revision, firmware, source, selected kernel/modules and all hashes.
Encode two concurrent 2048x1500, 8-bit streams at 9 fps, at most 4 Mbit/s each,
for 30 minutes under parallel CPU load. Record frame counts, timestamps,
per-frame latency and independently decoded output.
Exercise absent firmware, block reset and close in the middle of a frame.
H.264 and decoding require separate acceptance records.

Use a separately selected test kernel and preserve the accepted boot choice.
Keep original boot artifacts and a working UART recovery path.
Do not overwrite firmware or persistent application data.
A repeatable boot, working memory and a result transport are prerequisites.

## References

- [Maintained Sky1 kernel patches](https://github.com/Sky1-Linux/linux-sky1/tree/57e018a398248d7e5e4d798610df79a557c0629f/patches).
- [CIX codec reference](https://github.com/Sky1-Linux/linux-sky1/blob/57e018a398248d7e5e4d798610df79a557c0629f/patches/0010-media-cix-Add-Sky1-video-codec-VPU-driver.patch).
- [Firmware provenance](https://github.com/Sky1-Linux/sky1-firmware/tree/dd81690747ddb092bcc2a221daa0f8f679ee4bc4).
