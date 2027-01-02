# Native system updates

An enrolled system runs `/usr/sbin/ember-update` from the base set. It uses
libfetch, libcrypto, libssl, zlib and libc. The client reads the signed SDK
release format directly. The base image installs the release trust anchor and
the HTTPS CA certificates before the first check. Update images set
`certctl_init=YES` so the first boot indexes the TLS anchors before the service runs.

If an archive stream ends early, the client can request the missing bytes
up to four times during the same operation. It accepts a range only at the
current offset with the expected total and remaining sizes. It checks the
complete file against the signed size and SHA-256 before installation.
A new operation starts with a fresh channel check and an empty stage.

## Service and commands

`/etc/rc.d/ember_update` starts the service after LOGIN and networking. Set
`ember_update=YES` in `/etc/rc.conf`. The service checks for OS updates on
the first eligible pass and again after 24 hours. By default it checks for
packages at startup and then hourly (`ember_update_packages_interval=hourly`).
Set `ember_update_packages_interval=daily` to give packages a separate
24-hour interval. Each interval starts after a successful automatic check.
On a workstation with shared data and daily package checks, the OS takes
the first pass if both checks are due. The Store waits for the next eligible
pass, normally an hour later. A pending trial defers both checks.

The service saves the daily package check time in
`/data/.ember-packages-schedule.json` on a workstation so both slots use it.
Other profiles use `/var/db/ember-update/packages-schedule.json` on each root.
When the check selects an OS candidate, the service saves the OS check time
on the current root after it records the armed trial. This keeps preparation
failures eligible for retry. The candidate may check earlier after
confirmation because the installer copies the root before the trial is
armed. The saved time survives a service restart and a reboot into the
same root. A different channel or device profile, or a clock correction
that puts a saved time in the future, makes that check due again. A failed network or
signature check retries after 30 seconds. The delay increases to 30 minutes.
An armed trial reserves the updater and checks the reboot window once per
minute. Update checks resume after confirmation or rollback.
The defaults are `ember_update_channel=current`, `ember_update_packages=YES`,
`ember_update_os=YES`, and `ember_update_reboot=ask`.
Use `always` or a local interval such as `23:00-03:00` for automatic restarts.
A profile with `"reset_provider": "none"` has no hardware reset for a trial.
The automatic service then skips the OS check. It still updates packages.
Run `ember-update apply` for an OS update.
The start script also checks manually staged trials when automatic updates
are disabled.

The client checks the time interval after it verifies the channel signature.
If a channel is not yet valid, check the system clock and NTP synchronization.
If the channel has expired and the clock is correct, the publisher must refresh it.

To update the system manually, run `ember-update` as root without arguments.
It checks the signed channel, installs the selected packages and OS sets, and
restarts at once when the new slot needs a restart. Running the command is the
consent to restart, so `ember_update_reboot` does not apply. The command runs
in the foreground and prints installer errors. It prints `idle` when nothing
is left to install. Store frontends such as Discover run `ember-update check`
to refresh available updates and `ember-update apply` to prepare them. `apply`
follows `ember_update_reboot`. With the default `ask` a two-slot device keeps the
new slot ready for the next restart. These commands do not wait for or reset
the automatic intervals.
The client takes one exclusive lock for checks, preparation and installation.
A concurrent request fails with `update operation is active`.
`ember-update status` and `ember-update history` read local state without
network access. Both commands work for ordinary users.

## The other slot

On an A/B device, `apply`, `install`, `apply-kernel` and `switch-profile` copy
the running root over the other slot and change that copy. All data in the
other slot is lost, also when the command installs one package. A single-root
device has no other slot and is not concerned.

Before `apply` or `install` writes the slot, the client checks the profile of
the device. The signed release must have `os-update-PROFILE` for the same
target. Without it the release does not support this device. The client then
changes nothing in the other slot, also for packages alone, and exits 3. The
automatic service does the same. No option overrides this check.

Before the download the client runs `ember-install-slot inspect SLOT`. The
installer mounts the partition read-only and returns one JSON object. It gives
the device, label and size, the release, OS generation and commit, the space in
use, and the packages and user files that only that slot has. The client prints
these data.

The slot has one of three states:

* `own`: the slot holds the update profile with the same roots and ESP, and
  `installed.json` or `os-release.json`. A slot of an unfinished preparation is
  also `own`; the staging script names it in `osprep.dat` on the ESP just
  before its first write.
* `empty`: a new file system without files, or a partition that starts with
  zeros.
* `foreign`: any other content, also a file system that the installer cannot
  mount.

A manual command needs consent for each overwrite. On a terminal it asks
`[y/N]`. Without a terminal it changes nothing, prints the command with `-y`
and exits 3. A `foreign` slot needs `--overwrite-foreign` too, also on a
terminal. The installer checks this again: `prepare` refuses a `foreign` slot
without `--overwrite-foreign`.

The automatic service writes a slot only in two cases:

