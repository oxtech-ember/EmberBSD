#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# Origin: EmberBSD (AI-assisted).
"""Build a compact amd64 recovery root as one FFS partition image.

Run as root on EmberBSD.  Private inputs come from outside the source tree.
See recovery-image.md.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys

SRC = Path(__file__).resolve().parents[2]
ALLOWED_SETS = ('base', 'etc', 'modules', 'rescue')
TOOLS = ('sbin/gpt', 'sbin/newfs', 'sbin/fsck_ffs', 'sbin/dump', 'sbin/restore', 'bin/tar', 'bin/pax',
         'sbin/savecore', 'bin/dd', 'usr/bin/cksum', 'sbin/swapctl', 'sbin/dkctl', 'sbin/resize_ffs',
         'usr/sbin/ember-update', 'usr/libexec/ember-os-slot', 'usr/libexec/ember-install-slot',
         'usr/sbin/sshd', 'usr/sbin/wpa_supplicant', 'sbin/dhcpcd', 'usr/sbin/mdnsd')
# Text that the profile replaces or appends must not contain shell syntax.
WORD = r'[A-Za-z0-9][A-Za-z0-9._-]{0,62}'
DEFAULT_LABEL = 'ember-recovery'
# A dump of the working system is in a swap partition of the same disk.  Labels can repeat
# on removable disks, so the partition type and the parent disk select it.
DUMP_SCRIPT = r'''#!/bin/sh
#
# PROVIDE: recovery_dump
# REQUIRE: root
# BEFORE: savecore

$_rc_subr_loaded . /etc/rc.subr

name="recovery_dump"
start_cmd="recovery_dump_start"
stop_cmd=":"

recovery_dump_start()
{
	root=$(/sbin/sysctl -n kern.root_device)
	found=
	count=0
	for disk in $(/sbin/sysctl -n hw.disknames); do
		case $disk in
		dk*) continue ;;
		esac
		list=$(/sbin/dkctl "$disk" listwedges 2>/dev/null) || continue
		echo "$list" | grep -q "^$root: " || continue
		for wedge in $(echo "$list" | sed -n 's/^\(dk[0-9]*\): .*, type: swap$/\1/p'); do
			found=$wedge
			count=$((count + 1))
		done
	done
	cp /etc/motd.recovery /etc/motd
	if [ $count -eq 1 ] && /sbin/swapctl -D "/dev/$found"; then
		echo "Dump device: $found"
	else
		/sbin/swapctl -D none
		echo "WARNING: no dump device. The root disk has $count swap partitions." |
		    tee -a /etc/motd
	fi
}

load_rc_config $name
run_rc_command "$1"
'''


class BuildError(Exception):
    pass


def check(condition, message):
    if not condition:
        raise BuildError(message)


def run(*args, **kwargs):
    return subprocess.run([str(a) for a in args], check=True, **kwargs)


def digest(path, name='sha256'):
    value = hashlib.new(name)
    with open(path, 'rb') as stream:
        for block in iter(lambda: stream.read(1 << 20), b''):
            value.update(block)
    return value.hexdigest()


def load_profile(path, hostname=None):
    p = json.loads(Path(path).read_text())
    if hostname is not None:
        p['hostname'] = hostname
    p.setdefault('label', DEFAULT_LABEL)
    keys = {'schema', 'arch', 'kernel_version', 'label', 'hostname', 'size_mib', 'sets',
            'modules_load', 'firmware', 'wired_interface', 'wifi_interface', 'ddb_onpanic',
            'crash_reserve_mib'}
    check(p.get('schema') == 'emberbsd.recovery-image.v1' and set(p) == keys, 'invalid profile fields')
    for key in ('label', 'hostname', 'wired_interface'):
        check(re.fullmatch(WORD, p[key]), f'invalid {key}')
    check(p['wifi_interface'] == '' or re.fullmatch(WORD, p['wifi_interface']), 'invalid wifi_interface')
    check(re.fullmatch(r'[0-9]+(\.[0-9]+)+', p['kernel_version']), 'invalid kernel_version')
    check(p['arch'] == 'x86_64', 'only x86_64 is supported')
    check(type(p['size_mib']) is int and 512 <= p['size_mib'] <= 1536, 'size_mib must be 512..1536')
    check(type(p['crash_reserve_mib']) is int and 64 <= p['crash_reserve_mib'] < p['size_mib'],
          'invalid crash_reserve_mib')
    check(p['ddb_onpanic'] in (0, 1), 'ddb_onpanic must be 0 or 1')
    check(set(p['sets']) <= set(ALLOWED_SETS) and {'base', 'etc', 'rescue'} <= set(p['sets']),
          'sets must include base, etc and rescue')
    for key in ('modules_load', 'firmware'):
        check(isinstance(p[key], list) and all(re.fullmatch(WORD, v) for v in p[key]), f'invalid {key}')
    return p


def set_hashes(directory, names):
    """Check each selected set against the release SHA512 manifest."""
    manifest = {}
    for line in (directory / 'SHA512').read_text().splitlines():
        m = re.fullmatch(r'SHA512 \((.+)\) = ([0-9a-f]{128})', line)
        if m:
            manifest[m.group(1)] = m.group(2)
    result = {}
    for name in names:
        archive = directory / f'{name}.tar.xz'
        check(archive.name in manifest, f'{archive.name} is not in SHA512')
        check(digest(archive, 'sha512') == manifest[archive.name], f'SHA512 mismatch: {archive.name}')
        result[name] = digest(archive)
    return result


def elf_symbol_offset(data, name):
    """Return the file offset and size of a data symbol in an ELF64 LE image."""
    check(data[:4] == b'\x7fELF' and data[4] == 2 and data[5] == 1, 'kernel is not ELF64 little-endian')
    shoff, = struct.unpack_from('<Q', data, 0x28)
    shentsize, shnum = struct.unpack_from('<HH', data, 0x3a)
    sections = [struct.unpack_from('<IIQQQQIIQQ', data, shoff + i * shentsize) for i in range(shnum)]
    found = []
    for section in sections:
        if section[1] != 2:  # SHT_SYMTAB
            continue
        strings = sections[section[6]][4]
        for offset in range(section[4], section[4] + section[5], section[9]):
            st_name, _, _, shndx, value, size = struct.unpack_from('<IBBHQQ', data, offset)
            start = strings + st_name
            if data[start:start + len(name) + 1] != name.encode() + b'\0':
                continue
            check(0 < shndx < len(sections) and sections[shndx][1] == 1, f'{name} is not in a loaded data section')
            target = sections[shndx]
            found.append((target[4] + value - target[3], size))
    check(len(found) == 1, f'kernel has no single symbol {name}; a symbol table is required')
    return found[0]


def patch_ddb_onpanic(path, value):
    """Set the boot default of ddb.onpanic.  sysctl.conf applies too late for an early panic."""
    data = bytearray(path.read_bytes())
    offset, size = elf_symbol_offset(data, 'db_onpanic')
    check(size == 4, 'unexpected db_onpanic size')
    before, = struct.unpack_from('<i', data, offset)
    check(before in (0, 1), f'unexpected db_onpanic value {before}')
    struct.pack_into('<i', data, offset, value)
    path.write_bytes(data)
    return before


def private_input(path, what):
    path = Path(path).resolve()
    check(path.exists(), f'missing {what}: {path}')
    check(not path.is_relative_to(SRC), f'keep {what} outside the source tree')
    return path


def public_keys(path):
    keys = [line for line in path.read_text().splitlines() if line.strip() and not line.startswith('#')]
    check(keys and all(re.match(r'(ssh-(ed25519|rsa)|ecdsa-sha2-nistp\d+) [A-Za-z0-9+/=]+( .*)?$', k)
                       for k in keys), 'authorized keys must be plain public keys without options')
    return ''.join(k + '\n' for k in keys)


def host_key(directory):
    """Keep one host identity per device across image rebuilds."""
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    key = directory / 'ssh_host_ed25519_key'
    if not key.exists():
        run('ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-C', 'recovery-host', '-f', key)
    check(Path(str(key) + '.pub').is_file(), 'missing host public key')
    return key


def config_files(p, rc_conf, sshd_config, wifi):
    """Return the text of each configuration file that differs from the etc set."""
    fstab = (f'NAME={p["label"]}\t/\tffs\trw,log\t1 1\n'
             'kernfs\t\t/kern\tkernfs\trw\n'
             'ptyfs\t\t/dev/pts\tptyfs\trw\n'
             'procfs\t\t/proc\tprocfs\trw\n'
             'tmpfs\t\t/var/shm\ttmpfs\trw,-m1777,-sram%25\n')
    check(len(re.findall(r'^rc_configured=NO$', rc_conf, re.M)) == 1, 'unexpected rc.conf in the etc set')
    settings = ['rc_configured=YES', f'hostname={p["hostname"]}',
                # recovery_dump selects the dump device.  Recovery never swaps.
                'no_swap=YES',
                # The console needs no interaction and the root check never stops at a shell.
                'fsck_flags=-y', 'update_motd=NO', 'resize_root=NO', 'resize_gpt=NO', 'resize_disklabel=NO',
                'savecore=YES', 'savecore_flags="-z"',
                'dhcpcd=YES', 'dhcpcd_flags="-q -b"', 'mdnsd=YES',
                'sshd=YES', 'sshd_key_types="ed25519"', 'ntpd=YES',
                'postfix=NO', 'inetd=NO', 'makemandb=NO', 'ember_update=NO']
    if wifi:
        settings += ['wpa_supplicant=YES',
                     f'wpa_supplicant_flags="-B -s -i {p["wifi_interface"]} -c /etc/wpa_supplicant.conf"']
    rc_conf = re.sub(r'^rc_configured=NO$', '\n'.join(settings), rc_conf, flags=re.M)
    # sshd uses the first value of each option.
    sshd_config = ('# EmberBSD recovery: developer keys only.\n'
                   'PermitRootLogin prohibit-password\n'
                   'PasswordAuthentication no\n'
                   'KbdInteractiveAuthentication no\n'
                   'HostKey /etc/ssh/ssh_host_ed25519_key\n' + sshd_config)
    motd = ('\n*** EmberBSD RECOVERY environment ***\n\n'
            'This system is not the working installation.\n'
            'The other disks are not mounted.  Run fsck_ffs before you mount them.\n'
            'A crash dump of the working system is saved to /var/crash if space permits.\n'
            f'Recovery root: GPT label {p["label"]}.\n\n')
    files = {'etc/fstab': (fstab, 0o644), 'etc/rc.conf': (rc_conf, 0o644),
             'etc/ssh/sshd_config': (sshd_config, 0o644), 'etc/motd': (motd, 0o644),
             'etc/motd.recovery': (motd, 0o644), 'etc/rc.d/recovery_dump': (DUMP_SCRIPT, 0o555),
             'var/crash/minfree': (f'{p["crash_reserve_mib"] * 1024}\n', 0o644)}
    if p['modules_load']:
        files['etc/modules.conf'] = (''.join(m + '\n' for m in p['modules_load']), 0o644)
    return files


def put(stage, rel, data, mode):
    path = stage / rel
    check(path.parent.resolve().is_relative_to(stage.resolve()), f'path leaves the stage: {rel}')
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.is_symlink() or path.exists():
        path.unlink()
    path.write_bytes(data.encode() if isinstance(data, str) else data)
    os.chmod(path, mode)
    os.chown(path, 0, 0)


def build(args):
    p = load_profile(args.profile, args.hostname)
    check(os.geteuid() == 0 and sys.platform.startswith('netbsd'), 'run as root on EmberBSD')
    sets = args.sets.resolve()
    keys = public_keys(private_input(args.authorized_keys, 'authorized keys'))
    wifi = None
    if args.wifi_conf:
        check(p['wifi_interface'], 'the profile has no Wi-Fi interface')
        wifi = private_input(args.wifi_conf, 'Wi-Fi configuration').read_bytes()
        check(b'network=' in wifi, 'Wi-Fi configuration has no network block')
    host_keys = args.host_key_dir.resolve()
    check(not host_keys.is_relative_to(SRC), 'keep the host key outside the source tree')
    output = args.output.resolve()
    check(not output.exists() or not any(output.iterdir()), 'select a new or empty output directory')
    modules = dict(item.split('=', 1) for item in args.module)
    firmware = {Path(d).name: Path(d) for d in args.firmware}
    check(set(firmware) == set(p['firmware']), 'firmware directories differ from the profile')
    kernel_bytes = args.kernel.read_bytes()
    check(re.search(rb'EmberBSD:' + args.kernel_commit.encode() + rb'\n?\x00', kernel_bytes),
          'kernel does not carry the stated commit')
    check(f' {p["kernel_version"]} '.encode() in kernel_bytes, 'kernel version differs from the profile')
    hashes = set_hashes(sets, p['sets'])

    os.umask(0o022)
    output.mkdir(mode=0o700, parents=True, exist_ok=True)
    stage = output / 'stage'
    stage.mkdir()
    for name in p['sets']:
        run('tar', '-xpf', sets / f'{name}.tar.xz', '-C', stage)
    run('sh', 'MAKEDEV', 'all', cwd=stage / 'dev')

    kernel = stage / 'netbsd'
    put(stage, 'netbsd', kernel_bytes, 0o755)
    onpanic_before = patch_ddb_onpanic(kernel, p['ddb_onpanic'])

    module_dir = Path('stand/amd64') / p['kernel_version'] / 'modules'
    check((stage / module_dir).is_dir(), 'the module set differs from the kernel version')
    for name, source in modules.items():
        check(name in p['modules_load'], f'module {name} is not in the profile')
        put(stage, module_dir / name / f'{name}.kmod', Path(source).read_bytes(), 0o444)
    for name in p['modules_load']:
        check((stage / module_dir / name / f'{name}.kmod').is_file(), f'missing module: {name}')
    for name, source in firmware.items():
        files = sorted(f for f in source.iterdir() if f.is_file())
        check(files, f'empty firmware directory: {source}')
        for f in files:
            put(stage, Path('libdata/firmware') / name / f.name, f.read_bytes(), 0o444)

    etc = stage / 'etc'
    configured = config_files(p, (etc / 'rc.conf').read_text(), (etc / 'ssh/sshd_config').read_text(), wifi)
    for rel, (data, mode) in configured.items():
        put(stage, rel, data, mode)
    check(re.search(r'^ddb\.onpanic\??=0$', (etc / 'sysctl.conf').read_text(), re.M) or p['ddb_onpanic'],
          'sysctl.conf does not keep ddb.onpanic=0')
    if wifi:
        put(stage, 'etc/wpa_supplicant.conf', wifi, 0o600)
    (stage / 'root/.ssh').mkdir(mode=0o700, exist_ok=True)
    os.chmod(stage / 'root/.ssh', 0o700)
    put(stage, 'root/.ssh/authorized_keys', keys, 0o600)
    key = host_key(host_keys)
    put(stage, 'etc/ssh/ssh_host_ed25519_key', key.read_bytes(), 0o600)
    put(stage, 'etc/ssh/ssh_host_ed25519_key.pub', Path(str(key) + '.pub').read_bytes(), 0o644)
    for name in ('kern', 'proc', 'mnt', 'altroot', 'dev/pts', 'var/shm'):
        (stage / name).mkdir(exist_ok=True)
    for tool in TOOLS:
        check((stage / tool).is_file(), f'missing recovery tool: {tool}')
    check((stage / 'rescue/sh').is_file(), 'missing /rescue')

    image = output / f'{p["label"]}.ffs'
    run('makefs', '-t', 'ffs', '-B', 'le', '-s', f'{p["size_mib"]}m',
        '-o', 'version=2,bsize=16384,fsize=2048,density=8192', image, stage)
    os.chmod(image, 0o600)
    run('fsck_ffs', '-f', '-n', '-F', image)
    used = run('du', '-sk', stage, capture_output=True, text=True).stdout.split()[0]
    fingerprint = run('ssh-keygen', '-l', '-f', str(key) + '.pub', capture_output=True, text=True).stdout.split()[1]
    receipt = dict(schema='emberbsd.recovery-image-receipt.v1', profile=p, image=image.name,
                   size=image.stat().st_size, sha256=digest(image), content_kib=int(used),
                   kernel_commit=args.kernel_commit, kernel_input_sha256=hashlib.sha256(kernel_bytes).hexdigest(),
                   kernel_image_sha256=digest(kernel), ddb_onpanic_before=onpanic_before, sets=hashes,
                   modules={n: digest(stage / module_dir / n / f'{n}.kmod') for n in p['modules_load']},
                   wifi=bool(wifi), host_key_fingerprint=fingerprint)
    (output / 'receipt.json').write_text(json.dumps(receipt, indent=1, sort_keys=True) + '\n')
    if not args.keep_stage:
        run('chflags', '-R', '0', stage)
        shutil.rmtree(stage)
    print(f'{image}\n{receipt["size"]} bytes\nSHA256 {receipt["sha256"]}\nhost key {fingerprint}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile', required=True, type=Path)
    parser.add_argument('--hostname', help='device name in place of the profile value')
    parser.add_argument('--sets', required=True, type=Path, help='release binary/sets directory with SHA512')
    parser.add_argument('--kernel', required=True, type=Path, help='ELF kernel with a symbol table')
    parser.add_argument('--kernel-commit', required=True)
    parser.add_argument('--module', action='append', default=[], metavar='NAME=FILE')
    parser.add_argument('--firmware', action='append', default=[], metavar='DIRECTORY')
    parser.add_argument('--authorized-keys', required=True, type=Path)
    parser.add_argument('--host-key-dir', required=True, type=Path)
    parser.add_argument('--wifi-conf', type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--keep-stage', action='store_true')
    args = parser.parse_args()
    try:
        build(args)
    except (BuildError, ValueError, KeyError, OSError, subprocess.SubprocessError, struct.error) as exc:
        parser.exit(1, f'Cannot build recovery image: {exc}\n')


if __name__ == '__main__':
    main()
