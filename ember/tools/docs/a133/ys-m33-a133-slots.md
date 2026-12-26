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
The vendor GPT gives `UDISK` the Microsoft basic data type, so NetBSD calls it
NTFS. The slot tool accepts that type on a U-Boot board. It holds FFS.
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
When the product is on screen, `ember/boot/a133-boot-health.rc` replaces the
boot timer with a timer that it feeds itself. It does this only when
`ember-os-slot status` names the running slot as the confirmed slot. During a
trial the timer and the count stay as they are, and the script waits. After
`ember-os-slot confirm` it arms the watchdog.

If `ember-os-slot status` fails, the script writes the reason to the system log
once. The boot timer then restarts the board.

Enable it in `rc.conf`, and name the line that the product writes when its
screen is ready:

```sh
a133_boot_health=YES
a133_boot_health_log=/var/log/product.log
a133_boot_health_pattern='first frame'
```

The kernel keeps the boot timer for 120 seconds. A hang or a panic in that time
therefore restarts the board. After three boots that nothing cleared, the
selector starts the backup slot when it differs, or else it returns to the
factory boot. The count goes on during the fallback. Each fourth boot tries the
good slot once more, with the watchdog armed. Three power losses before the
count is cleared also count. An installation without the file has no limit and
no watchdog.

A confirmation writes the same slot to `osgood.dat` and `osback.dat`. A
confirmed slot that does not come up therefore leads to the factory boot. The
other slot does not start by itself. Only a failed trial returns to the other
slot, after one attempt.

## System watchdog

The watchdog stays armed while the tablet runs. The script feeds it every four
seconds, and only while the system works:

- it can start a process;
- it can write to the root file system;
- the GPU reports a live DRM device;
- the heartbeat file of the product changes, when `a133_boot_health_alive`
  names one. The product removes the file when it stops on purpose.

A system that cannot start a process resets after 16 seconds. A failed or hung
check resets it after about 100 seconds, and a heartbeat that stops after about
four minutes. A timer that the kernel feeds does not do that, because the kernel
can run while no process does.

The script writes `0` to `attempts.dat` after ten minutes without a fault. A
clean reboot also writes it, after one minute without a fault. A reset before
that counts against the slot. Faults that start later restart the board, but
they do not change the slot.

A command that disarms the timer does not stop the watchdog. The script arms the
timer again within four seconds. Use `stop` for that purpose.

While the slot is not confirmed, `stop` leaves the boot timer armed, so a failed
trial still resets. `ember/boot/test-a133-boot-health.sh` checks the script with
stub tools.

Stop the service before long work that can stall the disk, and before a change
to single-user mode:

```sh
/etc/rc.d/a133_boot_health stop
/etc/rc.d/a133_boot_health start
```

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

`OUTPUT/boot-set/boot.tar.xz` holds `netbsd`, `netbsd.img` and the `rc.d`
scripts of the profile. The installer puts `netbsd` into the new root and
`netbsd.img` on the FAT partition. It writes the scripts into `/etc/rc.d` of
the new root. An `ember-update` without this function ignores them.

The set does not carry the debug kernel, because the selector has no menu.
To try it, copy its `netbsd.img` over the image of the inactive slot and start
a trial.

A tablet with another profile name ignores this group. Change its
`/etc/ember-update-profile.json` and receipt only after the hardware trial of
the selector.

## Limits

Each root keeps its own settings. A return to the old slot also returns
Wi-Fi settings, keys and application credentials to their older state.