* The program prepared the slot earlier: it holds `installed.json`, or its
  preparation did not finish.
* The profile assigns the slot to the service, for example
  `"service_slots": ["A", "B"]`.

It never writes a `foreign` slot. A root from an image has `os-release.json`
but no `installed.json`, so the service leaves it alone. The same applies to a
blank slot. The service then keeps the update as `available`, writes the reason
to the state file and the system log, and downloads nothing. Run
`ember-update apply` once, or name the slot in `service_slots`. A device from
an image without `service_slots` needs this for each of its two slots.
`inspect` reports the decision as `service`.
`switch-profile` keeps the local `service_slots` list. `pkexec` sets
`PKEXEC_UID`; without a terminal the client takes this as `-y`, so that the
Store can prepare a slot after its authorization dialog. `adopt` keeps its own
rules.

## Rollback

`ember-update rollback` starts the previous system again. It applies to an
update that passed its trial. A trial that fails returns by itself.

The other slot is the previous system while nothing wrote it after it made the
running one. The preparation receipt `osplan.dat` shows this: it names the
running slot. A new preparation replaces the receipt before it writes.

`ember-install-slot inspect` reports `previous` and `date`. The root must have
the profile of this disk layout, its update records, a kernel and its boot
files. After consent, `ember-install-slot revert SLOT` checks the file system
and these files again. It refuses a root whose kernel or records would fail
the trial confirmation. It writes only update records into that root:

* `installed.json` for a root from an image, which has no installation plan.
  The trial confirmation needs one.
* `os-bad.json` with the OS generation that the device leaves, when that
  generation is newer and the profile is the same.
* `hold.json` unless the target is newer. The update service of the previous
  system then waits for a manual `apply`. A client from before this file
  ignores it; only the rejected generation protects it.
* It removes the old `attempt.json` and `confirm.json` of that root.
* A setting in `/etc/rc.conf.d/ember_update` when the client of that root does
  not read `hold.json`. Such a service writes every slot of this installation,
  so it would overwrite the system that you left. The setting gives
  `ember_update=NO` only while the installed client is that old. It does not
  turn on a service that the site keeps off. The boot script still checks the
  trial.

The plan of an image root has `from_image`. The service does not write such a
root.

Then the receipt names that slot, and the client arms an ordinary trial. The
previous system confirms itself after its health check, or the loader returns
to the current one. The current slot is not written, so a second `rollback`
returns to it. The previous system runs its own client. A client from before
this command cannot return; the rolled-back system then stays in its slot. `/home` and `/usr/pkg` on shared data do not move back unless
the update also changed the package directory.

`apply` in the previous system removes `hold.json` when it prepares a slot. It
does not install the rejected generation again, because `os-bad.json` stays.
With pending package upgrades, `apply` prepares the other slot with the
installed OS and the new packages. The system that you left is then gone. Run
the second `rollback` first. A newer OS generation installs as usual.

`install` does not install an OS. Packages do not declare a minimum OS release.
If the signed catalog cannot satisfy the request and the channel has a newer
OS, the command tells you to run `ember-update apply` first.

## Store catalog and application installation

Run `ember-update catalog` as an ordinary user. It prints
`emberbsd.catalog-index.v1` JSON. Each row contains the repository, PKGPATH,
native package name, size, installation action, and confirmed desktop entries.
The signed package index supplies package identities. The installed package's
`+CONTENTS` must list each desktop file. Its executable must resolve within
the configured package prefix. A package without such an entry remains a
package or library in the catalog.

`LC_MESSAGES` selects the language for catalog diagnostics on standard error.
The base set includes Russian for `ru_RU.UTF-8`. Catalog JSON uses the same
keys and action identifiers for all locales.

A privileged package check saves a small root-owned projection in
`/var/db/ember-update/catalog.json`. The catalog command reads it while its
signed release is valid and projects current installed state from the pkgdb.
With an empty or expired cache, it reads the signed channel, release, binary
catalog, and pkg_summary over HTTPS as the caller. It downloads no package
archive and makes no state changes.

Run `ember-update install PKGPATH` as root. A graphical store can pin the
selected native version with `install PKGPATH --pkgname FULLNAME`. The command
verifies a current release and resolves the selected root and its signed
runtime edges. It preserves a manually selected root on future updates.
On a single-root device it prints `idle` after registration. On an A/B device
it prints `ready` after arming the candidate. The public state then reports
`reboot_required=true` and lists the requested full package name in
`available.packages`. The candidate is a new copy of the running root, so
`install` needs consent as described above. The Store command returns before the scheduled reboot.
A different pending transaction must finish first.

### Repair a local health check after an application trial

