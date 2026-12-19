# EFI system update images

An EFI update image has an EFI System Partition (ESP) and two FFS root
partitions on the same GPT disk. Each FFS contains its own ELF `/netbsd` and
matching kernel modules. The EFI loader stays on the ESP when the installer
updates an inactive root. It runs on AArch64 and x86-64.

The common image producer installs the fallback loader from the selected
boot set. AArch64 uses `EFI/BOOT/bootaa64.efi`. X86-64 uses
`EFI/BOOT/bootx64.efi`. The loader opens `EFI/EmberBSD` on the exact
volume that loaded it. An ordinary installation without either confirmed
marker keeps its normal boot configuration.

## One trial boot

The boot adapter and efiboot share the confirmed markers `osgood.dat` and
`osback.dat`. The next slot occupies one byte in `osnext.dat`. The loader
must replace that byte with `-`, flush it and read it back before a trial.
It reads `boot-a.cfg` or `boot-b.cfg` from the same ESP. In these menus,
`bootpartb:netbsd` and `bootpartc:netbsd` select partitions 2 and 3 on that
disk. Disk enumeration can change when a user connects another drive.

The volatile EFI variable `EmberBootSlot` contains the slot letter followed
by `T` for a trial or `C` for a confirmed boot. The adapter checks this
receipt against the mounted root. The installed service confirms the OS
after its health check. EFI `BootNext` selects a firmware boot entry for
one boot on implementations with persistent variable storage. This can
start an EFI loader. Slot selection and OS confirmation still use the ESP
and the installed service.

UEFI disables its boot services watchdog at `ExitBootServices`. Autonomous
trials need an independent reset provider with a kernel handoff. The CM5
profile selects `bcm2712-pm`. The loader checks its DMI binding and reports
the provider through the volatile `EmberBootReset` variable. After successful
exit from boot services it starts the BCM2712 PM timer for 15 seconds. The
kernel checks the running timer and takes responsibility for a bounded
startup interval. A missing capability prevents the installed client from
preparing and arming a new root. A VM can use the isolated firmware test
below to exercise one-shot selection.

On x86-64, the `amd-fch` provider supports the AMD Family 17h Model 18h B1
FCH with KERNCZ SMBus revision 0x61. Select `amdfchwdt0` as the kernel
watchdog. The loader checks the PCI memory windows, firmware memory map,
watchdog clock and register decoding before it advertises this provider.
It arms a 60-second hardware reset after leaving EFI boot services. It
passes a typed boot record to the kernel only for an armed trial. The
kernel checks the running counter before it starts bounded tickling.
The profile requires the watchdog driver in its boot kernel. On confirmed
boots, the loader restores the original decoder setting after discovery.

The `intel-tco` provider supports the Intel TCO timer of the 700 series PCH
with SMBus function `8086:7a23`. It also supports ICH9, which QEMU `q35`
emulates. Select `tco0` as the kernel watchdog. The loader checks the TCO
I/O ports against all I/O ranges on PCI bus 0. It refuses a timer that the
firmware runs. It also refuses a system on which software cannot clear
`NO_REBOOT`.

A started timer does not always count. The loader starts it with the reset
disabled and takes it only after the counter steps down. Some PCH firmware
disables the ACPI PM timer, which also stops the TCO. On the 700 series the
loader then enables the PM timer in the PMC. It restores the register when the
counter still stands. It writes there only when the ACPI `LPIT` table places a
residency counter at the default `PWRMBASE`. The PM timer then stays enabled,
which can change S0ix residency. On one HP laptop the counter ran after the
bit was cleared. The loader path and the reset are not yet verified on
hardware.

After leaving EFI boot services, the loader arms the timer. The hardware
resets the system on the second timeout, after 60 seconds. The kernel adopts
the running timer and tickles it for a bounded startup interval. The loader
does not change `SMI_EN`. The firmware SMI handler receives the first
timeout. Make sure on each hardware model that an unconfirmed trial resets.

