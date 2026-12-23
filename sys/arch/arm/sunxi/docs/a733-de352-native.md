# A733 DE3.52 native linear-plane probe

This is an original BSD-2-Clause driver with AI assistance. It uses hardware
facts from the pinned sources below. It imports no GPL implementation.
The probe is a native DE consumer. It is not a KMS device or a framebuffer
console. A successful software contract does not establish visible HDMI.

## Entry and ownership

Attachment validates FDT properties. It does not map, read or write display
MMIO. An administrator must request `hw.sun60ide0.stage=1` explicitly.
Use the actual attached device name. The request runs one bounded experiment.
No console output occurs inside the request handler.

The same softc address identifies the PCK, CCU, memory and output claims.
PCK domains DE_SYS 1 and VO1 10 are reserved first. The CCU DISPLAY claim is
reserved next. A separate fixed memory claim excludes native clock writers
for the whole retained lifetime. Two equal snapshots do not replace a claim.

The provider retains the PCK and CCU claims before the first attempted DE0
clock write. A provider error can still return `retained=true`. The consumer
keeps that state. It does not reset, stop or disable hardware after a fault.
Both provider fault APIs record sticky failure without hardware writes.

Before retention, release runs in reverse order. A failed CCU release keeps
both claims. A failed PCK release keeps its claim. `release_error` records
the release error separately from the initial `result`. A remaining claim
rejects another request. Release is not inferred from a failed return value.

The CCU provider selects the documented running PERIPH0-400M parent for DE0.
It does not enable PLL_DE. Its fixed operation sets mux 3/div 1 with the module
gate closed, releases DE0 reset 16, opens bus gate 0, then opens module gate 31.
Each owned field has a readback. DE_SYS and VO1 parent resets must already be
released. The provider must confirm the borrowed reference and parent rates.
This permits DE top access only. It does not prove internal clocks or DMA.

## Memory admission

The initial binding accepts `allwinner,display-engine-v352` at
`0x05000000`, size `0x400000`, with one DE0 clock and PCK domain 1.
`output` identifies the output provider.
The common A733 DTS keeps DE and both memory resource nodes disabled.
It does not supply an output phandle. A board integration must select its
native output provider before it enables DE. The zero-length
`netbsd,consumer-managed-power` property keeps generic FDT attachment from
requesting a power transition before the explicit driver operation.

The `iommus` cells must select ID 8 and bypass flag 1 from a disabled
`allwinner,iommu-v20` node at `0x03900000`, size `0x20000`, with two cells.
The `nsi` cells must select port 2 from a disabled `allwinner,sunxi-nsi-v2`
node at `0x02020000`, size `0x10000`, with one cell. Active memory providers,
nonempty ancestor `dma-ranges`, ancestor `iommus`, and `iommu-map` are rejected.
A missing IOMMU provider or an unchanged DMA tag is not mapping evidence.

The fixed memory claim covers these seven CCU words. Each is sampled twice.
The complete samples must match before any IOMMU or NSI access.

| Word | Required borrowed fields |
| --- | --- |
| IOMMU1_BGR,0x5b4 | reset 16 and gates 2:0 set |
| NSI_CFG_BGR,0x584 | reset 16 and gate 0 set |
| MBUS_CLK,0x588 | gate 31 set, mux 1 PERIPH0-600M, DFS/update clear |
| MBUS_MASTER,0x5e0 | IOMMU1 bit 1 and DE_SYS bit 11 set |
| PERIPH_GATE,0x1908 | PERIPH0-600M manual gate 9 and configuration 25 set |
| PERIPH_STATUS,0x1988 | PERIPH0-600M status 25 set |
| NSI_CLK,0x580 | gate 31/reset 30 set, mux 3 PERIPH0-600M, DFS/update clear |

Only then does the consumer map IOMMU1 at `0x03910000` and NSI port 2.
The two complete IOMMU1 samples must show version 0x16, master 2 reset bit 2
released, global enable 1, master 2 bypass 1, and no master 2 interrupt status.
The offsets are 0,0x10,0x14,0x804,0x838. NSI mode 0x410 bits 1:0 must be 0;
select 0x418 bit 0 must be 1. Priority 0x414 is recorded without an ownership claim.
The strict proof repeats before DMA publication and after RCQ completion plus
vblank. The already valid borrowed profile needs no IOMMU or NSI write.