A timeout can return the computer to its confirmed slot. Check the cause
before you try the application again. An unchanged install command still
rejects the failed plan. After you repair the local health check on the
confirmed root, use
`ember-update install PKGPATH --pkgname FULLNAME --retry-health`.
This command requires a two-slot profile with shared data. The failed
trial must have recorded the slot and plan digest with the timeout.
The signed package selection must match. The client refuses OS updates,
foreign roots and changes to the requested package version. The installer
checks the receipt and compares the local probe with the failed copy.

Stop writers to the directories under comparison. The command requires
root-controlled paths for the live comparison. Before consent, verify the
contents of the alternate package tree on the shared volume. Move any
local data out of this installer-owned tree. Preparation replaces it. The ownership marker identifies the tree
but cannot detect local changes inside it. The root check covers
`/home`, `/root`, `/usr/local`, `/srv`, `/opt` and `/data` on the
inactive file system. It does not follow mounts. The command preserves
an existing update hold.

The repaired check must pass on the running system. The client verifies
the signed packages again and prepares the inactive root from scratch.
It checks the installed plan and the copied health check before it arms
one trial. The trial must pass the normal boot checks. This command does
not restart the computer. The update service still follows local policy.

## Publication and installation

The client retrieves `CHANNEL.p7m` from the project package origin over
HTTPS. It checks the attached CMS signature with libcrypto and the installed
`/etc/openssl/emberbsd-release-root.pem`. It checks time bounds, channel
identity, release path, size and hash before verifying the release CMS.
Each channel stores the latest signed issue time and release hash.

An OS release must match all four target fields and the installed profile.
The descriptor must list exactly the set roles in that device's profile.
The client verifies the signed dependency edges, descriptor SHA-256, each
archive size and SHA-256, and the OS generation. A new issue of the same
generation must identify the same descriptor and set digests.

The package publisher resolves the runtime dependency graph. The device
reads the authenticated catalog, its gzipped pkg_summary, and
`/usr/pkg/pkgdb`. It chooses installed package names, follows their resolved
edges, and downloads changed dependencies before their consumers. It checks
pkg_summary membership, package file names and sizes against the signed
release. The client accepts two catalog schemas. The publisher selects the
active packages in `emberbsd.packages.v1`. The `emberbsd.packages.v2` catalog
lists every published package. For both schemas, the client uses only
catalog members and hides each exact record (artifact ID and SHA-256) in the
repository's signed `withdrawals.json` and every package that reaches one
through runtime edges. The installer runs `/usr/sbin/pkg_add` with local
verified archives, the release signing anchor and the target package database.
The installer uses umask 022 for package installation so users can traverse
new directories that pkg_add creates for package files. The staging directory
and the verified archive copies stay private.

Before the first installation, the installer checks the installed reverse
dependencies against the ordered plan. If a new version breaks a dependency,
the same plan must replace that consumer. The installer checks the signed
replacement archive and rejects an incompatible requirement. A consumer
installed first must also work with the old version.

Only a provider that precedes a verified replacement can use `pkg_add -uD`.
It must retain its library paths from `PROVIDES`. All other packages keep
the normal reverse dependency check. On a live root, an interruption can
leave an old consumer with an unsatisfied version requirement. Retry the
same selection to finish the update.

The device profile lives in `/etc/ember-update-profile.json`.
For a signed OS update, the installer copies all regular `modules/NAME.kmod`
files from the boot set to the profile's module directory. Each module
listed in the profile is still required. A new driver can therefore be
available on an existing machine without a profile edit. Installing it
does not add it to `/etc/modules.conf`. A local kernel update uses only
the modules listed in the profile.

A profile can also name its own `rc.d` scripts in `rc_scripts`. The image
installs them, and no OS set holds them. The boot set carries the same scripts
in `rc.d/`. A signed OS update writes them into `/etc/rc.d` of the new root and
replaces the copies there. Keep a site change in `/etc/rc.conf` or in a script
with another name. The client that runs the update installs the scripts. An
older client ignores them.

Kernel installation tools can run `ember-update kernel-mode` as an ordinary
user to read its installation mode, `single` or `slots`. A missing or unknown
profile returns an error. The query reads local profile data only.
For an embedded `storage=ffs` profile, the client stages OS and package
changes on the inactive root in one transaction. For `storage=single` and `adapter=none`, the client
updates packages on the live root. Each completed registration remains in
that package database. A retry selects changes from the current inventory.

## Delta updates of OS sets

A slot update can download only what changed between releases.
The A/B transaction and the slot contents stay the same as with full sets.

A release adds two `os-set` artifacts for a set with the artifact ID `SET`:
`SET-delta-index` and `SET-delta-pack`. Both have the target of the set and no
dependencies. Clients without this function ignore them.
The signed release gives the size and SHA-256 of both artifacts.
`setdelta.h` describes their format.

The client rebuilds the uncompressed tar stream of the signed set.
The index holds each tar header and the SHA-256 of each file.
The data of a file comes from one of these sources, in this order:

1. a file of the running system with the same content;
2. a local file of an earlier release and a `zstd --patch-from` patch;
3. a whole compressed file from the pack.