### Trials without a hardware reset

The provider `none` permits trial boots on a system that has no usable reset
hardware. No timer runs. The loader consumes the trial marker before it starts
the slot. A reboot, a restart after a panic or the power button therefore
selects the confirmed slot. A trial that hangs stays in that state until a
person restarts the machine. Do not use this provider for a system that nobody
can reach. Every EFI loader accepts this provider. `ember-update` does not
install an OS update automatically with this provider.

A panic restarts the machine only with `ddb.onpanic=0`. Set this value early
in the slot. A panic before that point can stop in the kernel debugger.

The client does not open a watchdog for this provider. It confirms a trial
only when the loader recorded `none` for the current boot.

### Recovery after failed boots

A profile may name a recovery partition in `recovery` (x86-64 only). The image
producer then writes `recovery.cfg` and `attempts.dat` to the ESP. The loader
adds one to the count before each boot of the confirmed slot. A pending trial
is not counted. `ember-update booted` clears the count when the local health
check passes, and a confirmation clears it too. After three boots that were not
cleared, the loader starts the recovery menu. It stays there until a person or
a tool writes `0` to `attempts.dat`. A kernel that the loader cannot read also
counts, because the loader restarts the machine. If the loader cannot read the
recovery kernel, it writes `0` and restarts, so the slot gets new attempts.

An installation without `attempts.dat` or `recovery.cfg` has no boot limit. An
OS update does not add these files. The installer of the recovery partition
must add them. Three power losses before the health check passes also start
recovery.

The counter needs a restart to act. A panic restarts the machine only with
`ddb.onpanic=0`. `sysctl.conf` applies too late for an early panic, so build
the kernel with `options DDB_ONPANIC=0`, as amd64 `GENERIC` does. A hang needs a hardware reset or a
person. A fault that starts after the health check passes is not counted.

### Software watchdog without a hardware reset

`software_watchdog` in the profile arms `swwdog0` in the slot image, with a
period from 30 to 600 seconds. It is valid only with provider `none`, because
sysmon arms one timer. `wdogctl -x` starts early in the boot and tickles the
timer. The timer restarts the machine when userland stops. It does not help
when the kernel or all processors stop. `heartbeat(9)` covers a stopped
processor. A drop to single-user mode also stops the tickler; run `wdogctl -d`
first.

Only a qualification loader built with `EFIBOOT_SLOT_TEST=yes` recognizes
test markers. Build it in a separate object directory. A test ESP can contain `EFI/EmberBSD/manual-test` with exactly
one byte, `1`. The test must have no `osplan.dat`. This permits explicit
VM trials without a reset provider. The factory image and the installed
updater do not create this file.

## Raspberry Pi Compute Module 5

Use the [CM5 update profile](../../../ember/image/os-profiles/bcm2712-cm5.json)
with `mkimage -h bcm2712-cm5 -U profile.json`. Supply the release root,
signed boot contents, initial etc archive, hash and OS commit as required
by the [image producer](mkimage). The kernel directory needs the ELF
`netbsd`, its `modules/` directory and the slot-aware `bootaa64.efi`.
Set `CM5_UEFI` to a verified CM5 `RPI_EFI.fd` file. Set
`CM5_FIRMWARE_DTB` to its matching `bcm2712-rpi-5-b.dtb`. The producer
installs the Raspberry Pi boot files and their license from the OS source.
See the [firmware build guide](../../../ember/firmware/README.md) for the
firmware input. Supply the site's network configuration through its image
overlay.

Run the [firmware selection test](../../../ember/tests/efiboot-slots-vm.py)
with `--arch`, `--loader`, `--test-loader`, `--code` and `--vars`. It uses QEMU, EDK2 and
mtools. Each run creates a private FAT image and a fresh copy of the variable
store. AArch64 and x86-64 firmware selection are separate from hardware reset
qualification for each board.
