# littlefs integration

This optional filesystem uses the common `devel/littlefs` source prepared by
EmberBSD Ports. Set `EMBER_LITTLEFS_SOURCE` to that prepared tree for a kernel
with `file-system LITTLEFS`, or to include the `littlefs` backend in native
`makefs`. The upstream library is not copied into the OS repository. Its public
symbols are prefixed at compilation so they can coexist with the BSD LFS
filesystem.

The VFS adapter owns vnode identities, permissions, directory operations and
the BSD page-cache interface. One mutex serializes an upstream littlefs
instance. Mount caches and per-vnode file caches have explicit owners;
upstream dynamic allocation is disabled in the kernel. Page I/O uses genfs
with logical file offsets and the upstream file API. The hardware driver
does not implement filesystem or application policy.

Ordinary block devices, including `md` and `vnd`, provide the image-testing
backend. `options LITTLEFS_FLASH` additionally enables the generic `flash(4)`
NOR backend. It uses the selected flash partition's geometry and callbacks,
not a physical address or a board-specific ROM call. NAND is not accepted by
this backend until its ECC and bad-block contract is implemented and tested.
Partition selection belongs to the boot/device configuration; it must keep
the bootloader and other stored data outside the filesystem partition.

## BSD metadata

The data and metadata blocks retain the upstream littlefs format. BSD inode
metadata is an 80-byte user attribute, type `0x42`. Every exposed entry,
including `/`, must have this attribute; missing or invalid metadata is an
I/O error, never an implicit ownership or permission default. All integers
are little endian and are encoded with `littlefs_format.h` rather than by
writing a native structure.

| Byte offset | Value |
| --- | --- |
| 0 | 32-bit magic `0x464c4245` (`EBLF`) |
| 4 | 16-bit version (1), 16-bit length (80) |
| 8 | 64-bit inode number; root is 2 |
| 16, 20, 24, 28 | 32-bit mode, uid, gid, BSD file flags |
| 32 | 64-bit EmberBSD/NetBSD encoded device number |
| 40, 48, 56 | Signed 64-bit access, modification, change time in seconds |
| 64, 68, 72 | 32-bit nanoseconds for those times |
| 76 | Reserved, zero |

A new access time alone stays in memory. The next change of the file metadata
writes it to the medium. If there is no such change, it is lost when the vnode
goes away. Without this rule, each program start would write to the flash.
`utimes(2)` always writes the times that it sets.

Root user attribute `0x43` contains the next inode number as a little-endian
64-bit integer. Allocation persists this counter before creating an inode.
Interrupted allocations can leave unused numbers, which are not reused.

Directories use upstream directory entries. A symbolic link uses a regular
entry with BSD symbolic-link mode; its data is the link target, without a
terminating NUL. Devices, FIFOs and sockets use empty regular entries tagged
with the corresponding BSD type. `makefs` consumes target device numbers
from the normal mtree specification, including `device=netbsd,major,minor`.
Size changes on device nodes and FIFOs are ignored, as in UFS. Opening a
device such as `/dev/null` with `O_TRUNC` does not resize its backing entry
or write filesystem metadata, including on a read-only mount. Access and
immutable/append checks still apply.

The root name `.littlefs-tmp` is reserved and hidden by the VFS adapter.
New entries are created there, given their complete metadata and initial
contents, then published with upstream atomic rename. A read-write mount
removes unfinished staging entries. This prevents a power failure between
upstream create and attribute commit from exposing a file without BSD
permissions. A read-only mount does not perform recovery writes.

Hard links and NFS file handles are unsupported. Image creation rejects hard
links rather than silently duplicating files. BSD extended-attribute and ACL
system calls are also unsupported; internal littlefs user attributes are
not a public xattr namespace.

## Building a root image

Use the normal native `makefs` tool with `-t littlefs`, a target mtree
specification, and an explicit image size. See `makefs(8)` and
`mount_littlefs(8)` for the geometry and mount options. Littlefs does not
compress file data, so image sizing must include metadata and free erase
blocks as well as the file payload.