The client reads the pack with HTTP byte ranges. It checks the signed SHA-256
of each 32 KiB block before it parses the data. It checks each file and then the
whole tar stream. It writes `ROLE.tar.gz` into the download stage only after
these checks pass. The installer extracts it in the same way as `ROLE.tar.xz`.

A patch holds the old and the new file in memory.
Old and new file of a patch are at most 96 MiB each; a larger file comes whole.

The client checks the free space before the download.
It needs room for the new cache blocks and for the rebuilt gzip stream.
That stream is about two times larger than the `xz` archive.
It also keeps room for the downloads that follow this set, and 32 MiB free.

The client uses the full archive if one of these conditions is true:

* the release has no delta artifacts for the set;
* the index does not arrive;
* an attempt receives no pack data;
* the delta needs more bytes than the archive;
* the delta data does not pass a check;
* the file system does not have the room for the delta;
* the client cannot use its cache or write the rebuilt stream.

A missing or changed local file is not an error. The client downloads that file.
A connection that drops after some data stops the update. The next attempt
continues the download.
Verified blocks stay in `/var/cache/ember-update/delta/PACK_SHA256/`.
The client removes this directory after it prepares the slot. A new download
stage removes the directories of other releases.

The `etc` set is always a full download. The installer keeps that archive as
the record of the defaults for the next three-way merge.
Single-root systems and the move to A/B use full sets.
The log has one line for each set with the received bytes and file counts.

### Publication

`tools/ember-set-delta.py` makes the two artifacts on a publication host.
It needs Python 3 and the `zstd` command.

```sh
ember-set-delta.py base-NEW.tar.xz --old base-PREVIOUS.tar.xz \
    --old base-OLDER.tar.xz --index base.delta-index --pack base.delta-pack
```

Give the newest `--old` archive first. Give the two previous releases.
Each more release adds patches to the pack and entries to the index.
A device that skips up to two releases uses the patches of its own release.
A device with an older release downloads each changed file whole.
It uses the full archive if that is smaller.

`tests/releases.py` checks the two artifacts of real sets before publication.
It rebuilds each set from an earlier release and compares the tar SHA-256.

The boot set uses the same tool. Its kernel module `modules/NAME.kmod` maps to
the module directory of the device profile.

### Measured sizes

Signed releases of the `current` channel, `base`, `comp` and `etc` sets, amd64.
The client downloads the `etc` set in full.

| Device release | New release | Full | Delta |
|----------------|-------------|-----:|------:|
| `cb1dfad6`, 11.2 | `dab0ec81`, 11.2 | 58.7 MB | 2.0 MB |
| `2c3f530f`, 11.1 | `dab0ec81`, 11.2 | 58.7 MB | 20.9 MB |

The size of a delta follows the changes of the files, not the version number.
A new compiler or base version changes most programs.

A full update from `cb1dfad6` to `391f5659` in an amd64 guest downloaded
3.0 MB instead of 68.1 MB, with the boot set. The guest has a 1 GiB memory
size. The maximum resident set size of `ember-update apply` was 73 MB.
The largest file of the NetBSD 11.1 sets is an 87 MiB Mesa driver.
With its patch the client used 193 MB of memory.

## Workstation storage

A workstation profile can set `shared_data` to the GPT label of its data
wedge. The hardware architecture does not select this policy. Use two
system roots sized for the base, kernel, download stage and expected growth.
Use a separate FFSv2ea data wedge on the same disk for applications and home
directories. Create the data file system and prepare both roots from a
recovery system. Keep a verified backup on separate media. Install real
mount directories in each root. Use the data label in the device profile,
for example `"shared_data": "workstation-data"`. Put these entries in each
root's fstab after its root entry.

```
NAME=workstation-data /data ffs rw 1 2
/data/pkg /usr/pkg null rw 0 0
/data/home /home null rw 0 0
```

Mount the data wedge before the null mounts at startup. Prepend
`/data` to the existing `critical_filesystems_local` setting in rc.conf.
Restore `/usr/pkg`, including `pkgdb`, as `pkg` on the data wedge. Restore
`/home` as `home` there. Compare file contents, ownership, modes,
attributes and hard links with the backup before starting either system.
The top-level source directories must belong to root and must prohibit
writes by other users. Reserve `/data/pkg.alt` and
`/data/.ember-package-state` for the installer.

An EFI workstation mounts its ESP at `/boot`. The boot adapter does not
find the disk without this mount. Add the entry to each root's fstab. The
ESP label is the `esp` value of the profile. The `-l` option selects long
file names. Without it, an ESP with no long name in its root directory uses
short names. A `reset-provider` file written there gets a short name, and the
loader does not find it.

```
NAME=EFI-LABEL /boot msdos rw,-l 0 2
```

