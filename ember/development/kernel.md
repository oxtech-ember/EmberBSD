# Develop the EmberBSD kernel

Follow [CONTRIBUTING](../../CONTRIBUTING.md) for every shared change.
This guide supplies the kernel-specific decisions and evidence.
For a new physical target, also follow [adding a board](adding-a-board.md).

## Locate the change

| Area | Source owner |
| --- | --- |
| Architecture entry, MMU, interrupts and platform code | `sys/arch/` |
| Common drivers and bus attachments | `sys/dev/` |
| AArch64 kernel configuration | `sys/arch/evbarm/conf/` |
| amd64 kernel configuration | `sys/arch/amd64/conf/` |
| Device trees | Architecture DTS and `sys/external/gpl2/dts/dist/`; inspect the selected build |
| Loadable modules | `sys/modules/` and the selected kernel headers |
| Loader and firmware integration | `sys/stand/`, architecture stand directories, and `ember/boot/` / `ember/firmware/` |
| Focused contracts | `ember/tests/` and `ember/tools/`; follow the owning subsystem guide |

Read the actual attachment, configuration, consumers, and existing tests before editing.
The patches in `ember/patches` are already applied to this tree.
Firmware series are separate inputs applied by their pinned builder.
Do not apply either series to arbitrary sources.

For `COPY_SYMTAB`, the previous kernel supplies a size estimate. The linker
uses the unstripped kernel with CTF to check the new size. A missing estimate
or a changed size requires a second link. Only the final image produces
debug files and the boot image. Use `dbsym -p` to inspect the required and
available bytes without writing the kernel.

## Kernel configurations

The OS keeps general-purpose configurations, one for each functional task,
not one for each board. A driver of an absent device stays passive, so one
configuration serves all supported boards. Add a configuration only when a
task cannot use an existing one, and add its row here.

| Configuration | Task | Contents |
| --- | --- | --- |
| `GENERIC` (amd64) | General x86-64 system | PCI graphics, AMD GPIO and Realtek PCIe wireless devices, including RTL8821CE and RTL8822CE. |
| `GENERIC` (evbarm) | General ARMv7 system | FDT, PSCI, the architectural timer, GIC and serial console. |
| `EMBER64` | General AArch64 system; the default | `GENERIC64` with the passive drivers of the supported boards and the boot splash. |

On amd64, `GENERIC` attaches AMDGPU at PCI discovery before the generic framebuffer.
Install matching GPU and wireless firmware before the first boot.
The installation kernel and the separate DRM 6.18 kernel exclude this AMDGPU driver.

## Watchdog handoff for a trial boot

On the A733, a loader can hand the active hardware reset timer to the trial
kernel. Before entering the kernel, consume the trial selection on storage.
The next reset must select the known working installation until confirmation.
This selection and its storage format belong to the loader.

For a trial, configure the A733 watchdog for system reset with a 16-second
period. Verify that it is enabled. Set the empty boolean property
`emberbsd,trial-watchdog` in `/chosen` of the trial device tree.
Leave it absent for ordinary boots. The driver checks the enabled and reset
bits before it hands the running timer to sysmon.

By default sysmon feeds the timer during scheduled kernel execution for up to 120
seconds after handoff. A stalled kernel leaves the hardware timer running.
At the deadline sysmon stops feeding it and refuses late disarm.
The reset can take up to one additional hardware period.
The A733 timer appears as `sunxiwdt0` armed in external tickle mode.
An external tickle request returns `EBUSY` during handoff.

For an extended updater trial, the controller requests
`max(120, ember_update_health_timeout + 60)` seconds of grace through
`WDOGIOC_SBOOTGRACE`. Sysmon measures grace from the original handoff and
keeps the watchdog armed at its existing hardware period. See
[sysmon(4)](../../share/man/man4/sysmon.4) for the ioctl contract.
[The health grace test](../tests/health-grace.py)
checks the kernel and updater deadlines on a simulated clock.

The service that accepts the trial checks the active timer, boot identity,
root and required local services. It disarms the timer with
`/sbin/wdogctl -d` before recording the accepted selection on storage.
If disarm fails, retain the previous selection.
An incomplete trial must leave the previous selection in effect.
Test both a stalled boot and a boot that reaches userland without confirmation.

## Extend the kernel

Select the narrowest mechanism that serves the functional task:

| Mechanism | Use | Rule |
| --- | --- | --- |
| Built-in driver | A device of a supported board | Add its attachment to the general-purpose configuration. Without its ACPI or FDT match it does nothing: no MMIO, power, clock or firmware action. |
| Default-off option | An experimental or bounded code path | Declare it with `defflag` in the owning `files.*`. The general-purpose configuration does not set it; a trial configuration does. |
| Attachment flags | A bounded diagnostic mode of one driver | The default flags keep the driver passive or minimal. A trial configuration sets other flags. |
| Loadable module | A driver loaded at run time | Add it under `sys/modules/` and to the `modules` list of its target in `ember/build-kernel.sh`, which builds it against the objects of the same kernel; install them together. Load it before securelevel 1 in `ember/etc/rc.d/ember_modules`. |
| Device tree | An FDT board description | Integrate the DTS in the builder output and in an actual loader selection path. |
| Prepared external source | Code that a Ports producer prepares | Declare it in [`ember/shared-sources.json`](../shared-sources.json) under `kernel.configs`. A local trial uses the `default` entry; an option that reads another source belongs in a general-purpose configuration first. |
| Contract | A host check of actual kernel source | Add it to `ember/tools/kernel-contracts.sh` and its inputs to `kernel-contracts-inputs.txt`. |

## Modify a kernel

A temporary configuration for a test or for development is normal. Keep it
as a local file, not in a repository. It includes a general-purpose
configuration and changes only the trial options. Build it by its absolute
path: `ember/build-kernel.sh OUTPUT /path/to/NAME`. Its name must not be the
name of an OS configuration: the objects and outputs are named by it.

Do not keep a temporary configuration after the work:

- When the code is checked and debugged, merge it into `main`, add its drivers
  or options to the general-purpose configuration, and delete the temporary
  configuration.
- Run a single test on the general-purpose kernel. Do not keep a configuration
  for one test.
