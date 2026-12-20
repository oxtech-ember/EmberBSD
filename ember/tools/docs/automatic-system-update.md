# Automatic updates on a system with two boot slots

The native [base service](../../../usr.sbin/ember-update/README.md) selects a signed release for the installed hardware and ABI profile.
It can prepare OS and package updates in the same inactive root.
A two-slot profile needs independent bootable roots, one-time selection and a reset provider that survives kernel entry.

The installed profile can specify one model as a nonempty string in `model`.
For a hardware group, use a nonempty array of nonempty strings.
`ember-os-slot` requires an exact match with `hw.model` and rejects an array with any invalid entry.

## Build an image with automatic updates

Select the board with `-h` and pass its trusted update profile with `-U`.
For image provisioning, supply `model` as an array even for one board model.
One update profile describes one hardware group: its profile id, the list of supported models, the kernel tag and the trees of every board in the group.
Use a matching signed release for the kernel, modules, base, etc and optional comp sets.
Use the original etc archive and its authenticated SHA-256 to initialize the three-way merge.
Provide a site overlay with `-c` if required for networking, supported firmware or local services.

```sh
export OS_UPDATE_PYTHON="$HOST_PREFIX/bin/python3.15"
export OS_UPDATE_OS_COMMIT="$OS_COMMIT"
export OS_UPDATE_ETC="$SIGNED_ETC_ARCHIVE"
export OS_UPDATE_ETC_SHA256="$SIGNED_ETC_SHA256"
export OS_UPDATE_RELEASE="$VERIFIED_GENERATION/update.json"
export OS_UPDATE_RELEASE_SHA256="$SIGNED_DESCRIPTOR_SHA256"
sh "$OS_SOURCE/distrib/utils/embedded/mkimage" -h "$BOARD" -U "$UPDATE_PROFILE" \
    -S "$OS_SOURCE" -D "$DESTDIR" -K "$KERNEL_DIRECTORY" "$IMAGE"
```

When `mkimage` generates `fstab` from sets, it uses `-m` by default, with or without `-U`.
Select `-M` to keep runtime files and logs on disk.
Use `-M` if an overlay sets the early mount policy or supplies its own `fstab`.
The update profile always owns `fstab` with `-U`.
A prepared root (`-F`) supplies its own mount policy. Existing installations keep their settings.
In the default mode, `/var/run` uses a small tmpfs. Log and chroot directories use union mounts.
Mailboxes and Postfix queues stay on disk in both modes.
New files in tmpfs disappear at restart.
`syslogd` can still append to an existing `/var/log/messages` on FFS.
Keep `/var/tmp` on the active FFS root for slot preparation.

The host checks the profile, machine code in the release and target programs, module list and configuration baseline.
The image includes its hardware profile, local health check, release anchor and initial slot markers.
Use the verified `update.json`, kernel, modules and input sets from a single SDK `fetch-os-update` directory.
Each archive must match the artifact ID for its role in that descriptor.
Take the descriptor SHA-256 and the etc archive SHA-256 from their records in the authenticated release.
The image retains the descriptor bytes so the client recognizes the installed generation on its first check.
For an initial build before the profile has a published release, omit both descriptor inputs to start at generation zero.
Set `OS_UPDATE_HEALTH` to install a site-specific executable check.
Use a probe that can pass locally after a successful trial, including when S3 is unavailable.

## Image configuration

Set `ember_update=YES` in `/etc/rc.conf`. Update images also enable TLS certificate initialization.
Choose the release channel, package and OS policy and reboot window in that file.
An explicit `ask` policy leaves a ready slot for the next authorized restart.
Use `ember-update status` before restart and `ember-update history` after it.
The installer holds OS upgrades for a locally installed custom kernel.
[Policy and public state](../../../usr.sbin/ember-update/README.md)

## Loader and installer interface

The controller verifies a plan and delegates FFS preparation to `ember-install-slot`.
This program takes a snapshot, prepares the inactive root, merges defaults, applies packages, validates the result and records a receipt.
The U-Boot adapter writes firmware files directly to the inactive slot. A retry replaces any partial file. The boot volume needs space for both installed kernels.
A package-only selection follows the same slot transaction. Each slot has its own package database.
The adapter supplies `status`, `arm`, `cancel` and `confirm`. Its boot protocol reports the actual running root and trial identity.
U-Boot reads the one-shot markers on FAT. EFI reads the selected menu and consumes its marker on the ESP.
Only an image with a qualified reset provider can arm an unattended trial.
An EFI profile with the provider [`none`](../../../distrib/utils/embedded/README.efiboot.md#trials-without-a-hardware-reset) has no timer.
A person must restart a trial that hangs. The automatic service therefore does not install an OS update with that profile.
An explicit update can still arm a trial.
[Command and receipt contracts](../../../usr.sbin/ember-update/README.md) · [U-Boot adapter](uboot-ffs-slots.md)

## Build the MSI boot set

Use a clean, full OS checkout of the release commit and the selected SDK environment.
Choose an unused absolute build directory under an existing parent.
The builder uses fresh objects for the kernel and all modules in the MSI profile.

```sh
EMBER_KERNEL_TARGET=amd64 EMBER_KERNEL_BOOT_SET=msi-vector-17hx-amd64 \
    sh ember/build-kernel.sh "$BUILD_OUTPUT" MSI_VECTOR_17HX_HZ1000
"$EMBER_HOST_PREFIX/bin/python3.15" -B ember/tools/boot-set.py \
    "$BUILD_OUTPUT/boot-set" "$(git rev-parse HEAD)"
```

The `boot-set` directory contains `boot.tar.xz` and `receipt.json`.
Keep the receipt with the producer output and verify the archive again before preparing the release.
Use the archive as the `boot` role with the qualified OS sets and EFI loader for the same source commit.
The receipt records local build results. The SDK release process authenticates the descriptor and its dependencies.
The MSI kernel omits the internal PCIe card reader. The generic Arrow Lake
kernel configurations are available for their existing uses.
An older installed MSI profile expects the previous kernel tag. Prepare the
new profile and matching kernel together on the alternate root from a verified
recovery system. Keep the confirmed root available for rollback. Verify the
trial and rollback before enabling ordinary updates with the new profile.

## Earlier releases

Already installed G4 images use the service and receipts shipped with that generation.
Use the [G4 service procedure](https://github.com/oxtech-ember/EmberBSD/blob/c3bed3cee44/ember/tools/docs/automatic-system-update.md) for recovery of that installation.
