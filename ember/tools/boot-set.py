#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted).
"""Produce an MSI OS update boot set from the kernel builder's private stage."""

import argparse
import hashlib
import json
import mmap
import os
from pathlib import Path
import re
import struct
import tarfile


# One profile per display stack: DRM 5.6 and DRM 6.18.
PROFILES = ("msi-vector-17hx-amd64", "msi-vector-17hx-amd64-drm618")
ARCHIVE = "boot.tar.xz"
RECEIPT = "receipt.json"


def profile(name):
    if name not in PROFILES:
        raise ValueError("unknown MSI boot set profile")
    root = Path(__file__).resolve().parents[1]
    with (root / "image" / "os-profiles" / f"{name}.json").open() as stream:
        slots = json.load(stream)["slots"]
    modules = slots["modules"]
    if (
        slots["profile"] != name
        or slots["adapter"] != "efiboot"
        or slots["target"]["arch"] != "x86_64"
        or "boot" not in slots["sets"]
        or not re.fullmatch(r"\([A-Za-z0-9_]+\)", slots["kernel"])
        or not modules
        or not all(re.fullmatch(r"[A-Za-z0-9_]+", module) for module in modules)
        or len(set(modules)) != len(modules)
    ):
        raise ValueError("invalid MSI boot set profile")
    return slots


def commit_id(commit):
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        raise ValueError("expected the full OS commit")
    return b"EmberBSD:" + commit.encode("ascii")


def measure(path):
    with path.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
        return {"size": os.fstat(stream.fileno()).st_size, "sha256": digest}


def archive_names(slots):
    return ["netbsd", *(f"modules/{name}.kmod" for name in slots["modules"])]


def check_elf(path, kind, markers):
    if path.is_symlink() or not path.is_file() or path.stat().st_size < 64:
        raise ValueError(f"missing or unsafe build output: {path.name}")
    with path.open("rb") as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as image:
        elf = struct.unpack_from("<HH", image, 16)
        if image[:6] != b"\x7fELF\x02\x01" or elf != (kind, 62):
            raise ValueError(f"unexpected amd64 ELF format: {path.name}")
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
    files = {
        name: stage / (f"netbsd-{tag[1:-1]}" if name == "netbsd" else Path(name).name)
        for name in archive_names(slots)
    }
    if set(files.values()) != set(stage.iterdir()):
        raise ValueError("boot set inputs differ from the release profile")

    records = {}
    for name, path in files.items():
        kernel = name == "netbsd"
        check_elf(path, 2 if kernel else 1, (tag.encode("ascii"), build_id) if kernel else None)
        records[name] = measure(path)

    staged = stage / "boot-set"
    staged.mkdir()
    with tarfile.open(staged / ARCHIVE, "w:xz", format=tarfile.USTAR_FORMAT, preset=3) as archive:
        for name, path in files.items():
            member = tarfile.TarInfo(name)
            member.mode = 0o555 if name == "netbsd" else 0o444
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
    parser = argparse.ArgumentParser(description="Verify an MSI boot set against its local build receipt.")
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
                raise ValueError("wrong kernel configuration for the MSI boot set")
            print(" ".join(slots["modules"]))
            return
        if args.list_modules or args.os_commit is None:
            parser.error("provide the boot-set directory and full OS commit")
        verify(Path(args.bundle), args.os_commit)
    except (OSError, ValueError, KeyError, TypeError, tarfile.TarError) as exc:
        parser.exit(1, f"boot set: {exc}\n")


if __name__ == "__main__":
    main()