If the clocks are valid but the local master profile differs, the coordinator
can prepare master 2 before DMA allocation. This requires version 0x16,
global enable exactly 1, no unknown bypass bits and no master 2 interrupt.
It first acquires the [inactive-peer lease](a733-iommu1-isolation.md), before
retention. After DE0 top access is available, every internal DE module gate
must remain closed and core 0 reset asserted. No DMA object may exist.

The finite sequence sets master 2 bypass, NSI port 2 mode 0, NSI port 2 select
1, then releases master 2 reset. It preserves all other bits. Before each
step, the coordinator checks the retained owner, peer lease, cold DE state
and complete expected memory snapshot. It checks the full field word again
before a write and verifies the full written word afterward. It repeats the
cold-state and strict memory proof before it opens the internal DE core.
Any failure after retention keeps all claims and records sticky failure.

This profile does not write global IOMMU enable/reset, table addresses,
interrupt controls, TLB invalidation, shared clocks or peer registers. A
global-off IOMMU1 uses the separate [bounded cold-init sequence](a733-iommu1-cold-init.md).
That sequence still needs physical acceptance. The inactive-peer lease alone
does not authorize global writes.

The read-only `memory` sysctl returns native-endian 32-bit unsigned words:
version,valid,clocks[2][7],iommu[2][5],nsi[2][3]. Version is 1. Valid bit 0
means complete clock capture. Bit 1 means complete IOMMU and NSI capture.
These bits do not indicate acceptance. A partial access does not publish
partly initialized data. Each new proof clears the previous capture.

## Internal DE and first frame

Before internal writes, every DE module clock must be closed and core 0
reset must still be asserted. A closed gate does not prove that retained
RTMX/DMA registers are inactive. The consumer never asserts reset to replace
unknown state. All present channels must select core 0. Other output muxes
must not select TV0. The probe releases internal core 0 reset, opens its gate,
then releases the shared MBUS
reset and opens its gate. It preserves other fields. It does not open WB.
The older A733 top implementation supports this per-core gate operation;
the newer DRM implementation also opens WB. The isolated native choice
needs physical acceptance and is not inferred from a copied driver sequence.

The consumer checks that RTMX0, RCQ, offline mode, WB, blender pipes and every
present OVL layer are inactive. It rejects active AFBD/ATW/TFBD, UCH0 CSC,
scaling and backend FMT, deband, dither, gamma and SMBL processing.
It rejects unknown RTMX and layer bits that the fixed list would overwrite.
It does not clear an aperture or assume processing reset defaults.

The RGB route is UCH0 layer 0, physical channel 6, routing ID 8, blender port 3.
The video route is VCH1 layer 0, physical channel 1, routing ID 1, blender port 1.
Both use pipe 0, DE0 and DE2TCON mux value 4 (TCON_TV0). The fixed output is progressive RGB888 with
one pixel per clock. The output provider selects and validates an exact
sink timing. The DE consumer does not select or round a pixel clock.
The DMA geometry limit is 1920 by 1080, or 1088 source lines for video. It
does not promise every such mode.

The DE2TCON mux at 0x8010 uses the DE0 output endpoint ID of the vendor
DRM device tree, not the TCON node index. TCON_TV0 (`tcon3@5730000`) has
endpoint ID 4. TCON_TV1 has ID 5. ID 3 has no TCON. Sources: the pinned
vendor `sun60iw2p1.dtsi` (`disp0_out_tcon3`, `reg = <4>`),
`sunxi_tcon_of_get_id()` and `de_top_set_de2tcon_mux()`. The older display2
driver numbers TV0 as device 3; A733 vendor configurations disable that driver.
With value 3, TV0 scanned lines, but DE0 did not report busy, frame end or
RCQ status, and TV_DEBUG reported FIFO underflow.

The [native DMA allocator](a733-de352-dma.md) prepares one XRGB8888 color-bar
plane and an RCQ list below 4 GiB. The consumer configures only known
owned fields and preserves unrelated bits. The output order is:

1. Obtain an accepted mode through the retained output owner.
2. Allocate the plane and queue through native `bus_dma`.
3. Prepare the output timing and DE route.
4. Enable DE RTMX0 and start the output provider.
5. Recheck memory admission and publish both complete DMA maps.
6. Write and verify the queue address and the literal list length 224.
7. Clear prior RCQ flags, then request an update during observed DE busy.
8. Observe a new RCQ finish, matching layer/address/pipe registers, and two
   distinct output vblank sequences. Recheck memory admission.

The busy sample and request have a short interrupt-disabled critical section.
The request bit can clear itself; the consumer does not require readback 1.
Each RCQ wait makes a final status sample before it reports expiry at
100 ms. A busy sample still requires a zero request-control register
before the single command. A finish sample still requires the owned
register readback. RCQ flags use W1C. Output TV0 vblank uses a separate
provider contract and W0C. A stale finish flag or one old vblank is insufficient.
The fixed list length 224 does not establish a full 32-bit writable length field.

DMA publication is irreversible before the first address write attempt.
An error or timeout after publication retains both buffers. The driver has
no stop recovery, detach or unload operation after a fault. The repeated-frame interface below
can retire a replaced external frame. It cannot release the retained hardware
claims or establish a general stop/isolation operation.

## Repeated linear frames

`sun60i_a733_de352_scanout.h` exposes a cached state query, one opaque client,
and synchronous frame submission. The query performs no display I/O. It
requires successful explicit stage 1. The stable DMA tag belongs to the retained
bootstrap allocation. It is valid for the whole boot. It restricts all pixels
and queues to addresses below 4 GiB. A client must not substitute a parent tag.

