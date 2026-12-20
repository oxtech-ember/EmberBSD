# EmberBSD: source and build entry points

EmberBSD is an independent NetBSD fork for single-board computers and
embedded systems. The repository
preserves the NetBSD source tree and history, adding device drivers,
kernel fixes, and build tools for specific boards. Changes in this fork
should not be treated as changes accepted by the NetBSD developers.

This tree integrates NetBSD-current from the Git revision in
[ember/source.json](ember/source.json) and reports release 11.2.
Build the adapted EmberBSD tree directly.
The patches in `ember/patches` record earlier work. Do not apply them again.
The X11 archive has a separate source pin. The base build does not use X11.

Build the kernel, modules, base libraries and headers from one source revision.
For a current kernel, use the complete release string for the module directory.
Use `sh sys/conf/osrelease.sh -k` to obtain it from the source tree.

Build and deploy from pinned EmberBSD sources. The retained NetBSD ABI names,
triplets and upstream identifiers do not select an upstream NetBSD build.
Record the origin of base libraries and headers in cross sysroots; see the
[Ports provenance requirements](https://github.com/oxtech-ember/EmberBSD-Ports/blob/main/profiles/common-build-tools/cross/sysroot.md).
Component acceptance does not establish a complete current base release.
The [CIX P1 root builder](ember/image/cix-p1.md) describes the reduced userland
and startup contract. Physical applicability belongs to
[DevBoards](https://github.com/oxtech-ember/EmberBSD-DevBoards/blob/main/boards/cix-p1-orangepi6plus/README.md).

For target selection and installation, follow [Installation and updates](https://github.com/oxtech-ember/EmberBSD-Docs/blob/main/configuration/installation-and-updates.md).
Use the [Service and application configuration](https://github.com/oxtech-ember/EmberBSD-Docs/blob/main/configuration/services-and-applications.md) for first login, network access, applications, updates and recovery.
The [amd64 VM walkthrough](usr.sbin/sysinst/docs/vm-installation.md) describes a full local-set development ISO.

## Hardware support and validation

[DevBoards](https://github.com/oxtech-ember/EmberBSD-DevBoards) owns the hardware catalog,
loader requirements, media layout and installation applicability.
Use [adding a board](ember/development/adding-a-board.md) for OS integration and executable checks.
The [Luckfox Lyra Zero W image builder](distrib/utils/embedded/README.rk3506.md) prepares ARMv7 microSD media for bring-up.
Run [native net80211 and CCMP contracts](ember/tools/native-net80211-checks.md) with the selected SDK host tools.
Document software mechanisms beside their subsystem. See [ownership](CONTRIBUTING.md#documentation-ownership).

The experimental [A133 GE8300 native firmware and compute path](sys/arch/arm/sunxi/docs/a133-gpu-fwboot.md)
supports compute and bounded offscreen Vulkan rendering through
[Mesa PowerVR](https://github.com/oxtech-ember/EmberBSD-Ports/blob/main/profiles/common-graphics/cross/powervr.md).
Hardware tests confirm Qt Quick frames with the
[Qt Vulkan offscreen profile](https://github.com/oxtech-ember/EmberBSD-Ports/blob/main/profiles/common-graphics/cross/qt-bsdfb-vulkan-offscreen.md).
GPU pixel readback feeds CPU `QBackingStore`/bsdfb presentation, without direct GPU scanout.
Cold power-on and full restart stability remain unvalidated.
The [A133 cable tools](ember/tools/docs/a133/ys-m33-a133-cable-stage.md) also provide
journaled native confirmation and normal-boot release with pinned SSH identity.
Host contracts cover interrupted operations; the complete factory installer remains incomplete.

## Building

The base build omits Postfix on all targets. Set `MKPOSTFIX=yes` in
`mk.conf` to include the server, queue directories and mailer configuration.
Use a clean destination when changing the set selection. Keep the object directory.

Cross-build on the development host with the common LLVM/Clang toolchain
from Ports. Use a full source export of a pinned commit and the SDK host
Python. Select the external prefix explicitly. Clang is the default compiler
family; select `EMBER_COMPILER_FAMILY=gcc` only for a platform that needs GCC.
Host tools and target code have independent compiler selections.
The kernel wrapper also requires the common native [BFD input](tools/native-tools/README.md#common-host-bfd)
through `EMBER_HOST_BFD_CONFIG`; this host input needs no application sysroot.
The [LLVM source and runtime interface](tools/docs/llvm-runtime.md) connects
base libraries to the common Ports producer while retaining the OS CRT and ABI.
See the [cross-build contract](tools/docs/cross-build.md) and
[SDK release workflow](https://github.com/oxtech-ember/EmberBSD-SDK/blob/main/docs/os-release.md).

Base headers and userland require the libedit source prepared from the canonical
Ports recipe. Pass `EMBER_LIBEDIT_SOURCE` to native make or use the SDK
`--libedit-source` option. See the [base libedit contract](lib/libedit/README.md).
Kernel and host-tool bootstrap builds do not require this source.
The native [bootstrap headers and CRT operations](tools/docs/cross-build.md#headers-and-crt-for-runtime-bootstrap)
prepare the limited base inputs needed before the common LLVM runtime exists.
They do not produce a complete application sysroot.

```sh
EMBER_BUILD_MODE=cross EMBER_EXTERNAL_TOOLCHAIN=/absolute/llvm \
    EMBER_HOST_BFD_CONFIG=/absolute/binutils-aarch64/host-bfd.mk \
    EMBER_LLVM_SOURCE=/absolute/prepared-llvm \
    EMBER_BYACC_SOURCE=/absolute/prepared-byacc \
    EMBER_HEIMDAL_SOURCE=/absolute/prepared-heimdal \
    EMBER_ZLIB_SOURCE=/absolute/prepared-zlib \
    EMBERBSD_SDK_SOURCE=/absolute/sdk-source EMBER_HOST_PREFIX=/absolute/native-prefix \
    sh ember/build-kernel.sh /absolute/output EMBER64
```

The build produces an ELF kernel, a native kernel image, device trees for
Zero 2 W, Orange Pi Zero 4 and Zero 3W, and Ethernet, Bluetooth UART, and WM8960
modules, plus the optional Pi 5 power-button fallback module. See the
[A733 DTB modes](sys/arch/arm/sunxi/docs/a733-boot-modes.md) for the graphics
and recovery choices. The build does
not run the kernel source contracts. Run them with
`sh ember/check-kernel.sh /absolute/output`. If the selected host compiler
needs an explicit system SDK, set `EMBER_HOST_SYSROOT` to its absolute path
for kernel builds and contract checks. The SDK profile uses `build.host_sysroot`.
A foreign host runs the portable
contracts and reports native contracts as pending; run the full suite on
EmberBSD before deployment. With a base commit, for example
`sh ember/check-kernel.sh /absolute/output "$(git merge-base HEAD origin/main)"`,
only the contracts that the changes can affect run. The
[headless base update](ember/tools/docs/aarch64-base-update.md) builds the fork's
kernel, required board modules and base userland together. Its Pi 5 hardware
receipt is separate from validation of a complete general release image.

The [legacy AArch64 image assembler](ember/image/README.md) documents its
bounded development profile and upstream base-set dependency. It does not
produce a complete current EmberBSD release. Use SDK for release orchestration.

For an AArch64 desktop VM, see the [UTM framebuffer configuration](sys/dev/fdt/docs/utm-framebuffer.md).
It documents the PCI ownership fix, the `viogpu` boot override and the
visible-display regression check.

Cross-build Raspberry Pi 5 UEFI with native host tools on macOS or EmberBSD.
The target compiler must be AArch64 GCC major 16. The host also needs GNU Make,
iASL, DTC, Python 3 and pyelftools. Use `CROSS_COMPILE` to select an explicit
compiler prefix. `EMBER_AARCH64_ELF_TOOLCHAIN` can add a local toolchain on macOS.
The [firmware profile](ember/firmware/README.md) isolates compiler headers and
library searches from the application sysroot. It preserves upstream module
flags, platform defines, and LTO. Source, cache, and toolchain paths must not
contain whitespace.

```sh
bash ember/build-firmware.sh /absolute/cache --rp1-console
```

The eotics firmware source and submodules are pinned. The adaptation patch
order is defined in `ember/firmware/series`. Standard, console, and diagnostic
variants use separate output directories. Radio firmware assets are fetched
according to `ember/boot/image-assets.tsv`, with hash verification and
license preservation; their binaries are not included in the repository.
The firmware receipt records the compiler path, version, machine, identity and
SHA256. That hash is taken once and is the compiler part of the input key;
the builder does not hash the compiler again before publication.
Real GCC16 smoke controls check the bounded freestanding header, ELF, LTO,
and search contract. Neither these controls nor an accepted NetBSD target
identity prove a complete TF-A/EDK2 build or physical firmware acceptance. `--prepare` needs only Git and preserves accepted outputs.

The `ESP32S31` and `ESP32S31W` configurations belong to `sys/arch/riscv/conf`.
The radio configuration requires the matching vendor object.
The optional net80211 WPA2 station path is experimental and has not been
validated on ESP32-S31 hardware; see the
[Wi-Fi driver guide](sys/arch/riscv/espressif/README.wifi.md).
Use the [DevBoards profile](https://github.com/oxtech-ember/EmberBSD-DevBoards/blob/main/boards/esp32-s31/README.md)
for bootloader, flash layout and current hardware limits.

A733 firmware and DT selection requirements belong to the
[DevBoards boot guide](https://github.com/oxtech-ember/EmberBSD-DevBoards/blob/main/boards/a733-zero4/boot.md).
The OS retains the consumed `ember/boot/orangepi-zero4-boot.cmd` script.

Starting a UEFI rebuild removes the previous output for the selected
variant and its receipt before checking tools or sources. An early prerequisite
failure cannot leave the old image available. A failed build, copy, rename or
receipt write removes the selected image and receipt. The build log remains.
The final image appears only after the receipt is ready.
Invalid arguments do not select or invalidate a variant.
The host-side controls run the actual wrapper with
fake Git, compiler and build services: `ruby ember/tools/firmware-contract.rb`.
They do not contact the network, build firmware or access a device.

## Installation identity

For opt-in headless startup collection, see the
[Wi-Fi diagnostic service](ember/etc/rc.d/README.wifi-diag.md).

The [installer branding](usr.sbin/sysinst/docs/installer-branding.md) keeps the x86
BIOS, PXE, UEFI and sysinst screens consistent with EmberBSD.
The colored ASCII mascot follows the project's flame, capsule eyes and smile.
BIOS and UEFI use red, amber, yellow and white text attributes.
Serial console banners use the same mascot in plain ASCII.
Kernel filenames and partition types
retain their NetBSD compatibility names. OS sets select the EmberBSD channel;
that service is not yet published, so use the sets on the installation medium.
Source, ASCII and ISO contracts are separate from boot and installation acceptance.
The product version comes from `EMBER_VERSION` in `share/mk/bsd.own.mk`.
The NetBSD base version remains separate.
The amd64 [text installer](usr.sbin/sysinst/docs/text-installer.md) provides six guided steps,
automatic GPT, binary-set profiles, source checks and a final write confirmation.
Its controller, disk, source and renderer contracts pass with ASan/UBSan.
Booted-image acceptance for this wizard is separate from the earlier installer below.
An amd64 CD image passed UEFI and BIOS boot and a UEFI installation to a disposable VM disk.
The installed system then booted without the CD image. Physical installation is a separate check.

## Deploying to a device

This repository provides OS sources, hardware adaptations, and build tools.
It can serve as a base for devices running different applications.
Applications are installed separately and are not required to build the
kernel or UEFI firmware.

For reproducible builds, pin the fork commit and verify the hashes of the
resulting components. An installation image must contain compatible
kernels, modules, firmware, and EmberBSD userland. A fully validated general
installation image of this fork has not yet been published.

Wi-Fi configuration, SSH keys, tokens, and other credentials are added by
the operator when preparing each device and remain outside Git. Bluetooth
bonds are tied to the controller: when moving to another board, use its
address and its own bonds. Personalized images containing these settings
are not intended for public distribution.

## Upstream and licensing

Upstream is [NetBSD/src](https://github.com/NetBSD/src), the official CVS
mirror. This fork's `main` branch maintains its own history; automatic
mirror updates do not alter already published fork revisions. Upstream
updates are incorporated through separate commits followed by rebuilds
and hardware validation.

NetBSD and third-party licenses remain in the source files. Additional
utilities under `ember/` use the BSD-2-Clause license, except where a file
carries its own license.
