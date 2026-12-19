#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Developed with AI assistance.
"""Run "gop handles" of bootx64.efi in QEMU with two display adapters."""

import argparse
import os
from pathlib import Path
import re
import selectors
import shutil
import subprocess
import tempfile
import time

PROMPT = b'> '
ENTRY = re.compile(r'^[ *](\d+): (\d+)x(\d+) fb 0x([0-9a-f]+) size 0x([0-9a-f]+)'
                   r'(.*)$', re.MULTILINE)


def read_until(process, selector, log, done, deadline):
    while not done(log):
        if not selector.select(max(0, deadline - time.monotonic())):
            break
        chunk = os.read(process.stdout.fileno(), 4096)
        if not chunk:
            break
        log.extend(chunk)
    if not done(log):
        raise RuntimeError('no expected EFI console output:\n' +
                           bytes(log[-6000:]).decode(errors='replace'))


def run(args, work):
    esp = work / 'esp'
    (esp / 'EFI' / 'BOOT').mkdir(parents=True)
    shutil.copyfile(args.loader, esp / 'EFI' / 'BOOT' / 'BOOTX64.EFI')
    # The loader does not take a QEMU directory disk for an EFI system
    # partition, so it reads the file from the root of the boot device.
    (esp / 'boot.cfg').write_text(
        'banner=GOP handles test\nmenu=Boot prompt:prompt\ndefault=1\ntimeout=0\n')
    nvram = work / 'vars.fd'
    shutil.copyfile(args.vars, nvram)
    command = [args.qemu, '-machine', 'q35', '-accel', 'tcg', '-m', '512',
               '-display', 'none', '-monitor', 'none', '-serial', 'stdio',
               '-net', 'none', '-no-reboot', '-vga', 'none',
               '-device', 'VGA', '-device', 'bochs-display',
               '-drive', f'if=pflash,unit=0,format=raw,readonly=on,file={args.code}',
               '-drive', f'if=pflash,unit=1,format=raw,file={nvram}',
               '-drive', f'if=none,format=raw,id=esp,file=fat:rw:{esp}',
               '-device', 'virtio-blk-pci,drive=esp,bootindex=0']
    log = bytearray()
    deadline = time.monotonic() + args.timeout
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT) as process:
        try:
            with selectors.DefaultSelector() as selector:
                selector.register(process.stdout, selectors.EVENT_READ)
                read_until(process, selector, log,
                           lambda data: data.rstrip(b' ').endswith(b'>'), deadline)
                start = len(log)
                # The second command is a typo.  It must not select a mode.
                for command in (b'gop handles', b'gop handle'):
                    sent = len(log)
                    process.stdin.write(command + b'\r')
                    process.stdin.flush()
                    read_until(process, selector, log,
                               lambda data: PROMPT in data[sent:] and
                               data[sent:].rstrip(b' ').endswith(b'>'),
                               deadline)
        finally:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
    return bytes(log[start:]).decode(errors='replace').replace('\r', '')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--loader', required=True, type=Path)
    parser.add_argument('--code', required=True, type=Path)
    parser.add_argument('--vars', required=True, type=Path)
    parser.add_argument('--qemu', default='qemu-system-x86_64')
    parser.add_argument('--timeout', type=int, default=90)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as workdir:
        output = run(args, Path(workdir))
    print(output.strip())
    if "invalid flag, must be 'list', 'handles'" not in output:
        raise RuntimeError('a mistyped subcommand was not refused')
    entries = ENTRY.findall(output)
    # A console splitter can add an entry that has no PCI device of its own.
    devices = {}
    for _, width, height, base, size, rest in entries:
        match = re.search(r'pci ([0-9a-f]{4}:[0-9a-f]{2}:[0-9a-f]{2}\.[0-7])', rest)
        if match:
            if not re.search(r'display 0x[0-9a-f]{8}', rest):
                raise RuntimeError(f'no ACPI display ID for {match.group(1)}')
            devices[match.group(1)] = (int(width), int(height), int(base, 16),
                                       int(size, 16))
    if len(devices) != 2:
        raise RuntimeError(f'expected two PCI graphics outputs, got {devices}')
    if len({value[2] for value in devices.values()}) != 2:
        raise RuntimeError('the two adapters report the same framebuffer')
    if any(0 in value for value in devices.values()):
        raise RuntimeError(f'empty mode or framebuffer: {devices}')
    if sum(line.startswith('*') for line in output.splitlines()) != 1:
        raise RuntimeError('exactly one output must be marked as used')
    print(f'PASS: two graphics outputs listed: {sorted(devices)}')


if __name__ == '__main__':
    main()
