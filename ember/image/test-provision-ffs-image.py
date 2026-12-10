#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause

import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

HERE = Path(__file__).resolve().parent


class ProvisionTest(unittest.TestCase):
    def test_shared_data_requires_a_different_builder(self):
        for board in ('bcm2712-cm5', 'orangepi-zero3w'):
            with self.subTest(board=board), TemporaryDirectory() as temporary:
                profile = Path(temporary) / 'profile.json'
                root = Path(temporary) / 'root'
                description = json.loads((HERE / 'os-profiles' / f'{board}.json').read_text())
                slots = description['slots']
                command = [sys.executable, '-IB', str(HERE / 'provision-ffs-image.py'),
                           '--board', board, '--adapter', slots['adapter'], '--profile', str(profile)]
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