The loader selects a root by its GPT partition number. In `boot-a.cfg` and
`boot-b.cfg`, `bootpartc:netbsd` names partition 3. Write the menus for the
numbers of the installed roots. The menus load no modules. List the drivers
that the system needs in `/etc/modules.conf`. The factory image builder
does not support `shared_data`.

A workstation can use `storage=single` and `adapter=none` during migration.
The installer checks the shared mounts before it changes packages in place.
The Store client can read signed v1 and v2 catalogs during the storage
migration. Verify `ember-update check` and run `ember-update catalog` as an
ordinary user after deployment.
Enable A/B trials only after the boot adapter and reset provider qualify.
The following transaction rules apply to a workstation with A/B enabled.

An available OS generation is prepared separately from Store updates. Its
candidate keeps the current package tree. The root copy excludes the three
data mount points' contents. Applications stay installed across an OS-only
update. The existing signed target checks and the board's health command
still apply. The health command should start a representative application
before it confirms a new base.

When a package changes, the installer prepares another package tree on the
data wedge and installs the verified archives and their registrations into
that tree. Plan free space for the existing and candidate package trees.
The candidate root selects the prepared tree at the next trial boot. A
failed trial returns to the previous root and its package tree. Both roots
access the same home directories. Applications must preserve a compatible
user-data format or provide their own reversible migration. A root and data
wedge on one disk still require an independent backup.

## Installer interfaces

The controller writes a root-owned directory with these files:

* `plan.json` has schema `emberbsd.install-plan.v1`, `profile`, and `target`
  (`arch`, `triplet`, `abi`, `runtime`). It carries `os_generation`,
  `os_commit`, `os_update_sha256`, and dependency-ordered `packages`.
  Each package has its complete native `name`, archive `size` and `sha256`. An explicitly selected application also has
  `manual: true`. This promotes an existing automatic registration when needed.
* An OS update adds the exact descriptor bytes as `update.json` and one
  `ROLE.tar.xz` for each selected role. A package-only plan sets
  `os_update_sha256` to null and keeps the current OS identity. A single-root
  plan uses OS generation zero and a null commit.
* Package archives use `packages/NAME.tgz`, with NAME from the signed catalog.

`/usr/libexec/ember-install-slot prepare SLOT DIR` writes the inactive slot.
Add `--overwrite-foreign` to write a `foreign` slot. See the section on the
other slot.
The FFS installer needs a root-owned `/var/tmp` on the active root.
If other users can write to this directory, set the sticky bit (mode 1777).
The installer checks it before it changes the slot receipt.
A private directory holds the mount points, file lists and extracted sets.
Its contents stay out of the snapshot copy. Locks and PID files stay in `/var/run`,
which can use a small tmpfs.
After a power failure, check free space on the root.
Before removing an abandoned work directory, verify its owner and contents.
Make sure no installer or mount still uses it.

For a package-only plan, the installer takes a read-only snapshot of the running FFS root.
The installer mounts the snapshot with `nodev`. It copies device nodes and their
metadata without opening live devices while it reads extended attributes.
It compares the inactive root with that snapshot and reuses matching regular files.
It removes stale entries and transfers changes, including local settings and the package database.
This reduces card writes. The comparison still reads file contents.
The `ember-install-slot` syslog entry reports the number and size of reused files and the number of regular paths to copy.
If the inactive FFS cannot be reused, the installer creates a fresh file system and copies the snapshot.
OS and local kernel plans use the full copy. The boot adapter can also keep identical files on the ESP.
For an OS plan the download can still be a delta. See the section on delta updates of OS sets.
The installer accepts `ROLE.tar.gz` in place of `ROLE.tar.xz` for every set except `etc`.
After installation, the installer copies the exact plan to `/var/db/ember-update/installed.json` and writes
the SHA-256 of that file as the boot receipt. The corresponding live operation
is `ember-install-slot packages DIR` for a single-root profile.
`ember-update apply-kernel DIR` requests `prepare-kernel SLOT DIR`. The local
kernel receipt in `local-kernel.json` names the SHA-256 of the installed ELF.
It holds automatic OS upgrades until the owner installs a stock kernel.

### Switch to a signed profile

Use `ember-update switch-profile [-n] [-r REVIEW] PROFILE` on a confirmed EFI
workstation with shared data. Use absolute paths. Root must own the files
and their parent directories. Only root can have write access.
Start with the installed profile. Change only `profile`, `kernel`,
`module_directory` and `modules`. Keep the architecture and all device
settings. The destination needs a newer signed OS generation in the
configured channel. Keep the old release available for other clients.

Use `-n` to check the signed release, descriptor, floors and local inputs.
This check does not download the sets or simulate the merge.
If both the site and the release changed a default, review the two files.
To select the signed version in the new root, pass a JSON object with
one entry per reviewed path. For example, for `etc/rc.d/service` use
`{"etc/rc.d/service":{"local":"<local SHA-256>","release":"<signed file SHA-256>"}}`.
Use lowercase hexadecimal digests. The installer checks the snapshot,
the new default and the file metadata. Other paths use the normal merge.

