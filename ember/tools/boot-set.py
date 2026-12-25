#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted).
"""Produce an OS update boot set from the kernel builder's private stage."""

import argparse
import hashlib
import json
import mmap
import os
from pathlib import Path
import re
import struct
import tarfile


# The MSI has one profile per display stack: DRM 5.6 and DRM 6.18.
PROFILES = ("msi-vector-17hx-amd64", "msi-vector-17hx-amd64-drm618", "a133-ys-m33")
# Boot adapter -> target architecture and ELF machine of its kernel.
ADAPTERS = {"efiboot": ("x86_64", 62), "uboot-ffs": ("aarch64", 183)}
# The arm64 Image header of netbsd.img has this magic at this offset.
IMAGE_MAGIC = (56, b"ARMd")
ARCHIVE = "boot.tar.xz"
RECEIPT = "receipt.json"
# The debug kernel and its modules, as the installed root holds them.
DEBUG = "netbsd.debug"


def profile(name):
    if name not in PROFILES:
        raise ValueError("unknown boot set profile")
    root = Path(__file__).resolve().parents[1]
    source = root.parent
    with (root / "image" / "os-profiles" / f"{name}.json").open() as stream:
        description = json.load(stream)
    slots = description["slots"]
    scripts = description.get("rc_scripts", {})
    if not all(re.fullmatch(r"[a-z][a-z0-9_]*", script) for script in scripts):
        raise ValueError("invalid rc script name in the boot set profile")
    modules = slots["modules"]
    adapter = slots["adapter"]
    if (
        slots["profile"] != name
        or adapter not in ADAPTERS
        or slots["target"]["arch"] != ADAPTERS[adapter][0]
        or "boot" not in slots["sets"]
        or not re.fullmatch(r"\([A-Za-z0-9_]+\)", slots["kernel"])
        # efiboot loads modules of the set; a U-Boot kernel has its drivers in.
        or bool(modules) != (adapter == "efiboot")
        or not all(re.fullmatch(r"[A-Za-z0-9_]+", module) for module in modules)
        or len(set(modules)) != len(modules)
    ):
        raise ValueError("invalid boot set profile")
    # A configuration with a _DEBUG companion ships both, from one commit.
    debug = f"{slots['kernel'][1:-1]}_DEBUG"
    if (source / "sys" / "arch" / "amd64" / "conf" / debug).is_file():
        slots["debug_kernel"] = f"({debug})"
    # The image installs these rc.d scripts of the board. No OS set holds
    # them, so the boot set brings them to an installed device.
    slots["rc_scripts"] = {script: source / scripts[script] for script in sorted(scripts)}
    return slots


def commit_id(commit):
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        raise ValueError("expected the full OS commit")
    return b"EmberBSD:" + commit.encode("ascii")


def measure(path):
    with path.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
        return {"size": os.fstat(stream.fileno()).st_size, "sha256": digest}


def built_names(slots):
    """The members that the kernel build writes into its stage."""
    if slots["adapter"] == "uboot-ffs":
        return ["netbsd", "netbsd.img"]
    names = ["netbsd", *(f"modules/{name}.kmod" for name in slots["modules"])]
    if "debug_kernel" in slots:
        names += [f"{DEBUG}/kernel", *(f"{DEBUG}/modules/{name}.kmod" for name in slots["modules"])]
    return names


def archive_names(slots):
    return built_names(slots) + [f"rc.d/{name}" for name in slots["rc_scripts"]]


def check_output(path, kind, machine, markers):
    """An ELF file of the given type, or with no type the raw kernel image."""
    if path.is_symlink() or not path.is_file() or path.stat().st_size < 64:
        raise ValueError(f"missing or unsafe build output: {path.name}")
    with path.open("rb") as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as image:
        if kind is None:
            offset, magic = IMAGE_MAGIC
            if image[offset:offset + len(magic)] != magic:
                raise ValueError(f"unexpected kernel image format: {path.name}")
        elif image[:6] != b"\x7fELF\x02\x01" or struct.unpack_from("<HH", image, 16) != (kind, machine):
            raise ValueError(f"unexpected ELF format: {path.name}")
        if markers:
            tag, build_id = markers
            if image.find(tag) < 0 or all(image.find(build_id + end) < 0 for end in (b"\0", b"\n\0")):
                raise ValueError("kernel does not match the release profile and OS commit")


