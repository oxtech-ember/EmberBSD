#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause

import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

HERE = Path(__file__).resolve().parent


# A description of an SoC family takes the board's own facts from its image configuration.
A733 = ['--profile-id', 'a733-test-board', '--model', 'vendor,test-board', '--kernel-tag', '(TEST_BOARD)',
        '--trees', 'sun60i-a733-test-board.dtb']


class ProvisionTest(unittest.TestCase):
    def test_family_description_needs_the_board_facts(self):
        command = [sys.executable, '-IB', str(HERE / 'provision-ffs-image.py'), '--adapter', 'uboot-ffs',
                   '--profile', str(HERE / 'os-profiles' / 'a733.json'), '--check-image']
        complete = subprocess.run([*command, *A733], capture_output=True, text=True)
        self.assertEqual(complete.returncode, 0, complete.stderr)
        self.assertEqual(complete.stdout.splitlines()[1], 'sun60i-a733-test-board.dtb')
        bare = subprocess.run(command, capture_output=True, text=True)
        self.assertEqual(bare.returncode, 1)
        self.assertIn('Cannot provision image', bare.stderr)
        # A complete description is not overridden by the configuration.
        cm5 = [sys.executable, '-IB', str(HERE / 'provision-ffs-image.py'), '--adapter', 'efiboot',
               '--profile', str(HERE / 'os-profiles' / 'bcm2712-cm5.json'), '--check-image']
        self.assertEqual(subprocess.run(cm5, capture_output=True, text=True).returncode, 0)
        named = subprocess.run([*cm5, '--model', 'other'], capture_output=True, text=True)
        self.assertEqual(named.returncode, 1)
        self.assertIn('already names model', named.stderr)

    def test_shared_data_requires_a_different_builder(self):
        for name, hardware in (('bcm2712-cm5', []), ('a733', A733)):
            with self.subTest(description=name), TemporaryDirectory() as temporary:
                profile = Path(temporary) / 'profile.json'
                root = Path(temporary) / 'root'
                description = json.loads((HERE / 'os-profiles' / f'{name}.json').read_text())
                slots = description['slots']
                command = [sys.executable, '-IB', str(HERE / 'provision-ffs-image.py'),
                           '--adapter', slots['adapter'], '--profile', str(profile), *hardware]
                profile.write_text(json.dumps(description))
                preflight = subprocess.run([*command, '--check-image'], capture_output=True, text=True)
                self.assertEqual(preflight.returncode, 0, preflight.stderr)
                self.assertEqual(preflight.stdout.splitlines()[0].split(),
                                 [slots['roots']['A'], slots['roots']['B'], slots['esp']])

                slots['shared_data'] = 'workstation-data'
                profile.write_text(json.dumps(description))
                for mode in (['--check-image'], ['--image-root', str(root)]):
                    with self.subTest(mode=mode[0]):
                        rejected = subprocess.run([*command, *mode], capture_output=True, text=True)
                        self.assertEqual(rejected.returncode, 1, rejected.stderr)
                        self.assertEqual(rejected.stdout, '')
                        self.assertIn('the embedded image builder does not support shared_data',
                                      rejected.stderr)
                        self.assertFalse(root.exists())


if __name__ == '__main__':
    unittest.main()