A module in `/etc/modules.conf` can have another name in the destination profile.
The DRM 5.6 and DRM 6.18 cores are the case: `efidrm` and `efidrm618` drive the
same panel. The installer writes the destination name into the new root and keeps
the arguments of the line. It refuses any other module that the profile lacks.
The original root keeps its file.

The installer stages only the OS. It writes the new profile and its observed
generation to the inactive root. It clears the local kernel receipt there.
The controller arms one trial without a restart. Check the slot status before
you restart, including after any error during firmware operations.
The original root retains its profile and a separate record of the attempted
generation. A failed trial needs a newer release for that destination.
After confirmation, use the usual signed OS update commands.

The boot adapter implements `ember-os-slot status`, `arm SLOT`, `cancel SLOT`,
and `confirm SLOT`. Status includes `running`, `confirmed`, `next`, `trial`, and
`prepared`. A preparation identifies a slot and SHA-256. The trial boot flag
can remain set after confirmation. The confirmed slot and the running slot
determine whether the running system needs confirmation.

The client records the verified preparation in the confirmed root before it
arms a one-shot boot. It confirms the trial after matching the installed
receipt, running kernel and local `/etc/ember-os-health` result. The hook
returns 0 when ready. Exit 1 asks the controller to retry after one second.
All attempts share one monotonic deadline. A signal or any other
exit status fails the check. The controller stops remaining probe children
after each attempt, on timeout and on service stop. A failed trial stays
unconfirmed and the watchdog returns control to the last confirmed slot.
After the health check, the client records the verified slot and plan digest
in the running root. The boot adapter writes, flushes and checks both
confirmation markers before it disarms the watchdog. If power fails between
these writes, the next boot checks the installed plan and health again
before it repairs the remaining marker.
A previous boot's unconsumed
request is cancelled before another restart. Failed OS generations stay
below the installation floor. Service stop permits the current storage
operation to finish. A stop after arming leaves the one-shot request for the
next restart.

### Per-device trial health timeout

`ember_update_health_timeout` accepts a decimal integer from 30 to 480
seconds. By default the controller allows 30 seconds from the start of
the check. A larger value applies to unconfirmed signed and local trials.
The controller must request the longer window within the first 120 seconds
after the hardware watchdog handoff. For these trials the health deadline
starts at handoff and is shared across attempts and service restarts. The controller reserves at least 60 more seconds for
confirmation. If watchdog protection cannot be verified, the controller
leaves the trial unconfirmed.

For a device whose `/etc/ember-os-health` checks a required VPN, set
`ember_update_health_timeout=480` in `/etc/rc.conf.d/ember_update` before
preparing the other slot. Keep the setting unchanged during the trial.
The hook should return 1 while the VPN is starting. Start the VPN
asynchronously so that the controller can run before the initial deadline.
Preflight, health repair and checks on already confirmed boots keep their
30-second limit.

## One-time transition from the former FFS updater

An enrolled legacy system fetches the transition with its existing signed
client. It prepares the other root and arms its normal one-shot boot. The
confirmed root keeps its original programs, policy, package database and
kernel. The transition requires a profile that the former U-Boot installer
supports.

