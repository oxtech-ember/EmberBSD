#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Write the Android v2 boot header that the A133 slot selector loads.

The selector puts this header at 0x45000000, the slot kernel at +0x800 and
the device tree at +0x2000800. The header fixes both sizes, so one file
serves each kernel of both slots. "bootm" reads the header and the parts.
"""
import struct
import sys

PAGE = 2048
KERNEL = 0x2000000      # Room for the kernel. A kernel must be smaller.
TREE = 0x40000          # Room for the tree and the properties added to it.


def header():
    data = b'ANDROID!' + struct.pack('<10I', KERNEL, 0x40080000, 0, 0x43000000, 0,
                                     0x40f00000, 0x40000100, PAGE, 2, 0x14000151)
    data += bytes(16 + 512 + 32 + 1024)
    data += struct.pack('<IQI', 0, 0, 1660) + struct.pack('<IQ', TREE, 0x44000000)
    assert len(data) == 1660
    return data.ljust(PAGE, b'\0')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(f'usage: {sys.argv[0]} OUTPUT')
    with open(sys.argv[1], 'wb') as stream:
        stream.write(header())
