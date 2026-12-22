<!-- Origin: EmberBSD A133 update slots, AI-assisted. -->
# YS-M33 A133 update slots

`ember-update` can use two FFS roots on the YS-M33 tablet.
Host tests check the parts. No tablet has run them yet.

## Parts

| File | Task |
| --- | --- |
| `ember/image/os-profiles/a133.json` | Group description for `ember-update`, adapter `uboot-ffs`. |
| `ember/boot/a133-slots.cmd` | Slot selector for the vendor U-Boot 2018.05. |
| `ember/tools/a133-slot-header.py` | Android v2 header that `bootm` reads. |
| `ember/boot/test-a133-slots.py` | Selector test with a model of the U-Boot parser. |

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
path ran on the board only with `echo` in place of the writes, the watchdog,
`reset`, and `bootm`.

## Trial boot

The selector uses up the request before it loads the trial kernel.
It arms the SoC watchdog for a system reset. Then it sets
`/chosen/emberbsd,trial-watchdog`. The `sunxiwdt` driver keeps that timer.
`ember-update confirm` records the good slot and stops the timer.
A reset without a confirmation starts the old slot.

## Kernel

The group description expects the `EMBER64` kernel.
`EMBER64` does not enable Wi-Fi or the GPU of this tablet.
These paths are still experimental. A test of them uses a local configuration,
as [Modify a kernel](../../../development/kernel.md#modify-a-kernel) says:

```
include		"arch/evbarm/conf/EMBER64"
options 	A133_YS_M33_WLAN_WARM
options 	SUNXI_A133_GPU_FDT
options 	PVR_GE8300_EXPERIMENTAL
options 	PVR_GE8300_DRM
sun50ippu*	at fdt?
sun50ia133gpu*	at fdt?
sun50ia133drm*	at fdt?
```

The test then needs a copy of the group description with the name of that
configuration in `kernel`.

## Limits

Each root keeps its own settings. A return to the old slot also returns
Wi-Fi settings, keys and application credentials to their older state.
