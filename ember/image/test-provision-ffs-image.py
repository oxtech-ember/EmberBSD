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
    def test_group_description_is_complete(self):
        # One description names the profile, models, kernel tag and trees of its hardware group.
        for name, adapter, trees in (('a133-ys-m33', 'uboot-ffs', ''),
                                     ('a733', 'uboot-ffs',
                                      'sun60i-a733-orangepi-zero3w.dtb sun60i-a733-orangepi-zero4.dtb '
                                      'sun60i-a733-orangepi-zero4-graphics.dtb'),
                                     ('bcm2712-cm5', 'efiboot', ''),
                                     ('earmv7hf', 'uboot-ffs', 'rockchip/rk3506b-luckfox-lyra-zero-w.dtb')):
            with self.subTest(description=name):
                command = [sys.executable, '-IB', str(HERE / 'provision-ffs-image.py'), '--adapter', adapter,
                           '--profile', str(HERE / 'os-profiles' / f'{name}.json'), '--check-image']
                complete = subprocess.run(command, capture_output=True, text=True)
                self.assertEqual(complete.returncode, 0, complete.stderr)
                self.assertEqual(complete.stdout.splitlines()[1], trees)
        description = json.loads((HERE / 'os-profiles' / 'a733.json').read_text())
        self.assertEqual(description['slots']['profile'], 'a733-ember64-minimal-noldap-comp')
        self.assertEqual(description['slots']['model'], ['xunlong,orangepi-zero3w', 'xunlong,orangepi-zero4'])
        self.assertEqual(description['slots']['kernel'], '(EMBER64)')

    def test_a133_restricts_the_camera_nodes(self):
        description = json.loads((HERE / 'os-profiles' / 'a133-ys-m33.json').read_text())
        source = HERE.parents[1] / description['rc_scripts']['a133_private_video']
        with TemporaryDirectory() as temporary:
            node = Path(temporary) / 'video0'
            node.symlink_to('/dev/null')
            plain = Path(temporary) / 'video1'
            plain.write_text('')
            plain.chmod(0o666)
            # Run the start function on a private directory, not on /dev.
            body = source.read_text().split('. /etc/rc.subr')[1].split('load_rc_config')[0]
            body = body.replace('/dev/video*', f'{temporary}/video*').replace('/bin/chmod', 'echo')
            result = subprocess.run(['sh', '-c', body + 'a133_private_video_start'],
                                    capture_output=True, text=True, check=True)
        # Only the character device is changed.
        self.assertEqual(result.stdout, f'0600 {node}\n')

    def test_models_must_be_a_nonempty_list(self):
        for models in ('xunlong,orangepi-zero4', [], ['xunlong,orangepi-zero4', 'xunlong,orangepi-zero4'], ['']):
            with self.subTest(models=models), TemporaryDirectory() as temporary:
                description = json.loads((HERE / 'os-profiles' / 'a733.json').read_text())
                description['slots']['model'] = models
                profile = Path(temporary) / 'profile.json'
                profile.write_text(json.dumps(description))
                rejected = subprocess.run([sys.executable, '-IB', str(HERE / 'provision-ffs-image.py'),
                                           '--adapter', 'uboot-ffs', '--profile', str(profile), '--check-image'],
                                          capture_output=True, text=True)
                self.assertEqual(rejected.returncode, 1)
                self.assertIn('invalid hardware models', rejected.stderr)

    def test_only_an_unguarded_efi_profile_omits_the_watchdog(self):
        for name, provider, accepted in (('hp-omen-amd64', 'none', True),
                                         ('hp-omen-amd64', 'intel-tco', False),
                                         ('bcm2712-cm5', 'bcm2712-pm', False),
                                         ('a733', 'none', False)):
            with self.subTest(description=name, provider=provider), TemporaryDirectory() as temporary:
                description = json.loads((HERE / 'os-profiles' / f'{name}.json').read_text())
                description['slots'].pop('watchdog', None)
                description['slots']['reset_provider'] = provider
                profile = Path(temporary) / 'profile.json'
                profile.write_text(json.dumps(description))
                result = subprocess.run([sys.executable, '-IB', str(HERE / 'provision-ffs-image.py'),
                                         '--adapter', description['slots']['adapter'],
                                         '--profile', str(profile), '--check-image'],
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode, 0 if accepted else 1, result.stderr)
                if not accepted:
                    self.assertIn('watchdog', result.stderr)

    def test_software_watchdog_needs_a_free_timer(self):
        for name, changes, accepted in (('hp-omen-amd64', {}, True),
                                        ('hp-omen-amd64', {'software_watchdog': '120'}, False),
                                        ('hp-omen-amd64', {'software_watchdog': 10}, False),
                                        ('hp-omen-amd64', {'reset_provider': 'intel-tco', 'watchdog': 'tco'},
                                         False),
                                        ('a733', {'software_watchdog': 120}, False)):
            with self.subTest(description=name, changes=changes), TemporaryDirectory() as temporary:
                description = json.loads((HERE / 'os-profiles' / f'{name}.json').read_text())
                description['slots'].update(changes)
                profile = Path(temporary) / 'profile.json'
                profile.write_text(json.dumps(description))
                result = subprocess.run([sys.executable, '-IB', str(HERE / 'provision-ffs-image.py'),
                                         '--adapter', description['slots']['adapter'],
                                         '--profile', str(profile), '--check-image'],
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode, 0 if accepted else 1, result.stderr)

    def test_shared_data_requires_a_different_builder(self):
        for name in ('bcm2712-cm5', 'a733'):
            with self.subTest(description=name), TemporaryDirectory() as temporary:
                profile = Path(temporary) / 'profile.json'
                root = Path(temporary) / 'root'
                description = json.loads((HERE / 'os-profiles' / f'{name}.json').read_text())
                slots = description['slots']
                command = [sys.executable, '-IB', str(HERE / 'provision-ffs-image.py'),
                           '--adapter', slots['adapter'], '--profile', str(profile)]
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
