# amd64 recovery root

A recovery root is a small third root file system. The boot loader selects it
when neither system slot comes up. It starts the network and `sshd` without a
console. From it you can read the other disks, save a crash dump and install a
slot again.

The image is one FFS file system for one GPT partition. It is not a disk image.
This page does not change the boot loader and does not partition a disk.

## Scope

The producer supports x86-64. The first profile is for the HP OMEN laptop.
The `msi-vector-17hx-amd64` profile is for the MSI Vector 17 HX laptop.
Its image has 512 MiB and keeps a small crash reserve.

## Contents

| Part | Source |
|---|---|
| `/netbsd` | Accepted kernel with DDB, dumps and a symbol table |
| Userland | `base`, `etc`, `modules` and `rescue` release sets |
| Wi-Fi | Module and firmware that the profile names |
| Access | Developer public keys, one host key for each device |

The content is about 330 MiB. Set `size_mib` to the size of the recovery partition.
The HP OMEN and MSI profiles use 512 MiB.
The free space holds crash dumps. `/var/crash/minfree` keeps a reserve.

The profile is in `recovery-profiles/`. It names the GPT label of the root, the
host name, the sets and the network interfaces. The default label is
`ember-recovery`.

Each GPT label must be unique on all disks. The kernel does not make a wedge for
a label that is already in use.

## Behaviour

- The root check uses `fsck -y`. It does not stop at a single-user shell.
- `ddb.onpanic` is 0 from the first kernel instruction. The producer changes the
  `db_onpanic` word in the kernel copy. `receipt.json` records both hashes.
- The wired interface and Wi-Fi use DHCP. `mdnsd` announces the host name.
- `sshd` accepts public keys only.
- The dump device is the swap partition on the disk of the recovery root. The
  partition type selects it, not the label. With no such partition or with more
  than one, the dump stays untouched and `/etc/motd` has a warning.
- Recovery does not swap, so a dump stays on the disk after `savecore` copied
  it.
- Only the recovery root is mounted. Mount other disks by hand.

## Private inputs

Keep all of these outside the source tree. The image contains them, so the
image is private too. Do not publish it.

- Public keys of the developers, without options.
- `wpa_supplicant.conf`, only for a device that is permitted to have it.
- A directory for the host key. The producer makes the key once and keeps it.

The password of the console `root` account is empty, as in the base sets.

## Build

Run as root on EmberBSD:

```sh
python3 -I ember/image/recovery-image.py \
    --profile ember/image/recovery-profiles/hp-omen-amd64.json \
    --hostname DEVICE-recovery \
    --sets RELEASE/binary/sets \
    --kernel KERNEL --kernel-commit COMMIT \
    --module if_iwx=MODULE_DIR/if_iwx.kmod \
    --firmware FIRMWARE_DIR/if_iwx \
    --authorized-keys PRIVATE/authorized_keys \
    --wifi-conf PRIVATE/wpa_supplicant.conf \
    --host-key-dir PRIVATE/host-key \
    --output NEW_DIRECTORY
```

The output directory gets the image and `receipt.json`.
The receipt has the SHA256, the input hashes and the host key fingerprint.

## Check

```sh
python3 -I ember/image/test-recovery-image.py
```

On EmberBSD, as root:

```sh
python3 -I ember/image/recovery-qemu-check.py \
    --image NEW_DIRECTORY/LABEL.ffs --receipt NEW_DIRECTORY/receipt.json \
    --work NEW_QEMU_DIRECTORY
```

The QEMU check boots a copy of the image through UEFI. It adds a temporary key
to the copy. It sets the copy's `/boot.cfg` to a serial console and to
`boot NAME=LABEL:netbsd`. The test disk has an ESP, a swap partition, the
recovery partition and a spare root. A second disk has a small FFS file system
and another swap partition.

It checks wired SSH, the services, `fsck` and reading of the second disk, a new
file system on the spare root, a GPT label change on the boot disk, `savecore`
after `reboot -d`, a forced panic, and a boot disk with two swap partitions.

QEMU has no model of the Wi-Fi hardware. Check Wi-Fi on the device.

## Install

The GPT partition needs the label from the profile. It must be at least as
large as the image. Verify the device name before you write.

```sh
dd if=LABEL.ffs of=/dev/rdkN bs=1m
fsck_ffs -n /dev/rdkN
```

The kernel is `/netbsd` on that partition. The boot loader must start it from
that partition, for example `boot NAME=LABEL:netbsd`. The recovery root loads
its modules itself. It needs no `load` command in `boot.cfg`.

The boot loader stays on the recovery root until the attempt counter is zero.
Repair the slots first. Then reset the counter:

```sh
mount -t msdos NAME=EFI /mnt
printf 0 > /mnt/EFI/EmberBSD/attempts.dat
umount /mnt
```