def publish(stage, output, commit, timestamp, name):
    """Called under the build lock after build-kernel.sh builds the inputs."""
    slots = profile(name)
    build_id = commit_id(commit)
    stage = Path(stage)
    output = Path(output)
    tag = slots["kernel"]
    kernels = {"netbsd": tag}
    uboot = slots["adapter"] == "uboot-ffs"
    if uboot:
        kernels["netbsd.img"] = tag
    if "debug_kernel" in slots:
        kernels[f"{DEBUG}/kernel"] = slots["debug_kernel"]
    files = {name: stage / name for name in built_names(slots)}
    files["netbsd"] = stage / f"netbsd-{tag[1:-1]}"
    for name in slots["modules"]:
        files[f"modules/{name}.kmod"] = stage / f"{name}.kmod"
    if uboot:
        files["netbsd.img"] = stage / f"netbsd-{tag[1:-1]}.img"
    present = {path for path in stage.rglob("*") if path.is_symlink() or not path.is_dir()}
    if uboot:
        # The arm builder also stages the trees of all boards; a U-Boot slot
        # keeps its own tree on the ESP.
        present = {path for path in present if path.parent != stage or path.suffix != ".dtb"}
    if set(files.values()) != present:
        raise ValueError("boot set inputs differ from the release profile")

    records = {}
    for name, path in files.items():
        kernel = kernels.get(name)
        check_output(path, None if name == "netbsd.img" else 2 if kernel else 1,
                     ADAPTERS[slots["adapter"]][1], (kernel.encode("ascii"), build_id) if kernel else None)
        records[name] = measure(path)
    scripts = {f"rc.d/{script}": path for script, path in slots["rc_scripts"].items()}
    for member_name, path in scripts.items():
        if path.is_symlink() or not path.is_file() or not path.read_bytes().startswith(b"#!"):
            raise ValueError(f"missing or unsafe rc script: {path.name}")
        files[member_name] = path
        records[member_name] = measure(path)

    staged = stage / "boot-set"
    staged.mkdir()
    with tarfile.open(staged / ARCHIVE, "w:xz", format=tarfile.USTAR_FORMAT, preset=3) as archive:
        for name, path in files.items():
            member = tarfile.TarInfo(name)
            member.mode = 0o555 if name in kernels or name in scripts else 0o444
            member.mtime = int(timestamp)
            member.size = records[name]["size"]
            with path.open("rb") as stream:
                archive.addfile(member, stream)

    receipt = {
        "os_commit": commit,
        "profile": slots["profile"],
        "target": slots["target"],
        "kernel": tag,
        "members": records,
        "archive": measure(staged / ARCHIVE),
        "unpacked_size": sum(record["size"] for record in records.values()),
    }
    (staged / RECEIPT).write_text(json.dumps(receipt, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    destination = output / staged.name
    if destination.is_symlink() or destination.exists():
        raise FileExistsError(destination)
    staged.rename(destination)


def verify(bundle, commit):
    commit_id(commit)
    with (bundle / RECEIPT).open(encoding="utf-8") as stream:
        receipt = json.load(stream)
    slots = profile(receipt["profile"])
    if (
        receipt["os_commit"] != commit
        or receipt["target"] != slots["target"]
        or receipt["kernel"] != slots["kernel"]
    ):
        raise ValueError("boot set receipt does not match the expected release")
    archive_path = bundle / ARCHIVE
    if measure(archive_path) != receipt["archive"]:
        raise ValueError("boot set archive differs from the build receipt")
    members = {}
    with tarfile.open(archive_path, "r:xz") as archive:
        for member, name in zip(archive, archive_names(slots), strict=True):
            if member.name != name or not member.isreg() or member.size < 64:
                raise ValueError("unexpected boot set member")
            with archive.extractfile(member) as stream:
                digest = hashlib.file_digest(stream, "sha256").hexdigest()
            members[name] = {"size": member.size, "sha256": digest}
    if members != receipt["members"] or sum(member["size"] for member in members.values()) != receipt["unpacked_size"]:
        raise ValueError("boot set members differ from the build receipt")


def main():
    parser = argparse.ArgumentParser(description="Verify an OS update boot set against its local build receipt.")
    # The builder uses the internal query before it creates build outputs.
    parser.add_argument("--list-modules", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--profile", default=PROFILES[0], help=argparse.SUPPRESS)
    parser.add_argument("bundle", metavar="boot-set")
    parser.add_argument("os_commit", nargs="?")
    args = parser.parse_args()
    try:
        if args.list_modules and args.os_commit is None:
            slots = profile(args.profile)
            if f"({args.bundle})" != slots["kernel"]:
                raise ValueError("wrong kernel configuration for the boot set")
            print(" ".join(slots["modules"]))
            return
        if args.list_modules or args.os_commit is None:
            parser.error("provide the boot-set directory and full OS commit")
        verify(Path(args.bundle), args.os_commit)
    except (OSError, ValueError, KeyError, TypeError, tarfile.TarError) as exc:
        parser.exit(1, f"boot set: {exc}\n")


if __name__ == "__main__":
    main()
