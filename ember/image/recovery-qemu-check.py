#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# Origin: EmberBSD (AI-assisted).
"""Boot a recovery image in QEMU with UEFI and check it over wired SSH.

Run as root on EmberBSD.  The image stays unchanged: a copy gets a test key.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import time

MIB = 2048  # sectors


def run(*args, **kwargs):
    kwargs.setdefault('check', True)
    return subprocess.run([str(a) for a in args], **kwargs)


def sparse(path, size_mib):
    with open(path, 'wb') as stream:
        stream.truncate(size_mib << 20)


def disk(path, size_mib, parts):
    """Make a GPT file and copy each partition image to its place."""
    sparse(path, size_mib)
    run('gpt', 'create', path)
    start = MIB
    for label, kind, mib, image in parts:
        run('gpt', 'add', '-b', start, '-s', mib * MIB, '-t', kind, '-l', label, path)
        if image:
            run('dd', f'if={image}', f'of={path}', 'bs=1m', f'oseek={start // MIB}', 'conv=notrunc,sparse')
        start += mib * MIB


def free_vnd():
    for line in run('vndconfig', '-l', capture_output=True, text=True).stdout.splitlines():
        m = re.match(r'(vnd\d+): not in use', line)
        if m:
            return m.group(1)
    raise RuntimeError('no free vnd device')


def prepare(args, profile, work):
    run('ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-C', 'qemu-test', '-f', work / 'test-key')
    root = work / 'root.ffs'
    run('cp', args.image, root)
    os.chmod(root, 0o600)
    mount = work / 'mnt'
    mount.mkdir()
    unit = free_vnd()
    run('vndconfig', unit, root)
    try:
        run('mount', f'/dev/{unit}d', mount)
        try:
            with open(mount / 'root/.ssh/authorized_keys', 'a') as keys:
                keys.write((work / 'test-key.pub').read_text())
            host = (mount / 'etc/ssh/ssh_host_ed25519_key.pub').read_text().split()
            (work / 'known_hosts').write_text(f'recovery {host[0]} {host[1]}\n')
            # efiboot reads boot.cfg from the FFS root.  Start the kernel by label, as a slot loader does.
            label = profile['label']
            (mount / 'boot.cfg').write_text(
                f'consdev=com0\nmenu=Recovery:boot NAME={label}:netbsd\ndefault=1\ntimeout=1\n')
            esp = work / 'esp/EFI/BOOT'
            esp.mkdir(parents=True)
            shutil.copyfile(mount / 'usr/mdec/bootx64.efi', esp / 'bootx64.efi')
        finally:
            run('umount', mount)
    finally:
        run('vndconfig', '-u', unit)
    run('makefs', '-t', 'msdos', '-o', 'fat_type=32', '-s', '128m', work / 'esp.img', work / 'esp')
    data = work / 'data'
    data.mkdir()
    (data / 'sample').write_bytes(os.urandom(1 << 20))
    run('makefs', '-t', 'ffs', '-o', 'version=2', '-s', '128m', work / 'data.ffs', data)
    disk(work / 'disk1.img', 4096, [('ESP', 'efi', 128, work / 'esp.img'),
                                    ('swap', 'swap', 1024, None),
                                    (profile['label'], 'ffs', 2048, root),
                                    ('spare-root', 'ffs', 512, None)])
    disk(work / 'disk2.img', 256, [('testdata', 'ffs', 128, work / 'data.ffs'),
                                   ('decoy-swap', 'swap', 64, None)])
    root.unlink()
    shutil.copyfile(args.firmware_vars, work / 'vars.fd')
    return hashlib.sha256((data / 'sample').read_bytes()).hexdigest()


class Guest:
    def __init__(self, args, work):
        self.work = work
        self.ssh = ['ssh', '-i', work / 'test-key', '-p', args.port, '-o', 'BatchMode=yes',
                    '-o', 'StrictHostKeyChecking=yes', '-o', f'UserKnownHostsFile={work / "known_hosts"}',
                    '-o', 'HostKeyAlias=recovery', '-o', 'ConnectTimeout=20',
                    '-o', 'ServerAliveInterval=10', 'root@127.0.0.1']

    def __call__(self, command, timeout=600):
        done = run(*self.ssh, 'PATH=/sbin:/usr/sbin:/bin:/usr/bin; ' + command, check=False,
                   capture_output=True, text=True, errors='replace', timeout=timeout)
        return done.returncode, (done.stdout + done.stderr).strip()

    def wait(self, previous=None, limit=900):
        """Wait for SSH.  After a reset, wait for a new boot time."""
        end = time.monotonic() + limit
        while time.monotonic() < end:
            try:
                status, out = self('sysctl -n kern.boottime', timeout=60)
            except subprocess.TimeoutExpired:
                continue
            if status == 0 and out != previous:
                return out
            time.sleep(5)
        raise RuntimeError(f'no SSH within {limit} s; see {self.work / "serial.log"}')


def checks(guest, profile, data_sha, report):
    def check(name, command, pattern=None):
        status, out = guest(command)
        passed = status == 0 and (pattern is None or re.search(pattern, out, re.M) is not None)
        report.append(dict(name=name, passed=passed, output=out[-1500:]))
        print(f'{"PASS" if passed else "FAIL"} {name}\n    ' + out[-1500:].replace('\n', '\n    '), flush=True)
        return passed

    def wedge(label):
        status, out = guest('for d in $(sysctl -n hw.disknames); do case $d in ld*|sd*|wd*) '
                            'dkctl $d listwedges 2>/dev/null;; esac; done')
        m = re.search(rf'^(dk\d+): {re.escape(label)},', out, re.M)
        return m.group(1) if m else 'missing-wedge'

    check('identity', 'hostname; uname -sr', '^' + re.escape(profile['hostname']) + '$')
    check('wired network', 'ifconfig re0', r'inet 10\.0\.2\.')
    check('ddb.onpanic', 'sysctl -n ddb.onpanic', r'^0$')
    check('root device', 'sysctl -n kern.root_device; mount | head -1', r' on / type ffs .*log')
    check('services', 'for s in sshd dhcpcd mdnsd ntpd; do /etc/rc.d/$s status || exit 1; done')
    check('sshd policy', '/usr/sbin/sshd -T | tr A-Z a-z | '
          'egrep "^(passwordauthentication|kbdinteractiveauthentication|permitrootlogin) "',
          r'^passwordauthentication no$')
    check('motd', 'cat /etc/motd', 'EmberBSD RECOVERY')
    check('tools', 'for t in gpt newfs fsck_ffs dump restore tar pax savecore dd sha256 ember-update dkctl '
          'resize_ffs newfs_msdos ssh; do command -v $t || exit 1; done; ls /usr/libexec/ember-os-slot '
          '/usr/libexec/ember-install-slot /rescue/fsck_ffs')
    check('Wi-Fi module and firmware', 'modstat | grep iwx; ls /libdata/firmware/if_iwx', 'if_iwx')
    check('dump device on the root disk, no swap', 'swapctl -z; swapctl -l; grep -c WARNING /etc/motd; true',
          rf'dump device is {wedge("swap")}\nno swap devices configured\n0$')
    check('free space', 'df -h /; df -i /')
    dk = wedge('testdata')
    check('second disk fsck and read',
          f'fsck_ffs -f -n /dev/r{dk} && mount -r /dev/{dk} /mnt && sha256 -n /mnt/sample; s=$?; umount /mnt; exit $s',
          data_sha)
    dk = wedge('spare-root')
    check('reinstall a root slot',
          f'newfs -O 2 /dev/r{dk} >/dev/null && mount -o log /dev/{dk} /mnt && '
          'tar -cf - -C / etc bin | tar -xpf - -C /mnt && ls /mnt/bin/sh && umount /mnt && '
          f'fsck_ffs -f -n /dev/r{dk}')
    check('GPT edit of the boot disk',
          'd=ld0; i=$(gpt show -l $d | awk \'/spare-root/ {print $3}\'); '
          'gpt label -i $i -l spare-root-2 $d && gpt label -i $i -l spare-root $d && gpt show -l $d; '
          'sysctl kern.securelevel')
    boot = guest('sysctl -n kern.boottime')[1]
    guest('nohup sh -c "sleep 2; reboot -d" >/dev/null 2>&1 &')
    boot = guest.wait(previous=boot)
    check('savecore from test swap', 'ls -l /var/crash; gzip -t /var/crash/netbsd.0.core.gz && '
          'ls /var/crash/netbsd.0.gz')
    if guest('sysctl -w debug.crashme_enable=1 && sysctl -d debug.crashme.panic')[0] == 0:
        guest('nohup sh -c "sleep 2; sysctl -w debug.crashme.panic=1" >/dev/null 2>&1 &')
        guest.wait(previous=boot)
        check('panic reboots without DDB', 'ls /var/crash', r'netbsd\.1\.core\.gz')
    else:
        print('SKIP panic reboots without DDB: the kernel has no crashme panic node')
    check('root after resets', 'mount | head -1; df -h /')
    check('kernel messages', 'grep -iE "module|entropy|error" /var/run/dmesg.boot; true')
    # Two swap partitions on the root disk leave no safe choice.
    boot = guest('sysctl -n kern.boottime')[1]
    guest('i=$(gpt show -l ld0 | awk \'/spare-root/ {print $3}\'); gpt type -i $i -T swap ld0; '
          'nohup sh -c "sleep 2; reboot" >/dev/null 2>&1 &')
    guest.wait(previous=boot)
    check('two swap partitions leave the dump alone', 'swapctl -z; grep WARNING /etc/motd',
          r'no dump device set\nWARNING.*has 2 swap partitions')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--image', required=True, type=Path)
    parser.add_argument('--receipt', required=True, type=Path, help='receipt.json of the image')
    parser.add_argument('--work', required=True, type=Path, help='new directory for disks and logs')
    parser.add_argument('--port', type=int, default=2233)
    parser.add_argument('--accel', default='tcg,thread=multi')
    parser.add_argument('--smp', default='4')
    parser.add_argument('--qemu', default='qemu-system-x86_64')
    parser.add_argument('--firmware-code', default='/usr/pkg/share/qemu/edk2-x86_64-code.fd')
    parser.add_argument('--firmware-vars', default='/usr/pkg/share/qemu/edk2-i386-vars.fd')
    args = parser.parse_args()
    profile = json.loads(args.receipt.read_text())['profile']
    work = args.work.resolve()
    work.mkdir(mode=0o700)
    data_sha = prepare(args, profile, work)
    drives = []
    for number in (1, 2):
        drives += ['-drive', f'file={work}/disk{number}.img,format=raw,if=none,id=d{number}',
                   '-device', f'nvme,drive=d{number},serial=recovery{number},bootindex={number}']
    report, pid = [], None
    try:
        run(args.qemu, '-machine', 'q35', '-accel', args.accel, '-cpu', 'max', '-smp', args.smp, '-m', '2048',
            '-display', 'none', '-vga', 'std', '-serial', f'file:{work}/serial.log',
            '-drive', f'if=pflash,format=raw,unit=0,readonly=on,file={args.firmware_code}',
            '-drive', f'if=pflash,format=raw,unit=1,file={work}/vars.fd', *drives,
            '-nic', f'user,model=rtl8139,hostfwd=tcp:127.0.0.1:{args.port}-:22',
            '-pidfile', work / 'qemu.pid', '-daemonize')
        pid = int((work / 'qemu.pid').read_text())
        guest = Guest(args, work)
        started = time.monotonic()
        guest.wait()
        print(f'SSH after {time.monotonic() - started:.0f} s', flush=True)
        checks(guest, profile, data_sha, report)
        guest('shutdown -p now')
        for _ in range(60):
            try:
                os.kill(pid, 0)
            except ProcessLookupError:
                pid = None
                break
            time.sleep(5)
    finally:
        if pid is not None:
            os.kill(pid, signal.SIGKILL)
        for name in ('disk1.img', 'disk2.img', 'esp.img', 'data.ffs'):
            (work / name).unlink(missing_ok=True)
        (work / 'report.json').write_text(json.dumps(report, indent=1) + '\n')
    failed = [r['name'] for r in report if not r['passed']]
    print(f'{len(report) - len(failed)} passed, {len(failed)} failed: {failed}')
    sys.exit(1 if failed or not report else 0)


if __name__ == '__main__':
    main()