For example, using the selected native tools and the target's staged root:

```sh
TOOLDIR=/path/to/selected/native/tools
OS_SOURCE=/path/to/os-source
ROOT_TREE=/path/to/staged/root
ROOT_SPEC=/path/to/root.spec
IMAGE=/path/to/root-littlefs.img
IMAGE_SIZE=10m

"$TOOLDIR/bin/nbmakefs" -t littlefs -B little -s "$IMAGE_SIZE" \
    -o block_size=4096,read_size=16,prog_size=16,cache_size=256 \
    -F "$ROOT_SPEC" -N "$OS_SOURCE/etc" "$IMAGE" "$ROOT_TREE"
```

The adapter keeps names that do not exist in the name cache. A search for such a
name reads all metadata of the directory from the medium, and each program start
does some of them. Create and rename remove these entries. An open with
`O_CREAT` also uses the cache when the name exists: shell scripts open
`/dev/null` in this way.

A write only changes the page cache. The pages get their blocks when they go to
the medium, so new data is written once. The write first reserves the blocks that
its file can need until the next synchronization. This is the data from the first
changed page to the end of the file, because littlefs copies this part. For
changes that are not in sequence it is two times this part. If there are not
enough blocks, the write first synchronizes the file, and then stores its pages
one by one. It fails at once if this is not possible, and does not take blocks
that another file reserved. `df(1)` shows the reserved blocks as used.

A sequence of changes goes to the medium in steps of 64 KB, because littlefs is
slow if the page daemon stores the pages in another order. If the page daemon
finds no space for a page, the page stays in memory for the next `fsync(2)`. The
same applies to `msync(2)`, which then fails with `ENOMEM`. After
256 KB of changes that are not in sequence, the write itself synchronizes the file.
A read does not complete the new chain of blocks (`littlefs_file_read_at()`).
`fsync(2)` always stores the full file, and fills a hole at its end with zeros. It
also reports an earlier error of a page that was not stored. After a power
failure, a file has the size and the data of its last synchronization. This can
be a part of a write that failed later, if the medium was nearly full.

Changes through `mmap(2)` cannot reserve blocks. If there is no space for them,
`fsync(2)` fails and these changes are lost. The next `fsync(2)` stores the other
data. On a full medium, a rename to a new
name also fails.

`tests/t_space.py` checks `littlefs_space.c` with the upstream code: several
files with random writes, cuts and directories on a nearly full medium.

`littlefs_core.c` adds three functions to the upstream interface. One reads the
type, size, and BSD attribute of a path with one search. The second reads the
attribute of a directory entry without a search. The third reads file data without
a change of the chain in progress. A vnode takes its metadata from
the lookup before it. `tests/t_stat_attr.py` compares the first two with the
upstream functions. The kernel `crc32()` checks the metadata.

The NOR backend reads in 256-byte units so successive metadata lookups can
share the littlefs read cache. It uses the device's program and erase sizes.
The `block_size` passed to `makefs` must match that erase size. The read
unit is a runtime setting, so existing images use it on their next mount.

The static network profile accepts `EMBER_NETWORK_ROOT_FILESYSTEM=littlefs`.
This selects `mount_littlefs` and omits the FFS-specific mount/check tools.
It leaves the other service selections unchanged. The generated fstab uses
pass number zero: upstream littlefs performs its own recovery on writable
mounts. An empty `EMBER_NETWORK_ROOT_PARTITION` selects an unpartitioned
device name, such as a generic flash partition device. The default profile
still selects FFS for existing consumers.

`ESP_MOSAICO_LITTLEFS` enables the block-device backend for RAM images and
retains FFS for recovery. `ESP_MOSAICO_LITTLEFS_NOR` enables
`LITTLEFS_FLASH` with the generic flash/SBI NOR backend and disables FFS.
Neither configuration embeds a board partition layout in the VFS; partition
selection belongs to the board profile and boot configuration. Hardware
acceptance evidence and its limits belong to the board profile in
[DevBoards](https://github.com/oxtech-ember/EmberBSD-DevBoards).
