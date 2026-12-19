#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause

import importlib.util
import json
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory
import unittest

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('recovery_image', HERE / 'recovery-image.py')
image = importlib.util.module_from_spec(spec)
spec.loader.exec_module(image)
PROFILE = HERE / 'recovery-profiles' / 'hp-omen-amd64.json'


def elf(value, size=4, name=b'db_onpanic'):
    """A small ELF64 file with one data symbol."""
    strings = b'\0' + name + b'\0'
    data_off, sym_off = 64, 64 + 8
    str_off = sym_off + 48
    shoff = str_off + len(strings)
    header = (b'\x7fELF\x02\x01\x01' + bytes(9) + struct.pack('<HHIQQQIHHHHHH', 2, 62, 1, 0, 0, shoff,
                                                             0, 64, 0, 0, 64, 4, 0))
    body = struct.pack('<ii', 0, value)
    symbols = bytes(24) + struct.pack('<IBBHQQ', 1, 0x11, 0, 1, 0x1004, size)
    sections = [bytes(64),
                struct.pack('<IIQQQQIIQQ', 0, 1, 3, 0x1000, data_off, 8, 0, 0, 4, 0),
                struct.pack('<IIQQQQIIQQ', 0, 2, 0, 0, sym_off, 48, 3, 1, 8, 24),
                struct.pack('<IIQQQQIIQQ', 0, 3, 0, 0, str_off, len(strings), 0, 0, 1, 0)]
    return header + body + symbols + strings + b''.join(sections)


class RecoveryImageTest(unittest.TestCase):
    def test_patch_changes_only_the_symbol(self):
        with TemporaryDirectory() as temporary:
            path = Path(temporary) / 'netbsd'
            path.write_bytes(elf(1))
            self.assertEqual(image.patch_ddb_onpanic(path, 0), 1)
            self.assertEqual(path.read_bytes(), elf(0))

    def test_patch_refuses_an_unexpected_kernel(self):
        for data in (elf(7), elf(1, size=8), elf(1, name=b'other'), b'MZ' + bytes(62)):
            with self.subTest(data=data[:8]), TemporaryDirectory() as temporary:
                path = Path(temporary) / 'netbsd'
                path.write_bytes(data)
                with self.assertRaises(image.BuildError):
                    image.patch_ddb_onpanic(path, 0)

    def test_profile(self):
        p = image.load_profile(PROFILE)
        self.assertEqual(p['label'], 'omen-recovery')
        for change in ({'size_mib': 2048}, {'label': 'a b'}, {'hostname': 'a b'}, {'sets': ['base', 'etc']},
                       {'swap_label': 'swap'}):
            with self.subTest(change=change), TemporaryDirectory() as temporary:
                path = Path(temporary) / 'profile.json'
                path.write_text(json.dumps(p | change))
                with self.assertRaises(image.BuildError):
                    image.load_profile(path)

    def test_default_label(self):
        p = json.loads(PROFILE.read_text())
        del p['label']
        with TemporaryDirectory() as temporary:
            path = Path(temporary) / 'profile.json'
            path.write_text(json.dumps(p))
            self.assertEqual(image.load_profile(path)['label'], 'ember-recovery')

    def test_dump_script_selects_one_swap_of_the_root_disk(self):
        """Run the script body with stand-in system commands."""
        swap = '{0}: swap, 8 blocks at 2, type: swap\n'.format
        root = 'dk2: root, 8 blocks at 40, type: ffs\n'
        for wedges, expected in ((swap('dk1') + root, '-D /dev/dk1'), (root, '-D none'),
                                 (swap('dk1') + swap('dk3') + root, '-D none')):
            with self.subTest(wedges=wedges), TemporaryDirectory() as temporary:
                work = Path(temporary)
                (work / 'ld0').write_text(wedges)
                (work / 'sd0').write_text(swap('dk7') + 'dk8: data, 8 blocks at 40, type: ffs\n')
                (work / 'motd.recovery').write_text('recovery\n')
                script = image.DUMP_SCRIPT.replace('/etc/motd', f'{work}/motd').replace('/sbin/', '')
                body = script[script.index('recovery_dump_start()\n'):script.index('load_rc_config')]
                stubs = ('sysctl() { case $2 in kern.root_device) echo dk2;; *) echo sd0 ld0 dk2;; esac; }\n'
                         f'dkctl() {{ cat {work}/$1; }}\nswapctl() {{ echo "$@" >>{work}/calls; }}\n')
                subprocess.run(['sh', '-c', stubs + body + 'recovery_dump_start\n'], check=True,
                               capture_output=True)
                self.assertEqual((work / 'calls').read_text().strip(), expected)
                self.assertEqual('WARNING' in (work / 'motd').read_text(), expected == '-D none')

    def test_configuration(self):
        p = image.load_profile(PROFILE)
        files = image.config_files(p, 'rc_configured=NO\n', 'UsePam yes\n', b'network={}')
        fstab = files['etc/fstab'][0]
        self.assertIn('NAME=omen-recovery\t/\tffs\trw,log', fstab)
        self.assertNotIn('swap', fstab)
        self.assertIn('no_swap=YES', files['etc/rc.conf'][0])
        self.assertEqual(files['etc/motd'], files['etc/motd.recovery'])
        self.assertIn('rc_configured=YES', files['etc/rc.conf'][0])
        self.assertIn('wpa_supplicant=YES', files['etc/rc.conf'][0])
        self.assertTrue(files['etc/ssh/sshd_config'][0].index('PasswordAuthentication no') <
                        files['etc/ssh/sshd_config'][0].index('UsePam'))
        without = image.config_files(p, 'rc_configured=NO\n', '', None)
        self.assertNotIn('wpa_supplicant', without['etc/rc.conf'][0])

    def test_private_inputs_stay_outside_the_source(self):
        with self.assertRaises(image.BuildError):
            image.private_input(PROFILE, 'authorized keys')

    def test_public_keys_have_no_options(self):
        with TemporaryDirectory() as temporary:
            path = Path(temporary) / 'keys'
            path.write_text('# comment\nssh-ed25519 AAAA user@host\n')
            self.assertEqual(image.public_keys(path), 'ssh-ed25519 AAAA user@host\n')
            path.write_text('command="true" ssh-ed25519 AAAA user@host\n')
            with self.assertRaises(image.BuildError):
                image.public_keys(path)


if __name__ == '__main__':
    unittest.main()