The publisher assembles the final `etc.tar.xz` first. Include one file in the
transition's signed **base** set at
`/usr/share/ember-update/handoff/PROFILE.json`. Set `profile` to the complete
native hardware profile that the image producer installs as
`/etc/ember-update-profile.json`. Set
`generation` to the transition generation and `etc_sha256` to the SHA-256 of
the exact compressed etc set. Record the file in base's METALOG and mtree.
The signed boot, base, etc and optional comp sets must describe the same
target. The generic image and subsequent releases require no transition
file. The original controller also checks that its rc script and program are
executable in the prepared root and that the snapshot's installed Python can
import SSL. Publish an inactive executable at `/etc/rc.d/ember_os_update` in the transition
etc set. Publish an inactive executable at `/usr/libexec/ember-os-update` in
the transition base set. Both can be a two-line shell script that exits zero.
Record each regular file in its set list, METALOG and mtree. This satisfies
the old inactive-root preflight without starting either old service. The
former package rc script stays absent. The standard sets mark all three old
paths obsolete. Keep the defaults and programs for the installed former
release available from its immutable signed artifacts.
[Former FFS updater](https://github.com/oxtech-ember/EmberBSD/tree/3d0b206a05076152a7f8a50515b7c892a2a730db/libexec/ember-os-update)

On the first boot of the candidate, `/etc/rc.d/ember_update` invokes the
local handoff before starting its scheduler. The old services yield to their
native replacement. The handoff checks the legacy profile, target, set roles
and defaults archive against the signed base file. The boot adapter must
report a consumed trial whose prepared SHA-256 equals the exact legacy
release.json. The handoff copies those bytes to the native OS and installation
receipts and copies the original etc archive with mode 0600. The installed
generation becomes the native lower bound. The former controller only armed
a generation above both its installed and previously attempted generation.
A failure before confirmation keeps that controller and its attempt floor
on the previous root.

The handoff checks the stock running kernel and uses the same readiness
deadline. Its rc script runs synchronously. The hook can observe a service
that has already started, such as DHCP installing a route. Start services
needed by this check before the handoff in the rc order. The handoff then
verifies the archive of the former controller configuration. It imports the
original rc flags immediately after the system defaults are sourced. Later site
settings in rc.conf and rc.conf.d keep their priority. During that same boot,
the rc script reads the migrated settings before starting the native watcher.
With an explicit `ember_update=NO`, it runs the local boot check once.
A durable journal
identifies the confirmed bytes if power fails during the firmware commit.
The private journal also keeps the verified transition record. Confirmation
consumes its public copy, including on a retry. Success retires the old configuration as `/etc/ember-os-update.migrated.json`.
Later transactions use native installation plans. Remove the transition
record and temporary programs in the next standard release after devices
have confirmed the transition. The etc merge preserves local settings. The
FFS installer checks the previous base mtree before removing the unchanged
program named in the successor's obsolete list. It retains a modified local
copy. The previous slot remains available until a
subsequent authorized update prepares it.

## Moving a single-root system to A/B

A system with one EFI root can become an A/B system without a reinstall.
The running root stays as slot A. The command prepares slot B beside it.
Use it once per device. It needs a profile with `adapter` `efiboot` and
`reset_provider` `none`. It refuses profiles with `shared_data` or recovery
settings.

```
ember-update adopt [-fn] [-b ARG] [-c CARRY] [-k KERNEL] [-s SIZE] -H HEALTH PROFILE
```

`PROFILE` is a file with the installed profile, that is the `slots` object
of an image profile. `HEALTH` is the local health script that slot B runs
as `/etc/ember-os-health`. The command checks the signed channel and takes
the signed OS update for the profile. It does not install packages from the
channel. A plan can list packages in its `packages` directory. Slot B gets
these too.

Options:

| Option | Meaning |
|---|---|
| `-n` | Check the move without changing partitions or EFI boot settings. |
| `-f` | Reuse an existing unused partition with the slot B label. |
| `-b ARG` | Add a loader argument. Repeat for more, at most 8. |
| `-c CARRY` | Use this list of paths to carry from slot A. The default list holds network, Wi-Fi, account, host key and root key files. |
| `-k KERNEL` | Copy this kernel to `/netbsd` of slot A, when A has none. |
| `-s SIZE` | Slot B size in sectors, or with `m` or `g`. The default is the size of slot A. |

With `-n`, the controller still downloads and verifies the signed update.
It uses temporary staging files and saves the check result.
On success it prints `available`, leaves `reboot_required` false and adds
no `prepared` event. Only a successful move reports `ready` for slot B.

The command writes in this order:

1. It checks the machine against the profile: `hw.model` and the DMI vendor
   and product. It checks that the root partition has the slot A label, that
   the ESP is unique and not mounted, and that `/etc/fstab` does not name
   slot B.
2. It adds the GPT partition for slot B in free space, makes an FFS
   version 2 file system and unpacks the signed sets.
3. It carries local state from slot A. A missing path from an explicit `-c`
   list is an error. Paths of the installer, the profile, `fstab` and the
   receipts are not carried. The `fstab` of slot B names its own root and the
   ESP as `/boot`.
4. It writes the installed profile, the health script and the update
   receipts to slot B. `installed.json` is written last.
5. It writes the loader, `reset-provider`, `boot-a.cfg` and `boot-b.cfg` to
   `EFI/EmberBSD` on the ESP. It sets the confirmed slot to A and arms one
   trial of B with `osplan.dat`. It creates the "EmberBSD A/B" boot entry and
   sets BootNext. BootOrder does not change.

The command never restarts the system and never changes files outside
`EFI/EmberBSD` on the ESP. It refuses when the ESP holds slot state, when a
file that it owns has other content, or when the state is not clear.
Restart to run the trial. The boot check of slot B confirms the slot when
the kernel and the health script pass. Else the next restart returns to A.
After confirmation, put the entry first with `efi -o`. Do this once.

Run `libexec/ember-install-slot/tests/adopt_check.sh` for the pure checks.
Run `libexec/ember-install-slot/tests/adopt-vm.sh all` on an amd64 host with
QEMU and edk2 for the complete move in a disposable guest. The test writes
only below its `WORK` directory.

## Module revision

A driver that is not in the kernel fits one kernel build. The installer
records the source revision of the modules in `REVISION`, in the module
directory of the profile. It also writes it in `/netbsd.debug/modules` when
the boot set has a debug kernel. A signed OS update records its `os_commit`.
`apply-kernel` records the build ID of the local kernel. A local kernel
without a build ID gets no record. The file is a part of its root. A rollback
or a failed trial starts a root with its own record.

A service that loads a module compares the record next to it with
`kern.buildinfo`. No record means that the revision is not known.

`ember-update status` adds a `revision` object from the running system.
`running` is the revision in `kern.buildinfo`. `modules` is the record in
`kern.module.path`. `match` is true or false, or null when one of them is not
known. `state.json` does not hold this object.

The installer of the running system prepares the other slot. An update that an
older installer prepares writes no record. So does the image builder. The
record appears with the first update that this installer prepares.

## Local state for applications

The controller atomically replaces the world-readable
`/var/db/ember-update/state.json`. Consumers can watch its directory and
reload the file after a rename. Initial absence means there is no saved
check. Other files in this directory contain private receipts and floors.

| Field | Type and values |
| --- | --- |
| schema | `emberbsd.update-state.v1` |
| status | `idle`, `checking`, `available`, `preparing`, `ready`, `trial`, `error` |
| channel | Release channel string |
| checked_at | Last successful check as Unix seconds or null |
| release_id | Last verified release name or null |
| running_slot, confirmed_slot | A, B, or null |
| available.os_generation | Selected generation or null |
| available.packages | Array of selected native package names |
| attempt | Object with slot and sha256, or null |
| reboot_required | Boolean |
| os_hold | `custom-kernel` or null |
| last_error | Operator-readable detail or null |
| history | Up to 32 events in chronological order |

Each history entry has integer `time`, string `detail` and `event`. Event
names are `prepared`, `confirmed`, `rolled-back`, and `error`.

## Tests

Run `tests/slots.sh` from this directory to exercise the boot state machine.
Run `python3 ../../ember/tests/health-grace.py` with `CC` set to the selected host compiler
to check the watchdog handoff and trial deadlines on a simulated clock.
Run `libexec/ember-install-slot/tests/adopt-vm.sh revision` to check the module
revision through an update, a rollback and an interrupted installation.
Run `tests/handoff-copy.sh` to check a complete receipt and a short read
with an I/O error. The importer must stop at the first read error.
Run `tests/args.sh` to check which operation and restart consent each command line selects.
Run `tests/consent.sh` to check who may overwrite the other slot.
Run `libexec/ember-install-slot/tests/oldservice.sh`, from the source root, to
check the service setting that a rollback leaves for an older client.
The adoption tests are in `libexec/ember-install-slot/tests` (see the section on moving a single-root system).
Run `tests/signed.sh ROOT.pem current.p7m release.p7m` with real published
envelopes and a separate local copy of the release anchor. The test checks
both signatures, the hash binding, time limits, and altered envelopes.
Run `tests/catalog.sh ROOT.pem SNAPSHOT` with an archived v1 amd64
snapshot. Keep the two envelopes at the snapshot root and the catalog,
summary and withdrawals in `netbsd-amd64/`. The test uses the normal
verifier with local transport and checks both schema decoders,
withdrawals and dependency filtering.
Run `tests/store.sh` for package selection, manual promotion and installed
desktop binding. Set `CC`, `CPPFLAGS`, and `LDFLAGS` to select the host SDK.
Run `tests/setdelta.sh` to check the delta tool and client together on a host.
It needs `zstd`, Python 3 and the development files of zstd, OpenSSL and zlib.
It checks skipped releases, changed local files, damaged data and lost connections.
It also checks a lack of free space and the patch limit.

The FFS installer tests are in `libexec/ember-install-slot/tests` at the source root.
Run `./cleanup.sh ../stage-ffs` from that test directory to check interruption during snapshot and mount operations.
Build the `delta.c` test driver with the installer's `delta.c`, `equal.c`, and target headers.
On NetBSD, run `./delta.sh DRIVER FFS_DIRECTORY` as root from the same directory.
It checks a reused file, changed content, hard links, metadata, stale entries and fallback.
Use `shared-ffs.sh` and `shared-packages.sh` in the disposable amd64 QEMU
guest described in the test headers. They verify the shared mount points,
FFSv2ea attributes, package signatures and the active tree after a failed
package preparation. The tests write to the guest disk.
Run `package-pins.sh` as root in a disposable AArch64 guest with the
`pin-test` single-root profile and the `netbsd-11` ABI. Create the root-owned
file `/fixture/allow-package-pins` with mode 0600 and the single line
`disposable-pin-test-v1`. The test temporarily replaces the package trust
anchor and installs test packages. It checks rejection before registration,
two exact dependencies, and the automatic and manual package flags.
Discard the guest after the test.
Run `libexec/ember-os-slot/tests/shared.sh` on NetBSD to check the mounted
device and directory validation with a test mount table.

On NetBSD, run `tests/handoff.sh CLIENT INPUT PROFILE RC_SCRIPT` as root for
the offline transition test. Use the artifacts listed in the test header.
The test creates and removes a chroot with a boot-adapter model.
Add `--rc-start` to test just the first boot through the system rc framework.
