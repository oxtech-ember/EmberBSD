#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Checks for profiles that keep applications on a shared data volume."""

import json
import runpy
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from efiboot_slots import initialize_efi

HERE = Path(__file__).resolve().parent
PROFILES = {path: json.loads(path.read_text())
            for path in sorted((HERE / 'os-profiles').glob('*.json'))}
WORKSTATIONS = {path: value for path, value in PROFILES.items()
                if 'shared_data' in value['slots']}


def loader(path):
    data = bytearray(4096)
    struct.pack_into('<2s', data, 0, b'MZ')
    struct.pack_into('<I', data, 60, 128)
    struct.pack_into('<4sH', data, 128, b'PE\0\0', 0x8664)
    struct.pack_into('<H', data, 148, 240)
    struct.pack_into('<H', data, 152, 0x20b)
    struct.pack_into('<H', data, 220, 10)
    path.write_bytes(data)


class WorkstationProfileTest(unittest.TestCase):
    def test_a_workstation_profile_exists(self):
        self.assertIn('msi-vector-17hx-amd64.json', {path.name for path in WORKSTATIONS})

    def test_labels_and_modules(self):
        for path, description in WORKSTATIONS.items():
            with self.subTest(profile=path.name):
                p = description['slots']
                labels = [p['roots']['A'], p['roots']['B'], p['esp'], p['shared_data']]
                self.assertEqual(len(set(labels)), 4)
                self.assertEqual(p['profile'], path.stem)
                self.assertEqual(p['storage'], 'ffs')
                self.assertTrue((HERE.parents[1] / description['health']).is_file())
                for name in p['modules']:
                    self.assertTrue((HERE.parents[1] / 'sys/modules' / name / 'Makefile').is_file(),
                                    f'no module source for {name}')

    def test_amd64_modules_are_in_the_release(self):
        # A profile with a boot set gets its modules from that set, with the kernel.
        boot_sets = runpy.run_path(str(HERE.parent / 'tools' / 'boot-set.py'))['PROFILES']
        listed = (HERE.parents[1] / 'distrib/sets/lists/modules/md.amd64').read_text()
        common = (HERE.parents[1] / 'distrib/sets/lists/modules/mi').read_text()
        for path, description in WORKSTATIONS.items():
            p = description['slots']
            if p['target']['arch'] != 'x86_64' or p['profile'] in boot_sets:
                continue
            for name in p['modules']:
                with self.subTest(profile=path.name, module=name):
                    self.assertIn(f'./@MODULEDIR@/{name}/{name}.kmod', listed + common)

    def test_boot_menus_name_the_partitions_of_an_installed_disk(self):
        for path, description in WORKSTATIONS.items():
            p = description['slots']
            if description.get('efi_loader') is None:
                continue
            with self.subTest(profile=path.name), tempfile.TemporaryDirectory() as work:
                boot = Path(work) / 'boot'
                boot.mkdir()
                efi = Path(work) / 'loader.efi'
                loader(efi)
                # The data volume keeps partition 2, so the roots are 3 and 4.
                directory = initialize_efi(boot, efi, p, indices={'A': 3, 'B': 4})
                self.assertEqual((directory / 'reset-provider').read_text(),
                                 p['reset_provider'])
                for slot, part in [('a', 'c'), ('b', 'd')]:
                    self.assertIn(f'boot bootpart{part}:netbsd\n',
                                  (directory / f'boot-{slot}.cfg').read_text())

    def test_factory_image_builder_refuses_a_workstation_profile(self):
        for path, description in WORKSTATIONS.items():
            with self.subTest(profile=path.name):
                result = subprocess.run(
                    [sys.executable, str(HERE / 'provision-ffs-image.py'),
                     '--adapter', description['slots']['adapter'],
                     '--profile', str(path), '--check-image'],
                    capture_output=True, text=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('does not support shared_data', result.stderr)


if __name__ == '__main__':
    unittest.main()
