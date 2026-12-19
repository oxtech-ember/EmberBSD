#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
"""Write a synthetic firmware file for the ivpu-fake QEMU device."""

import struct
import sys

RUNTIME = 0x84800000
LOAD = RUNTIME + 0x2000
ENTRY = LOAD + 0x1000
IMAGE_SIZE = 0x2000
RUNTIME_SIZE = 4 * 1024 * 1024

api = [0] * 16
api[0] = (3 << 16) | 39   # boot API
api[4] = (3 << 16) | 43   # job API

header = struct.pack(
    "<IIQIQ32sIQIQ16IIIIIII4IQII",
    1, 0, LOAD, IMAGE_SIZE, ENTRY, b"fake", 0, 0, 0, RUNTIME, *api,
    RUNTIME_SIZE, 8192, 64 * 1024, 256 * 1024, 0, 0, 0, 0, 0, 0, 0, 0, 0)

image = bytearray(IMAGE_SIZE)
struct.pack_into("<8sQ", image, ENTRY - LOAD, b"IVPUFAKE", RUNTIME)

blob = bytearray(8192) + image
blob[:len(header)] = header
blob[4096:4096 + 20] = b"ivpu-fake firmware 1"
with open(sys.argv[1], "wb") as f:
    f.write(blob)
