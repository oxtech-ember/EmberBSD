<!-- Origin: EmberBSD A133 image, AI-assisted. -->
# YS-M33 A133 image

This page gives the image of the tablet and the steps that stay outside it.

## Inputs

| Input | Source |
| --- | --- |
| Sets `base`, `comp`, `etc` | A release build of EmberBSD. |
| `netbsd`, `netbsd.img` | `EMBER_KERNEL_BOOT_SET=a133-ys-m33 ember/build-kernel.sh OUTPUT EMBER64_A133` |
| `a133-boot.hdr` | Header that `ember/tools/a133-slot-header.py` makes. |
| Package overlay | Binary packages under `usr/pkg` of an empty directory. |

The package list must hold the GPU firmware, Wi-Fi firmware, fonts and the
packages of the application. Run the package install scripts. If your client
runs none, copy `usr/pkg/share/examples/fontconfig` to
`usr/pkg/etc/fontconfig` in the overlay. The image build checks this.

## Build

`distrib/utils/embedded/conf/a133.conf` holds the image. The group description
`ember/image/os-profiles/a133-ys-m33.json` installs the boot selector and these
`rc.d` scripts:

| Script | Task |
| --- | --- |
| `a133_boot_health` | Watchdog of the running system. Off until `rc.conf` enables it. |
| `a133_gpu` | Loads the GPU firmware and attaches DRM. |
| `a133_private_video` | Restricts the camera nodes. |
| `rtwsdio_ready` | Waits for the SDIO Wi-Fi interface. |
| `rtwsdio_keyed` | Waits for the WPA keys before DHCP. |

The update boot set carries the same scripts. An update replaces them in the
new root, so a fix reaches an installed tablet. `rc.conf` stays as it is.

The image records `wpa_supplicant` in `/var/log/wpa_supplicant.log`, mode 0600.
Look there for the time and the reason of a lost link. The file holds network
names. It can also hold a broken line of the configuration with its key, so do
not copy it to an open place. These messages do not go to
`/var/log/messages`. An installed tablet keeps its old `rc.conf` and
`syslog.conf`, so it records nothing until you change them.

The image mounts the root without `log`. With `log`, a power cut can lose a
file after a successful `fsync(2)`. If a tablet has `log` on the root line of
`fstab`, remove it.

`SETS` holds the set archives of the release build. `DESTDIR` is its installed
tree. `COMMIT` is the full commit of that build. `OVERLAY` holds the packages.
Run these commands on EmberBSD from a full source tree. Set `TOOL_GPT` and
`TOOL_MAKEFS` to `nbgpt` and `nbmakefs` of the build's host tools first. The
system `gpt` rejects the arguments of `mkimage`:

```sh
EMBER_KERNEL_BOOT_SET=a133-ys-m33 ember/build-kernel.sh OUTPUT EMBER64_A133
mkdir KERNEL
tar -xf OUTPUT/boot-set/boot.tar.xz -C KERNEL
python3 ember/tools/a133-slot-header.py KERNEL/a133-boot.hdr
env OS_UPDATE_PYTHON=/usr/pkg/bin/python3.15 \
    OS_UPDATE_ETC=SETS/etc.tar.xz \
    OS_UPDATE_ETC_SHA256="$(cksum -n -a sha256 SETS/etc.tar.xz | cut -d' ' -f1)" \
    OS_UPDATE_OS_COMMIT=COMMIT \
    distrib/utils/embedded/mkimage -h a133 \
    -U ember/image/os-profiles/a133-ys-m33.json \
    -K KERNEL -S "$PWD" -D DESTDIR -c OVERLAY a133.img
ember/tools/a133-full-slot.sh a133.img root-b.img SIZE ember-root-b
```

`SIZE` is the size of the target partition in bytes.

## Slots

`a133.img` holds slot A: the root `UDISK`, the kernel `netbsd.img` and the
marker A. A tablet that keeps another system on `UDISK` takes slot B instead:

1. Write `root-b.img` to the partition `ember-root-b`.
2. Copy `netbsd.img` to `os-b/netbsd.img` on the FAT partition.
3. Write `B` to `osgood.dat`, or to `osnext.dat` for one trial boot.

The marker files hold one byte. See [update slots](ys-m33-a133-slots.md).

## Steps that stay outside the image

Do these steps for each tablet. Keep the values out of Git.

1. Write the root and the FAT files. Keep the vendor partitions.
2. Set the factory device tree on the FAT partition as `vendor.dtb`.
3. Write `/etc/wpa_supplicant.conf`, mode 0600.
4. Keep or make the SSH host keys. Write `/root/.ssh/authorized_keys`.
5. Install the application and its settings. Enable its service in `rc.conf`.
6. Enable `a133_boot_health` with the log and the line that show a ready
   screen. Write `0` to `attempts.dat` on the FAT partition. Without that file
   there is no boot limit and no watchdog. See
   [boot limit](ys-m33-a133-slots.md#boot-limit).
7. Change the U-Boot environment so that it runs the selector. Get an
   approval for each tablet first.