The first profile accepts linear XRGB8888, offset zero, one loaded DMA segment,
and the exact admitted dimensions. The extent must cover the complete pitch
and height. A frame with a color matrix is YUV420 or NV12 instead. The display
engine converts and scales it into a rectangle inside the mode. See the
[frame format](a733-de352-format.md#yuv-420-picture). Each frame has its own
immutable RCQ list with [all changed registers](a733-de352-format.md#register-list). The
layer high address byte remains zero. This profile does not expand the list
length or establish the unverified length-field width.

A sleepable frontend worker first waits for producers. Under the reservation
lock it rechecks writers and publishes a pending READ scanout fence. It then
unlocks the reservation and submits. A producer wait alone does not exclude
later writers. Submission must not hold DRM, reservation or provider locks.
The provider can wait for memory for the unpublished RCQ list before it
takes the DE lock again. An admitted list stays immutable until retirement.
The retain callback pins the loaded map, backing storage and callback code.
The DE provider synchronizes pixels and the queue with PREWRITE before its
first pointer attempt. It never unloads the caller's pixel map.

With `emberbsd,shadow-scanout` set, the frontend uses the fast submit.
The driver scans out the client buffer. The flip event reports the first TV0
field with the new address. The displaced buffer is released at that edge.
Each RCQ request has a ticket. The provider checks that the RCQ finished and
that the DE register contains the requested address. It correlates these
results with the TV0 interrupt and scan position for that ticket.
If the request overlaps the field start, the proof assumes that the RCQ loads
the address before the first fetch of that field. The BSP uses the same order.

An address-only flip has distinct addresses and identical plane settings.
Its readback covers only the addresses. All other updates read back the whole
list, except the filter weights. The hardware does not return these weights.
It skips the full PHY check. Set `hw.sun60ide0.verify_flips=1` to request the
full plane and PHY checks on each flip. An uncertain edge uses the two-field
barrier. A fast submit that follows a guarded update also uses that barrier.

The fast submit returns `EALREADY` for the visible buffer and starts no DMA.
A resubmission of the visible buffer then uses the guarded path.
The guarded path accepts that buffer. A successful flip lets the client submit
the next frame. The provider keeps potentially active memory pinned on a fault.

On the guarded path the coordinator verifies the old queue and route.
It checks a new RCQ finish, the layer words and blend pipe on a full update.
It samples a TV0 baseline after successful RCQ readback.
Two validated events beyond that baseline permit retirement. One IRQ
sample can report several counted events. Polling counts only acknowledged
flags. An unvalidated sequence advance discards earlier retirement credit.
The 100 ms wait starts after the baseline is sampled. Each native output
observation validates shared resources once, then checks the PHY and TV0.
An IRQ-backed output samples the counter under its interrupt lock after
shared resource and PHY checks. HDMI waits on a condition variable under
that lock. Its interrupt handler acknowledges vblank, advances the raw
count and signals the waiter. The waiter rechecks the count under the
same lock after any wake. It also returns the count at the monotonic
deadline. The raw wait reads no registers or rails. An IRQ provider without
a wait callback uses the one-tick sleep and raw sample. After two counted
IRQs the worker performs the full observation before retiring the old buffer. A count advance without validation replaces the
baseline. On expiry, the worker takes one final IRQ-only sample to cover
scheduling delays between a sample and the deadline check. Without an IRQ,
it uses ordinary poll observations and the original cutoff. At the IRQ
cutoff, a final raw sample exactly one advance beyond the
initial post-RCQ baseline permits a fresh full observation. If that
observation validates only one advance, it grants one extra window. The
window expires one nominal mode period plus one scheduler tick after the
original cutoff, with at most 50 ms extra. The first full observation must
finish within that cap to grant the extra window. If it starts within the
cap and validates two advances, its result is accepted after the cutoff.
Once the window is granted, its cap ends all further waits. One final raw
sample can still show two advances and trigger full validation. An
unvalidated advance in the extra window ends the wait.
If the ordinary final raw sample already has two advances, the existing full
validation after a scheduling delay still applies. A passive timeout sample
never completes an update.
The completion time is the software
observation time.

Only that proof retires the previous external frame. The provider performs
POSTWRITE and releases its queue, then calls the frontend release callback
outside the DE lock. That callback can signal the READ fence and drop the GEM
reference. A pre-DMA failure also releases a successfully retained new frame.
An error after the first pointer attempt retains both old and new frames,
queues and pending fences until reboot. No implicit stop or reset occurs.
Client release is permitted only before its first pointer attempt.

These source contracts do not establish physical page flips or a DRM frontend.
The bootstrap buffer and its DMA tag remain retained even after replacement.

## Source facts and checks

All BSP references use commit
`2ac08e8c7cdc28abbdc5c9a9dd812f887ae9c79f` of
[linux-orangepi](https://github.com/orangepi-xunlong/linux-orangepi/tree/2ac08e8c7cdc28abbdc5c9a9dd812f887ae9c79f).
The A733 User Manual v1.00 has SHA256
`cdd77e5779d3c69d41b5f237f3db3db51c67fdf0f3aca9a2eedc77d9420f248d`.
It supplies the CCU fields, address map, IOMMU master assignment and TV0 facts.

Within that BSP, `bsp/configs/linux-5.15/sun60iw2p1.dtsi` supplies the DE,
IOMMU and NSI bindings and the 0x16 IOMMU version. The DTS is dual GPL-2.0+
or MIT. `bsp/drivers/iommu/sunxi-iommu-v2.c` supplies per-instance and
per-master address arithmetic and bypass meaning. Its SPDX identifier is
GPL-2.0-or-later; an older comment also claims dual BSD/GPL terms. This code
is used only for hardware facts. `bsp/drivers/bus/sunxi-nsi.c` and `.h` supply
the NSI port facts. The C file has GPL-2.0-or-later SPDX and an older GPLv2
notice. No implementation is imported under either interpretation.

Under `bsp/drivers/drm/sunxi_device/hardware/lowlevel_de/`, `de_top.c`,
`sunxi_de.c`, and the OVL/BLD/FMT/scaler/compression/backend platform and
register headers supply the DE topology and bit positions. They are
GPL-2.0-or-later. The older A733
`bsp/drivers/video/sunxi/disp2/disp/de/lowlevel_v35x/de35x/de_top.c` supplies
the per-core clock field description. It has GPL-2.0-or-later SPDX and an
older GPLv2 notice. This cross-check is within the same BSP, not independent
hardware evidence. They are hardware references, not copied
implementation or a permissive driver dependency. See the linked
[format contract](a733-de352-format.md) for the exact plane/list layout.

```sh
python3 ember/tools/a733-de352-native-contract.py
DE352_CFLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer' \
    python3 ember/tools/a733-de352-native-contract.py
```

The fixture executes the actual consumer, DMA and formatter bodies. It uses
controlled FDT, MMIO, clock, PCK, output and DMA calls. It checks guarded
attachment, claim order, rejected memory states, incomplete capture,
release failures, inactive blocks, publication, stale flags, bounded waits,
self-clearing commands, RCQ register evidence and independent vblank.
These checks are not physical scanout acceptance. A board check must record
the exact kernel/DTB, mode, raw guards, visible pixels and failure boundaries.
HDMI PHY/DDC/EDID, KMS, PRIME and accelerated Plasma need their own checks.

## Native build integration

`files.sunxi` selects the DE352 formatter, DMA adapter, and FDT coordinator
through `sun60ide`. `GENERIC64` includes that attachment. The coordinator
uses the public CCU memory register enum and the retained DISPLAY APIs.
Its raw memory record stays at version 1 with seven CCU words per sample.
The host contract extracts that enum from the public CCU header.

The SoC DE, memory-provider and output nodes are disabled by default.
The normal Zero 3W and the optional Zero 4 graphics DTBs provide the complete
DE and native output bindings. See [A733 DTB modes](a733-boot-modes.md).
Attach exposes the explicit stage. It does not start DMA or scanout.
The memory-provider nodes remain disabled; the coordinator still requires its
strict memory proof before DMA. The output provider registers under the same
phandle and validates the same owner cookie. Kernel build, memory readiness
and physical scanout acceptance remain separate requirements.

## Cached cold-init diagnostics

`hw.sun60ide0.cold_trace` returns cached data under the DE lock. It does not
read or write hardware. Version 0 means that no cold-init map was attempted.
Version 1 contains 89 native-endian `uint32_t` words (356 bytes):

- Words 0–4: version, phase, operation index, field-valid bits, error.
- Words 5–9: register offset, mask, before, requested value, after.
- Words 10–14: capture attempt, last complete capture generation, completed
  read count in the current attempt, last capture flags, current capture offset.
- Words 15–88: the last complete pair of 37 IOMMU samples. Their order is the
  fixed global and six-MIC register order in `de352_cold_reg()`.

The operation index is zero-based. `UINT32_MAX` means no indexed operation.
Field-valid bits are 1 for register and mask, 2 for before, 4 for requested,
and 8 for after. A delay has only requested valid; its value is microseconds.
Invalid fields contain zero, except the invalid offset sentinel `UINT32_MAX`.

Capture flags are 1 for two complete samples, 2 for equal samples, and 4 for
successful checks after the samples. These flags describe the saved generation.
A new capture increments the attempt and resets its read count. It does not
replace the saved pair until all 74 reads succeed. If generation differs from
attempt, the saved pair belongs to an earlier attempt. A partial read never
publishes uninitialized words. Neither equal samples nor flags establish DMA
readiness or flush completion.

Phases are: 0 none; 1 DE map; 2 cold precondition; 3 peer power access;
4 IOMMU map; 5 initial capture; 6 admission; 7 guard allocation; 8 guard
publication; 9 operation precondition; 10 operation capture; 11 comparison;
12 delay; 13 direct read; 14 write attempt; 15 readback; 16 final precondition;
17 final capture; 18 final comparison; 19 cold sequence complete.
The returned error identifies the phase that failed. A later output failure
can coexist with a completed cold sequence and zero cold error. The record
adds no MMIO calls and does not change masks, delays, retention, or admission.

## Cached output preparation diagnostics

`hw.sun60ide0.run_trace` returns 13 native-endian `uint32_t` words (52 bytes)
under the DE lock. It performs no hardware access. The word order is:

- Version, valid bits, phase, result, width, height, pixel clock in Hz.
- Field-valid bits, DE offset, mask, before, requested field value, after.

Version 0 means step 7 was not entered. Version 1 records the admitted mode.
Valid bit 0 means step 7 was entered. Bit 1 means its local result is complete.
Result 0 without bit 1 does not establish completion. Phases are 0 none,
1 output preparation, 2 DE configuration, 3 mixer enable at 0x810c,
4 DE enable at 0x8100, and 5 step 7 complete. The existing `step` numbers
remain unchanged. Later failures do not replace a completed step 7 result.
Field-valid bits are 1 for offset and mask, 2 for before, 4 for requested,
and 8 for after. Invalid values are zero. The requested value is the masked
field value, not the full preserved-bit write. These values come from the
existing operation and readbacks. The cache adds no register access.

`hw.sun60ide0.output_trace` returns the optional provider's fixed
[preparation cache](a733-hdmi-native.md#cached-preparation-diagnostics).
`hw.sun60ide0.observe_trace` returns its first failed
[vblank observation](a733-hdmi-native.md#cached-vblank-observation-failure).
The DE lock precedes the output lock, as in the normal operation.
Both getters remain available after a retained output failure. An absent
provider returns `ENXIO`. A provider without the optional callback returns
`EOPNOTSUPP`. The sysctls reject writes with `EROFS`.
Neither cache grants readiness, retries a stage, or establishes scanout.

## Cached step 8 diagnostics

`hw.sun60ide0.submit_trace` returns 37 native-endian `uint32_t` words
(148 bytes) under the DE lock. It performs no hardware access. The word order is:

- Version, valid bits, phase, result.
- Request: samples, samples with busy bit 0x10, first and last 0x8104 value,
  last 0x8110 value, elapsed microseconds.
- Poll: samples, last 0x8104 value, elapsed microseconds.
- OR and AND of all 0x8104 samples.
- Register-valid bits and ten registers: 0x8100, 0x8104, 0x8108, 0x810c,
  0x8110, 0x8114, 0x8118, 0x811c, 0x8010, 0x804c.
- Output sample error and the 10-word
  [output register sample](a733-hdmi-native.md#output-register-sample).

Version 1 identifies this layout. Valid bit 0 means step 8 was entered.
Bit 1 means the result is complete. Phases are 0 none, 1 output start,
2 memory admission, 3 DMA publication, 4 queue registers, 5 RCQ flag
acknowledgment, 6 request during DE busy, 7 RCQ finish poll, 8 copy check
and 9 step 8 complete. The status AND starts at all ones.
The request and poll fields come from the existing reads in those loops.
These fields cover the first submission. The external update record
carries the same fields for later submissions.

After a step 8 failure, the coordinator reads the ten registers and requests
one output sample. It does this before it latches the output fault.
These reads add no register write and do not change the write order.
A timeout record identifies the wait that expired. It does not identify
the cause of that timeout.

## Cached external update diagnostics

`hw.sun60ide0.update_trace` returns a 384-byte native-endian version 5 record
under the DE lock. It performs no hardware access. The first eight
`uint32_t` words are version, valid bits, update phase, RCQ submit phase,
result, register, expected value and observed value. Four more `uint32_t`
words identify operation (1 frame, 2 disable, 3 stop), retirement wait
phase (1 baseline, 2 wait), number of samples and number of ENOENT results.
Five `uint64_t` values give the initial baseline, effective baseline, last
sampled sequence, last validated sequence and elapsed wait time in ns.
The last sampled sequence includes IRQ-only samples. The sample and ENOENT
counts cover full observations.
The effective baseline moves to an unvalidated advance. On a retirement
timeout, the owner copies the last TV0 observation before latching the fault.
The next 40 bytes hold two `uint64_t` values (raw sequence and cumulative
underflow count), then six `uint32_t` values (register valid bits, IRQ mode,
GINT0, TV_DEBUG, underflow pending and a reserved zero). GINT0 uses valid
bit 3 and TV_DEBUG uses bit 6. The cached raw sequence is the IRQ count
sampled by the last ordinary observation, or the acknowledged poll count.
The snapshot adds no MMIO.
The next 48 bytes contain the same eleven `uint32_t` request, poll, and
status words as `submit_trace`, then a reserved zero. Sample counts include
successful reads. The elapsed microseconds cover each attempted wait, and
status AND starts at all ones. The fields come from the normal RCQ
command and status path. Reading this record adds no MMIO.
The next 136 bytes describe one read-only snapshot at an external RCQ
finish timeout. Two words give the attempt flag and read-valid bitmap.
Two words give old and new queue addresses. Two eight-word arrays give
the old and new list values for OVL and BLD, in register order.
The next thirteen words give reads of 0x8104, 0x8110, 0x8114, 0x8118,
0x811c, seven words starting at 0x1c1000, and 0x281000. A final word
is reserved zero. The snapshot stops at its first read error.
The old array comes from the retained prior list. The earlier transaction
verified these values after the previous copy. The new array describes
the pending list. Use a distinct old and new pixel address when comparing
the observed words. Full agreement with the distinct new list proves the
copy reached these registers even if the poll missed the finish flag.
Agreement with the old list shows no new copy at the time of this sample.
An identical or mixed list cannot settle that distinction. The snapshot
does not retry, change the timeout result, or release either list.

The final 72 bytes describe the TV0 retirement-timeout sample.
Two `uint64_t` words give the raw IRQ sequence before and after the sample.
Four `uint32_t` words give the attempt flag and the results of the first IRQ
count, register sample, and last IRQ count. Check each result before use.
Polling-only output returns EOPNOTSUPP for the two IRQ count reads.
The ten remaining words use the ordinary output sample format. Check the
valid bits before comparing GINT0 (word 3) or the two TV_DEBUG words
(6 and 7). The output owner delays at least 1 ms between the TV_DEBUG
reads. This record is separate from the cached normal observation above.
The timed-out handoff keeps both lists, even if a later sample sees more
IRQs. The timeout sample adds no write or interrupt acknowledgment.
The DE uses the interpolated monotonic uptime for deadlines and completion
timestamps. The timecounter determines its resolution.
A zero wait phase means the update did not enter the wait. Valid
bit 0 means an external update started; bit 1 means its result is complete.
Update phases are 0 none, 1 preparation, 2 output start, 3 old-list check,
4 RCQ submission, 5 vblank retirement, 6 memory admission, 7 output stop and
8 complete. RCQ phases use the same values as `submit_trace`. The register
and values identify the most recent RCQ copy readback; they are meaningful
on a copy-check failure. A read error leaves the observed value zero. The
record is overwritten by the next admitted external update. On a fault,
the retained failure blocks later updates and preserves this record.

## Disabled primary plane

`sun60i_a733_de352_disable_plane` uses the same retained client, queue update,
readback, and two-vblank retirement path as a normal frame. Its immutable list
sets the layers of both routes to zero. It sets BLD control to 0x001: pipe zero
is disabled while its fixed-color bit stays set. The output uses its background
fill instead of channel data.
This maintains timing output without fetching a pixel buffer. A later frame
restores the normal 0x100 BLD control through an accepted queue replacement.

The pinned BSP `lowlevel_de/bld/de_bld_type.h` defines pipe0_fcolor_en at bit 0
and pipe0_en at bit 8. Its `de_bld_pipe_reset()` clears pipe0_en without
clearing pipe0_fcolor_en. These register facts do not import GPL implementation.
The initial native configuration sets the pipe0 fill color to opaque black
(`0xff000000`) and the output background color to zero. The pinned BSP
`lowlevel_de/bld/de_bld.c` selects the same pipe0 fill value for RGB output.
The disabled queue owns only its DMA list, and its
publication/retirement synchronizes only that list. Uncertain completion does
not release it or the previous frame. The retained output stop below follows
this retirement proof.

## Retained output stop

`sun60i_a733_de352_stop()` submits the disabled plane through the same RCQ
and two-vblank proof. It then stops the existing TV0 and DW-HDMI owner.
Only success sets output stopped. Repeated stop performs no hardware work.
A later submit restarts the prepared output before its new list.
The bootstrap list, native tag, memory isolation and clock leases stay owned.
Failures retain uncertain old and pending storage and block restart.

## Sink discovery before scanout

`sun60i_a733_de352_start()` is the shared start entry point. It serializes
the retained DE owner. The diagnostic stage calls the same entry point.
The first attempt acquires its clock and isolation leases, then asks the
HDMI owner for a mode before any DE mapping, cold-init, memory write or DMA
allocation. A checked low HPD or an unreadable EDID returns
`EAGAIN` without a sticky fault.
The next attempt retains the same leases and repeats sink discovery only.
A present sink admits the original checked scanout sequence once.
A completed start is idempotent. Other failures retain the original fault
boundary. This is retained discovery, not a release of clock ownership.
