<!-- Origin: EmberBSD A133 update slots, AI-assisted. -->
# YS-M33 A133 update slots

`ember-update` can use two FFS roots on the YS-M33 tablet.
Host tests check the parts. No tablet has run them yet.

## Parts

| File | Task |
| --- | --- |
| `ember/image/os-profiles/a133-ys-m33.json` | Group description for `ember-update`, adapter `uboot-ffs`. |
| `ember/boot/a133-slots.cmd` | Slot selector for the vendor U-Boot 2018.05. |
| `ember/tools/a133-slot-header.py` | Android v2 header that `bootm` reads. |
| `ember/boot/test-a133-slots.py` | Selector test with a model of the U-Boot parser. |
| `ember/boot/a133-private-video.rc` | Sets mode 0600 on `/dev/video*` at each start. The image profile installs it. |

Root A is the GPT partition `UDISK`. Root B is `ember-root-b`.
The FAT partition `EFI` keeps the selector, the markers and both kernels.
The U-Boot environment needs one change: it runs the selector before
`boot_normal`. The factory boot path stays as the fallback.

## Selector rules

The vendor U-Boot parser is not `hush`. Keep these rules in the selector.

- `source` stops after the first line that fails. A false test is a failure.
  Thus each line only sets a variable, and the last line runs them.
- A comment line is an unknown command. `provision-ffs-image.py` removes the
  comment lines before it makes the script image.
- `setenv` without a value fails for a missing variable.
- `run` takes variable names only. A variable holds `reset`.

The board started slot B with this selector from the FAT partition. The trial
path and the boot limit passed on the board on 23 December 2026. For the
limit, one panic, one hang and one more panic in a row ended in the factory
boot.

## Trial boot

The selector uses up the request before it loads the trial kernel.
It arms the SoC watchdog for a system reset. Then it sets
`/chosen/emberbsd,trial-watchdog`. The `sunxiwdt` driver keeps that timer.
`ember-update confirm` records the good slot and stops the timer.
A reset without a confirmation starts the old slot.

## Boot limit

`attempts.dat` on the FAT partition turns on a limit for the good slot.
The selector adds one before each boot and arms the watchdog as for a trial.
When the product is on screen,
`ember/boot/a133-boot-health.rc` stops the boot timer and writes `0`.
It does this only when `ember-os-slot status` names the running slot as the
confirmed slot. During a trial the timer and the count stay as they are:

```sh
wdogctl -d && wdogctl -k -p 16 sunxiwdt0
printf 0 > /boot/attempts.dat
```

Enable it in `rc.conf`, and name the line that the product writes when its
screen is ready:

```sh
a133_boot_health=YES
a133_boot_health_log=/var/log/product.log
a133_boot_health_pattern='first frame'
```

The kernel keeps the timer for 120 seconds. A hang or a panic therefore
restarts the board. After three boots that nothing cleared, the selector
starts the backup slot when it differs, or else it returns to the factory
boot. The count goes on during the fallback. Each fourth boot tries the good
slot once more, with the watchdog armed. A confirmed boot writes `0`, and the
tablet stays on that slot. Three power losses before the health check also
count. An installation without the file has no limit and no watchdog.

## Kernel

The tablet uses two kernels:

| Configuration | Task |
| --- | --- |
| `EMBER64_A133` | The normal kernel: screen, GPU, touch, keys, sound and Wi-Fi. |
| `EMBER64_A133_DEBUG` | The same devices with `DIAGNOSTIC`, `DEBUG` and `LOCKDEBUG`. |

```sh
ember/build-kernel.sh OUTPUT EMBER64_A133
```

`EMBER64` holds the drivers of the tablet. `EMBER64_A133` adds only the
panel splash, `HZ=1000`, the early console and the
[WLAN warm policy](../../../../sys/arch/arm/sunxi/docs/a133-wlan-warm.md).
Without that policy Wi-Fi does not start. The GPU and Wi-Fi paths are still
experimental.

The group description `a133-ys-m33` names `EMBER64_A133`.

## Update boot set

A release builds the boot set of the tablet from a clean checkout:

```sh
EMBER_KERNEL_BOOT_SET=a133-ys-m33 ember/build-kernel.sh OUTPUT EMBER64_A133
```

`OUTPUT/boot-set/boot.tar.xz` holds `netbsd` and `netbsd.img`. The installer
puts `netbsd` into the new root and `netbsd.img` on the FAT partition.

The set does not carry the debug kernel, because the selector has no menu.
To try it, copy its `netbsd.img` over the image of the inactive slot and start
a trial.

A tablet with another profile name ignores this group. Change its
`/etc/ember-update-profile.json` and receipt only after the hardware trial of
the selector.

## Limits

Each root keeps its own settings. A return to the old slot also returns
Wi-Fi settings, keys and application credentials to their older state.