- Board records in [DevBoards](https://github.com/oxtech-ember/EmberBSD-DevBoards)
  use the general-purpose kernel.

## Reproduce on pinned input

Record the symptom, source revision, configuration and smallest reproducer.
Capture a sanitized boot log for a boot failure.
Identify the artifact selected by the loader; a guest's `/netbsd` can differ from QEMU's `-kernel` input.

Keep the shared checkout intact and use the worktree procedure in CONTRIBUTING.
Run the relevant test before and after a fix.
A host contract can isolate ordering or memory ownership without access to the board.
It cannot prove controller timing, DMA, wiring, clocks or firmware behavior.

## Build the proposed commit

Commit the candidate before a reproducible build.
Use [the cross-build guide](../../tools/docs/cross-build.md) for clean exports, compiler selection, commands and outputs.
Use the common [Ports toolchain](https://github.com/oxtech-ember/EmberBSD-Ports/tree/main/profiles/development-toolchain)
through the SDK. LLVM/Clang is the default; a rare platform may explicitly
select GCC with `EMBER_COMPILER_FAMILY=gcc`. Kernel-only mode does not require
an application sysroot or supply a complete application runtime. Both families
consume the common Ports-prepared LLVM sources through `EMBER_LLVM_SOURCE`.
The tools phase also needs Ports-prepared byacc and Heimdal sources through
`EMBER_BYACC_SOURCE` and `EMBER_HEIMDAL_SOURCE`; the latter supplies the host
ASN.1 compiler even for a kernel-only build. A kernel with libz also reads the
common Ports-prepared zlib source through the optional `EMBER_ZLIB_SOURCE`
(see the [base zlib contract](../../lib/libz/README.md)); the EMBER kernels do
not. The wrapper forwards the source paths explicitly to `build.sh`, including
on Linux where the SDK runner does not inherit arbitrary source variables from
the environment.

[`ember/shared-sources.json`](../shared-sources.json) names the Ports producer
and package of each prepared source in the `REPRO_EXTERNAL_ROOTS` table of
`share/mk/bsd.sys.mk`, and the sources that each kernel configuration reads.
The SDK build plan uses it to select and identify the sources of a kernel.
After the build, `build-kernel.sh` reads `REPRO_EXTERNAL_SOURCE_VARS` from the
kernel and module objects and stops if they differ from the declaration, with
`ember/tools/shared-sources.py`. When a configuration reads another source,
for example littlefs, add the configuration to `kernel.configs`.
Host contracts use the shared SDK native-check runner and independent
`EMBER_HOST_PREFIX`/`EMBER_HOST_COMPILER_FAMILY` selection. The wrapper passes
that prefix's include, library and runtime-library search paths to the runner's
compiler bindings, including for contracts that use only `CC`. These generated
bindings refresh under the output lock at each wrapper invocation; the SDK
validates their reuse between checks within that invocation.
Keep historical GCC build results separate from Clang build and boot checks.

Inspect the selected builder before choosing a configuration.
`ember/build-kernel.sh` builds the `aarch64` target by default;
`EMBER_KERNEL_TARGET=amd64` selects an amd64 configuration from
`sys/arch/amd64/conf/` (default `GENERIC`), see the
[cross-build guide](../../tools/docs/cross-build.md).
For an ARL system with a separate UEFI display and NVIDIA render device,
select `GENERIC_ARL_DRM618`. The wrapper builds `drmkms618`, `drmkms618_sched`,
`drmkms618_ttm`, `efidrm618`, `nouveau618` and `usbverbose` with that kernel.
On the MSI Vector 17 HX AI, select `MSI_VECTOR_17HX_DRM618`. It has 1000 Hz
ticks and also builds `if_iwx` and `ivpu`.
Its debug kernel is `MSI_VECTOR_17HX_DRM618_DEBUG`.
Every amd64 kernel build also compiles the DRM 6.18 modules that its
configuration does not install, `i915drm618` included.
Their objects stay in `OUTPUT/obj/module-check`, and none of them is published.
Use a separate output for a debug kernel and for the previous
working kernel. All 6.18 profiles share the module filenames. Reusing an
output replaces the modules. Other amd64 profiles still build `efidrm`
against DRM 5.6. See the [DRM 6.18 loading order and firmware requirements](../../sys/external/bsd/drm2/drm618/README).

Use `EMBER_KERNEL_TARGET=earmv7hf` for the ARMv7 hard-float target.
Its default configuration is `sys/arch/evbarm/conf/GENERIC`.
The wrapper supplies the ELF kernel, the raw `.img`, the legacy U-Boot
`.ub` and `rk3506b-luckfox-lyra-zero-w.dtb`. Use `--outputs` to list them.

For the Lyra Zero W handoff, keep UART0 enabled at 24 MHz and 1500000 8N1.
Load the `.ub` on a 1 MiB boundary. Its 64-byte header puts the entry point
at the offset that `arch/arm/arm/armv6_start.S` requires. Use `bootm`
with the separate DTB. The loader passes the DTB address in register r2.
The DTB describes the three Cortex-A7 CPUs, PSCI, GIC-400, timer, UART0
and the removable four-bit SD slot. It reserves the first MiB for firmware.
The kernel polls GPIO1_B6 for card detection and uses the fixed 3.3 V rail.
The RK3506 CRU uses the crystal as the card clock source. The host runs at
up to 12 MHz with this clock. U-Boot must leave the peripheral bus roots
enabled. Use the matching DTB with the upstream clock and reset IDs.
The vendor SDK uses different IDs for the same CRU compatible string.
The driver uses the upstream binding's required `xin` input to identify it.

OTG1 at `0xff780000` connects to the onboard CH334F USB hub. The DTB selects
host mode. The board DTB assigns GPIO1_C5 to the onboard radio (U10 WL_DIS#).
Before USB enumeration, the kernel drives this line low for 20 ms, then high
for 20 ms. It preserves an existing high output. A pulled-up input still
requires the sequence. GPIO1_C7 selects the onboard antenna.
The delays follow the [Rockchip BSP power-key sequence](https://github.com/EliSofke/LuckfoxLyraSDK/blob/6dcbca0d8a517d79bd8fb4205ca4966b136604bc/kernel-6.1/net/rfkill/rfkill-bt.c#L334-L345).

The USB2 PHY uses the 24 MHz reference and its internal 480 MHz
output. U-Boot must leave the system bus clocks running and the USB resets
released. On the serial console, check for the DWC2 host and the downstream
hub. On the radio's vendor WLAN interface, `uaicfw` reads the chip ID and
sub-ID with firmware commands. It then asks the MAC management task for its
version. A complete reply identifies a responsive FullMAC service. Its patch
revision and startup state still require separate evidence. Firmware loading, wireless association and a network
interface still require a USB radio driver.

The clock and reset IDs come from [Linux commit
84898f8e9cea](https://github.com/torvalds/linux/commit/84898f8e9cea06f8178fc5ca53f068180f7bfba0).
The board-level wiring follows the [Zero W schematic and SDK
references](https://wiki.luckfox.com/Luckfox-Lyra/Download/).

The wrapper explicitly selects DTBs and matched modules for each invocation.
It also publishes the native YS-M33 A133 DTB; its WLAN node remains disabled.
This adds a build artifact, not a firmware/loader selection or radio-enable path.
The wrapper is not an automatic image builder for new boards.
Each DTS needs build/install integration and an actual firmware or loader selection path.
An ACPI target needs the corresponding tables and attachment path instead of an invented DTS.

Use output directories outside the source export, specific to revision, configuration and toolchain.
Record full source IDs, compiler versions/triplets, firmware IDs, exit status and output hashes.

When an OS release already built the default AArch64 or ARMv7 kernel, the SDK
may run `build-kernel.sh` in postprocess mode to build matched modules and device
artifacts without rebuilding the kernel. Set all three variables:
`EMBER_KERNEL_SETS_OBJECTS` to the release `-O` root,
`EMBER_KERNEL_SETS_TOOLS` to its `TOOLDIR`, and `EMBER_KERNEL_SETS_ROUTING`
to the native routing directory under that `TOOLDIR`. The script accepts only
AArch64 `EMBER64` and ARMv7 `GENERIC`, verifies their kernel files and tools,
and writes postprocessed outputs to its normal separate output directory.
The SDK selects the host tools once for all device trees, modules and
source queries in `ember/tools/kernel-artifacts.sh`. The parent checks the
staged files before publication. It never modifies the release kernel object. User configurations and other
targets use the normal kernel build path.
`build-kernel.sh` builds only from a Git checkout and writes its revision,
`EmberBSD:COMMIT`, into `kern.buildinfo`; uncommitted changes of tracked
files add `-modified`. A caller cannot set `BUILDINFO`.
Use modules and headers from the same selected kernel build.
Account for kernel/userland interfaces and each dependent consumer when an ABI changes.

## Validate the change

For amd64 configuration changes, check the generated attachment tables.
Use the host `nbconfig` from the matching SDK kernel build.

```sh
"$sdk_python" -B ember/tests/amd64-generic.py "$output/tools/bin/nbconfig"
```

1. For a logic or behavior repair, check the reproducer against the old code and the fix.
   A trivial fix needs no reproducer or regression test.
2. Run the affected subsystem contracts and shared-path regressions.
3. Build the selected configuration and affected modules from the clean commit.
4. Run applicable native checks and the stated VM or physical scenario.
5. Review the entire diff and the evidence limits before integration.

The portable kernel suite has one owner: `ember/tools/kernel-contracts.sh`.
`ember/check-kernel.sh OUTPUT [BASE_COMMIT]` runs it; `ember/build-kernel.sh` does not.
On native EmberBSD amd64, set `EMBER_NATIVE_ASAN_RESOURCE_DIR` to the
absolute `lib/clang/<major>` directory of the selected compiler-rt package
for ASan contracts. The SDK runner selects the resource directory and applies
the required PaX setting to the sanitized test executables.
See [SDK native source checks](https://github.com/oxtech-ember/EmberBSD-SDK/blob/main/docs/native-checks.md#netbsd-amd64-addresssanitizer).
Set `EMBER_WPA_SOURCE` to the absolute path to the prepared Ports WPA tree
when running the full suite or selecting either station contract.
Set `PVR_QUERY_FIRMWARE` to the pinned image to include the PowerVR query contract.
With `BASE_COMMIT`, it runs only the contracts that the changes can affect.
`ember/tools/kernel-contracts-inputs.txt` records the source inputs of each contract.
A contract without an entry runs on each change.
When a contract reads other files, run `ember/tools/kernel-contracts-trace.py` again.
Run all contracts before a release.
Native-only contracts remain separate when the host cannot execute them.
The source-encoding regression is `python3 ember/tests/contract-source-encoding.py`;
it exercises the owning PRIME and DMA-BUF runners with UTF-8 source comments
under an ASCII locale.
The build orchestration regression is `sh ember/tests/build-kernel.sh`.
Its controlled fixtures test routing, version refresh, failure cleanup and contract selection.
The new-commit case refreshes only the version object and keeps unrelated
objects and another configuration; a caller `BUILDINFO` and a source without
Git fail.
These fixtures do not build a kernel or validate its embedded version string.
Follow the selected subsystem's commands rather than rerunning unrelated full builds.

For C/C++, run Cppcheck on the affected source and executable contracts.
Use target headers, macros and actual compile options, preferably a compilation database.
Add Clang Static Analyzer for supported C/C++ paths.
Use GCC `-fanalyzer` only for code built with an explicit GCC platform profile.
Record analyzer versions, coverage, findings, and each justified suppression.
Compare inherited findings when adapting an upstream implementation.

Run actual-source user-space contracts with Valgrind Memcheck where supported.
Enable uninitialized-value and leak checks with a nonzero error status.
Valgrind does not inspect a running kernel or physical DMA.
On unsupported hosts, record that gap and use applicable ASan/UBSan or kernel diagnostics.
Name the sanitizer and its actual result; record Valgrind separately as executed or unavailable.
Static analysis and host execution supplement device acceptance.

The [native CMA import contract](../../sys/external/bsd/drm2/drm/docs/drm-cma-import.md) checks imported-page
ownership and segment bounds with the actual native source.

### Check Arm poweroff

Run `sh ember/tests/psci-poweroff.sh` with the selected host compiler.
The test exercises the kernel code without a scheduler. It checks IPI targets,
early shutdown, pending CPU transitions and firmware errors.

Boot an AArch64 VM with one CPU and then with multiple CPUs. Run `halt -p -q`
and `halt -p` on separate boots. Check for a guest shutdown event in QEMU.
A zero exit status alone can also indicate a reboot with `-no-reboot`.

For a contention test, use a diagnostic kernel. After `pmf_system_shutdown()`
and before the final `splhigh()`, queue a low-priority `xc_unicast()` on
another CPU. Keep that request busy for two seconds without waiting for it
on the caller. Confirm that the guest powers off while the request is busy.
Remove the diagnostic code and repeat the shutdown tests on the final kernel.

### Check page mappings and swap

Run `/usr/tests/modules/t_uvm swap_slots` as root with matching kernel modules.
Use `swapctl -l` to confirm the active swap target. A skipped case gives no coverage.
To isolate each swap path, enable one target at a time. Test a partition and a file separately.
Run `/usr/tests/modules/t_uvm uncached` on physical hardware to check cache effects.
QEMU checks the mapping paths only.

## A reproducible regression example

[USB control recovery](../../sys/dev/usb/docs/usb-control-recovery.md) provides an actual-source concurrency regression.
This exercise uses an already merged repair; it is not a new contribution.
Run from a fresh checkout containing this guide. Set `work` to a new absolute directory:

```sh
set -e
work=/absolute/new-usb-exercise
mkdir "$work"
git show 294614ed81a5^:sys/dev/usb/xhci.c > "$work/before.c"
git show 294614ed81a5:sys/dev/usb/xhci.c > "$work/after.c"
if XHCI_TEST_CASE=stall sh ember/tests/xhci-control-recovery.sh \
    "$work/before.c" "$work/before" > "$work/before.log" 2>&1; then
    echo 'Unexpected baseline success' >&2
    exit 1
fi
XHCI_TEST_CASE=stall sh ember/tests/xhci-control-recovery.sh \
    "$work/after.c" "$work/after" > "$work/after.log" 2>&1
```

Inspect both logs. The old program must compile and fail its terminal-STALL assertion.
A compiler error, missing revision, or timeout does not establish that failure.
The fixed program must print `xHCI control recovery: PASS`.
This contract tests recovery scheduling with kernel doubles, not Orange Pi USB hardware.
Do not reapply the historical patch to current `main`.

## Boot and recovery

Use the agreed external media or disposable VM first.
Define a known working kernel and recovery path before writing a device.
On a running efiboot AArch64 board with one GPT disk,
`ember/install-kernel.sh BUILD_OUTPUT [CONFIG]` replaces the file that the
default `boot.cfg` entry boots, as efiboot finds it. Supply a kernel from the
selected trusted build output. The installer requires a little-endian AArch64
ELF64 executable with a file-backed entry point. It checks the load segments
against the file size and verifies the staged copy before it changes the boot
menu or recovery kernel. The file selected by the default entry must be the
running kernel; it stays as `netbsd.recovery` on the same partition, and
`boot.cfg` gets the new kernel, the recovery kernel in single-user mode and a
command prompt. Otherwise the script stops without a change.
On a two-slot system, the script runs `ember-update apply-kernel` instead.
That command overwrites the other slot and asks first. A run without a
terminal needs `install-kernel.sh -y`. Reboot into the
new kernel before the next installation. Its test is
`sh ember/tests/install-kernel.sh`.
Record console output, memory, storage/network checks, workload and duration.
Identify the running kernel and matching module hashes.
Check cold boot, reboot and recovery when these are part of the support claim.

Coordinate changes to the loader entry, image contents, release build ID and set compatibility with their owner.
An amd64 installer result does not establish an AArch64 boot path.
A source-menu change or unpublished download server does not establish a network installation.
Keep pending boot work out of a kernel repair unless it is an explicit, tested dependency.

Update the DevBoards hardware profile or subsystem guide and the relevant README statement after validation.
Submit through CONTRIBUTING. Prepare any NetBSD upstream proposal separately.
