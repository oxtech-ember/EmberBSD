# A733 native image profile

`mkimage -h a733` creates an image with the existing embedded-image mechanism.
It uses vendor boot0 and boot-package files, a native kernel bundle, and an
EmberBSD build's DESTDIR. It does not extract or install a vendor Linux system.

Read the [Zero 3W boot guide](https://github.com/oxtech-ember/EmberBSD-DevBoards/blob/main/boards/a733-zero3w/boot.md)
for board applicability and recovery limits. The profile does not establish
physical boot, Wi-Fi, or recovery support on a new board revision.

## Inputs

- `-S`: this OS source tree, including `ember/boot/orangepi-zero4-boot.cmd`.
- `-D`: one matching EmberBSD DESTDIR. Its `etc/mtree/NetBSD.dist`, `set.base`,
  `set.comp`, and `set.etc` must exist. These are build manifests, not downloaded
  upstream binary sets. Keep the source revision and build provenance with the image.
- `-K`: one matching kernel build directory with `netbsd` (ELF), `netbsd.img`
  (native ARM64 image), and these DTBs:
  `sun60i-a733-orangepi-zero4.dtb`, `sun60i-a733-orangepi-zero4-graphics.dtb`,
  `sun60i-a733-orangepi-zero3w.dtb`, and
  `sun60i-a733-orangepi-zero3w-diagnostic.dtb`.
- `A733_BOOT0` and `A733_BOOT_PACKAGE`: explicit paths to verified vendor files
  for the selected board and memory configuration. Preserve their provenance,
  source-image hash, extracted-file hashes, and redistribution terms outside
  this recipe. Structural validation does not authenticate vendor firmware.
- Use `-c` for a private root overlay outside Git. The [Zero 4 graphics image](#orange-pi-zero-4-image) requires it.
  The kernel directory owns `netbsd` and `boot`. Keep them out of the overlay.

The profile requires a full root filesystem; `-b` is not supported.
It uses `base comp etc` from DESTDIR and does not import another DTB collection.
The script selects the board DTB. Merely including the diagnostic DTB does not
provide an independently verified diagnostic loader entry.

Select the built host tools explicitly. For example, set `TOOL_MAKEFS`,
`TOOL_GPT`, `TOOL_FDISK`, `TOOL_MTREE`, and `TOOL_MKUBOOTIMAGE` to their full
paths in the selected tools directory. `TOOL_MTREE` must support NetBSD `-C`.
Set `HOST_SH` to the selected host shell for DESTDIR's `dev/MAKEDEV`.

```sh
A733_BOOT0="$assets/boot0.bin" A733_BOOT_PACKAGE="$assets/boot-package.bin" \
    "$HOST_SH" "$src/distrib/utils/embedded/mkimage" \
    -h a733 -S "$src" -D "$destdir" -K "$kernel" \
    -c "$private_overlay" "$output/a733.img"
```

The variables in this example are explicit external paths. No personal network
settings, SSH keys, firmware binaries, or completed images belong in this tree.
New and rebuilt images use mode `0600`. After validating all inputs, the profile
sets an existing regular output to that mode before writing it. Invalid inputs
preserve its bytes and mode. Output symbolic links are rejected before `chmod`.

## Layout and validation

The image uses 512-byte sectors, GPT with 16 entries, and a hybrid MBR.
The first MBR partition exposes FAT32 to the vendor loader.

| Region | Byte offset | Size |
| --- | ---: | --- |
| Primary GPT header and entries | 512 | 2560 |
| boot0 | 8192 | Header length |
| boot-package | 16793600 | Header length |
| FAT32 | 33554432 | 268435456 |
| FFS, label `netbsd-root` | 301989888 | Remaining image space |

Before writing the image, the profile checks required manifests and kernel files,
kernel/DTB signatures, vendor signatures, and little-endian vendor lengths.
Each vendor length must equal its file size and be a positive multiple of 512.
The ranges must not overlap GPT, each other, or FAT. The profile rejects a
device-node output; it builds an ordinary image file.

`populate` wraps the existing boot script with `mkubootimage` and fills FAT.
The optional `finalize_image` hook writes vendor data after GPT and hybrid MBR
creation, before compression. Other profiles use an empty default hook.

Only A733 opts into the root overlay helper. Existing profiles retain their
`-c` behavior. `makefs -r` receives the overlay last, so its file contents win.
The helper appends normalized mtree entries after the set manifests. Those
entries keep file and directory modes but assign `root:wheel`, never host users.
It omits the overlay's `.` entry, so a private overlay directory does not change
the image root's mode. A `0700` `.ssh` and `0600` `authorized_keys` stay private.
The helper does not print file contents. Its temporary metadata is removed by
the existing `mkimage` cleanup trap.

## Checks and limits

```sh
ruby distrib/utils/embedded/a733-test.rb --mock-mtree
ruby distrib/utils/embedded/a733-test.rb --mtree "$tools/nbmtree" \
    --mkubootimage "$tools/nbmkubootimage" \
    --update-python "$HOST_PREFIX/bin/python3.15" \
    --boot0 "$assets/boot0.bin" --boot-package "$assets/boot-package.bin"
```

The check runs the real profile and `mkimage`, real blob writes, and image-tool
test doubles for filesystem and partition tools. With `--mkubootimage` it
verifies the real boot script payload and its CRC. It checks layout arguments, header lengths, failure before writes,
kernel/DTB placement, and the finalizer's ordering. It uses temporary fixtures,
not a physical card. `--mtree` also checks real mtree duplicate-entry precedence
for `rc.conf`, `sshd_config`, and private SSH modes. `--mock-mtree` checks only
the helper's contract when NetBSD host tools are not yet available.

The source supports final-entry replacement in `usr.sbin/mtree/spec.c`;
`usr.sbin/makefs/makefs.c` merges directories before applying that specification.
These source and fixture checks do not prove filesystem generation or boot.
Before writing a card, use real host tools to build and inspect GPT/MBR, compare
both vendor ranges, inspect FAT files, check FAT in preen mode, and verify FFS
contents and ownership. Then verify the board identity and perform a separate
physical startup check.

Use the [bounded FFS1 reader](README.ffs1-check.md) to compare small configuration
files and private-key permissions with explicit local expectations. It reads
the completed image without mounting it and does not print file contents.
Its real `nbmakefs` fixtures cover metadata, bytes, and malformed-input refusal.
It is not a filesystem integrity check or physical startup acceptance.

## Orange Pi Zero 4 image

Use `-h orangepi-zero4` for a new Zero 4 card. Pass the output directory
of the universal AArch64 kernel, `sh ember/build-kernel.sh /absolute/output EMBER64`,
via `-K`.
The board takes `netbsd-EMBER64`, `netbsd-EMBER64.img` and the A733 device
trees, including `sun60i-a733-orangepi-zero4-graphics.dtb`, from that directory. It installs the ELF
as `/netbsd` and the raw image as `/boot/netbsd.img`. The vendor inputs and
layout are those of the family profile, including boot0 at byte 8192.
Supply the firmware in the root overlay selected by `-c`.
Use the unmodified files from the [PowerVR firmware package](https://github.com/oxtech-ember/EmberBSD-Ports/blob/main/profiles/common-graphics/cross/powervr-firmware.md).
Set `pkg` to its extracted prefix. Check the package license for the target.

```sh
install -d "${private_overlay:?}/libdata/firmware/powervr"
for file in rogue_36.56.104.183_v1.fw LICENSE.powervr; do
    install -m 0444 "${pkg:?}/libdata/firmware/powervr/$file" "$private_overlay/libdata/firmware/powervr/"
done
```

The image requires both files before it can replace the output.
The GPU needs the file before userland mounts other filesystems.
For a Zero 4 without graphics, select the standard `a733` profile and its kernel names.

The Zero 4 image enables load-based CPU frequency control in
[powerd(8)](../../../usr.sbin/powerd/powerd.8).
For an existing system, update the kernel and base together.
Set `powerd=YES` and add `-f` to `powerd_flags` in `/etc/rc.conf`.
Restart `powerd`. Check each domain with `sysctl machdep.cpufreq`.
Remove `-f` and restart the service to resume manual frequency control.

The generated `boot.scr` sets `ember_boot_mode=graphics` before the
shared selector. The selector verifies Zero 4 identity before it loads
the graphics DTB. This board enables native HDMI and on-demand NPU
preparation with matching kernel and firmware. It includes one boot
script. It stages the A733 device trees, including the diagnostic tree,
like the Zero 3W image. Keep a separate verified recovery card. The family
A733 and Zero 3W images keep their kernel names, mode and layout.

To enable OS updates, pass `-U ember/image/os-profiles/a733.json` to mkimage.
The A733 description names the group profile, the supported models, the kernel tag and the trees.
Put the four modules under `modules/` in the same kernel directory.
Use the [common image procedure](../../../ember/tools/docs/automatic-system-update.md#build-an-image-with-automatic-updates) for the native release, original configuration baseline and optional health check.
The two-slot loader runs the same boot script with the graphics mode, so both slots start the graphics tree and the `EMBER64` kernel.
The generated `boot.scr` remains the recovery entry for slot A.

## Zero 3W two-slot image

Select `-h orangepi-zero3w` for the Zero 3W microSD layout. Its boot0 starts at 128 KiB.
The family image `-h a733` retains its 8 KiB boot0 offset.
Use the normal board boot bundle, with the two normal DTBs and the four modules under `modules/` in the selected kernel directory.

To enable OS updates, pass `-U ember/image/os-profiles/a733.json` to mkimage.
The A733 description names the group profile, the supported models, the kernel tag and the trees.
A two-slot image of either A733 board stages the group's trees, so one signed release serves both boards.
Use the [common image procedure](../../../ember/tools/docs/automatic-system-update.md#build-an-image-with-automatic-updates) for the native release, original configuration baseline and optional health check.

### Enable an already provisioned card

For an installed card, identify the running generation before using the [U-Boot and FFS procedure](../../../ember/tools/docs/uboot-ffs-slots.md).
The same adapter can repair its selector on the confirmed initial root.
