#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Scenarios for the set delta: the rebuilt stream must equal the release."""

import gzip
import hashlib
import importlib.util
import io
import lzma
import os
import random
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path

DRIVER, TOOL, WORK = sys.argv[1], sys.argv[2], Path(sys.argv[3])
spec = importlib.util.spec_from_file_location('ember_set_delta', TOOL)
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)

FULL, DONE, FAILED = 0, 1, -1
checks = 0


def check(name, condition, note=''):
    global checks
    checks += 1
    if not condition:
        raise SystemExit(f'FAIL: {name} {note}')
    print('ok  ', name)


def noise(seed, size):
    return random.Random(seed).randbytes(size)


def edit(data, where):
    """A small change in the middle, as a rebuild of a program makes."""
    return data[:where] + b'changed bytes' + data[where + 13:]


def releases():
    """Three releases of one set, as name -> content."""
    one = {f'./usr/bin/tool{i}': noise(i, 40000 + i) for i in range(30)}
    one['./bin/['] = noise('[', 9000)
    one['./lib/libx.so.1.0'] = noise('lib', 120000)
    one['./etc/release'] = b'release one\n'
    one['./usr/share/empty'] = b''
    one['./usr/share/gone'] = noise('gone', 2000)
    one['./netbsd'] = noise('kernel', 600000)
    one['./modules/if_x.kmod'] = noise('module', 30000)
    one['./' + 'deep/' * 30 + 'name'] = noise('deep', 3000)

    two = dict(one)
    two['./usr/bin/tool3'] = edit(one['./usr/bin/tool3'], 1000)
    two['./netbsd'] = edit(one['./netbsd'], 300000)
    two['./etc/release'] = b'release two\n'

    three = dict(two)
    three['./usr/bin/tool7'] = edit(two['./usr/bin/tool7'], 20000)
    three['./netbsd'] = edit(two['./netbsd'], 5000)
    three['./modules/if_x.kmod'] = edit(one['./modules/if_x.kmod'], 500)
    three['./etc/release'] = b'release three\n'
    del three['./lib/libx.so.1.0'], three['./usr/share/gone']
    three['./lib/libx.so.1.1'] = edit(one['./lib/libx.so.1.0'], 60000)
    three['./usr/bin/moved'] = one['./usr/bin/tool9']
    three['./usr/bin/new'] = noise('new', 25000)
    return one, two, three


def archive(path, tree, stamp):
    buffer = io.BytesIO()
    with tarfile.open(fileobj=buffer, mode='w', format=tarfile.PAX_FORMAT) as tar:
        directory = tarfile.TarInfo('./usr')
        directory.type, directory.mode, directory.mtime = tarfile.DIRTYPE, 0o755, stamp
        tar.addfile(directory)
        for name, data in sorted(tree.items()):
            member = tarfile.TarInfo(name)
            member.size, member.mtime, member.mode = len(data), stamp, 0o555
            member.pax_headers = {'SCHILY.fflags': 'uchg'} if name == './netbsd' else {}
            tar.addfile(member, io.BytesIO(data))
        link = tarfile.TarInfo('./usr/bin/link')
        link.type, link.linkname, link.mtime = tarfile.SYMTYPE, 'tool0', stamp
        tar.addfile(link)
        hard = tarfile.TarInfo('./usr/bin/hard')
        hard.type, hard.linkname, hard.mtime = tarfile.LNKTYPE, './usr/bin/tool0', stamp
        tar.addfile(hard)
    path.write_bytes(lzma.compress(buffer.getvalue(), preset=0))
    return buffer.getvalue()


def install(root, tree, modules='stand/modules'):
    """The files of the running system that the reader can take."""
    shutil.rmtree(root, ignore_errors=True)
    for name, data in tree.items():
        relative = name[2:]
        if relative.startswith('modules/'):
            module = relative[8:-5]
            relative = f'{modules}/{module}/{module}.kmod'
        path = root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)


class Release:
    def __init__(self, name, olds, block=4096, new='three'):
        self.directory = WORK / name
        self.directory.mkdir(parents=True)
        new = WORK / 'sets' / f'{new}.tar.xz'
        index, pack, self.description = tool.build(
            new, [WORK / 'sets' / f'{old}.tar.xz' for old in olds], 3, block)
        (self.directory / 'index').write_bytes(index)
        (self.directory / 'pack').write_bytes(pack)
        self.pack = pack

    def apply(self, root, cache, budget=None, set_sha=None, set_size=None, index=None,
              pack=None, keep=False, reserve=0):
        output = self.directory / 'out.tar.gz'
        if not keep:
            output.unlink(missing_ok=True)
        command = [DRIVER, index or self.directory / 'index', pack or self.directory / 'pack',
                   set_sha or self.description['set']['sha256'],
                   str(set_size or self.description['set']['size']), 'boot', str(root),
                   str(cache), str(output), 'stand/modules']
        if budget is not None:
            command.append(str(budget))
        text = subprocess.run(command, check=True, capture_output=True, text=True,
                              env={**os.environ, 'SETDELTA_RESERVE': str(reserve)}).stdout
        stats = {key: int(value) for key, value in (item.split('=') for item in text.split())}
        stats['output'] = gzip.decompress(output.read_bytes()) if output.exists() else None
        return stats


def main():
    (WORK / 'sets').mkdir(parents=True)
    one, two, three = releases()
    archive(WORK / 'sets' / 'one.tar.xz', one, 1000)
    archive(WORK / 'sets' / 'two.tar.xz', two, 2000)
    target = archive(WORK / 'sets' / 'three.tar.xz', three, 3000)
    release = Release('release', ['two', 'one'])
    size = release.description['set']['size']
    root = WORK / 'root'
    cache = WORK / 'cache'

    def run(name, tree, expected=DONE, **options):
        install(root, tree)
        shutil.rmtree(cache, ignore_errors=True)
        result = release.apply(root, cache, **options)
        check(name, result['result'] == expected, str({k: v for k, v in result.items()
                                                      if k != 'output'}))
        if expected == DONE:
            check(name + ': stream equals the release', result['output'] == target)
        else:
            check(name + ': no output', result['output'] is None)
        return result

    step = run('one release behind', two)
    check('only changes arrive', step['downloaded'] < size // 10 and step['patched'] >= 3,
          f"{step['downloaded']} of {size}")
    skip = run('two releases behind', one)
    check('a skipped release uses older patches', skip['downloaded'] < size // 5 and
          skip['patched'] >= 4, f"{skip['downloaded']} of {size}")
    current = run('already current', three)
    check('nothing to fetch', current['downloaded'] == 0 and current['patched'] == 0)

    changed = dict(two)
    changed['./netbsd'] = b'the owner installed another kernel'
    changed['./usr/bin/tool1'] = noise('other', 40001)
    del changed['./usr/bin/tool2']
    local = run('changed and missing local files', changed)
    check('whole files replace them', local['whole'] >= 4, str(local['whole']))

    run('a system that shares nothing', {'./other': b'x'}, expected=FULL,
        set_size=size // 2)
    run('a delta larger than the archive', two, expected=FULL, set_size=1000)
    run('an index of another set', two, expected=FULL, set_sha='0' * 64)

    broken = WORK / 'broken-index'
    data = (release.directory / 'index').read_bytes()
    broken.write_bytes(data[:len(data) // 2])
    run('a truncated index', two, expected=FULL, index=broken)

    # Damage the first patch block that the server delivers.
    damaged = WORK / 'damaged-pack'
    content = bytearray(release.pack)
    content[10] ^= 1
    damaged.write_bytes(content)
    bad = run('a damaged patch on the server', two, pack=damaged)
    check('the whole file replaces the patch', bad['whole'] >= 1 and
          bad['patched'] < step['patched'], str(bad['whole']))
    damaged.write_bytes(bytes(b ^ 1 for b in release.pack))
    run('a pack that is wrong everywhere', two, expected=FULL, pack=damaged)

    # Cut the transport, then continue with what arrived.
    install(root, changed)
    shutil.rmtree(cache, ignore_errors=True)
    complete = release.apply(root, cache)['downloaded']
    shutil.rmtree(cache)
    cut = release.apply(root, cache, budget=complete // 2)
    check('a lost connection stops the delta', cut['result'] == FAILED and cut['output'] is None)
    resumed = release.apply(root, cache)
    check('the next attempt continues', resumed['result'] == DONE and resumed['output'] == target
          and resumed['cached'] > 0 and resumed['downloaded'] + resumed['cached'] >= complete
          and resumed['downloaded'] < complete,
          f"{resumed['downloaded']} + {resumed['cached']} of {complete}")

    # A power cut leaves a torn block in the cache.
    blocks = sorted(cache.iterdir())
    blocks[0].write_bytes(blocks[0].read_bytes()[:100])
    blocks[1].write_bytes(b'\0' * blocks[1].stat().st_size)
    again = release.apply(root, cache)
    check('torn cache blocks are fetched again', again['result'] == DONE and
          again['output'] == target and 0 < again['downloaded'] < complete,
          str(again['downloaded']))

    install(root, two)
    shutil.rmtree(cache, ignore_errors=True)
    tight = release.apply(root, cache, reserve=1 << 62)
    check('too little free space selects the archive', tight['result'] == FULL and
          tight['no_space'] == 1 and tight['downloaded'] == 0 and tight['output'] is None)

    # A file above the patch limit comes whole, also from an index with a patch.
    # A U-Boot slot keeps netbsd.img on the ESP of either slot, not in its root.
    one_boot = {'./netbsd': noise('k', 300000), './netbsd.img': noise('img', 300000)}
    two_boot = {name: edit(data, 100000) for name, data in one_boot.items()}
    archive(WORK / 'sets' / 'uboot-one.tar.xz', one_boot, 1000)
    wanted = archive(WORK / 'sets' / 'uboot-two.tar.xz', two_boot, 2000)
    uboot = Release('uboot', ['uboot-one'], 4096, 'uboot-two')
    for slot in ('boot', 'boot/os-b'):
        install(root, one_boot)
        (root / slot).mkdir(parents=True)
        (root / 'netbsd.img').rename(root / slot / 'netbsd.img')
        # The other slot holds another image.
        other = root / ('boot/os-b' if slot == 'boot' else 'boot')
        other.mkdir(parents=True, exist_ok=True)
        (other / 'netbsd.img').write_bytes(noise('other', 1000))
        shutil.rmtree(cache, ignore_errors=True)
        result = uboot.apply(root, cache)
        check(f'the kernel image on the ESP in {slot} is patched', result['result'] == DONE and
              result['patched'] == 2 and result['whole'] == 0 and result['output'] == wanted,
              str({k: v for k, v in result.items() if k != 'output'}))

    # The archive of this test stores the repeats, the pack frame does not.
    big = noise('big', 1 << 20) * 97
    first, second = {'./usr/lib/big': big}, {'./usr/lib/big': edit(big, 1 << 20)}
    archive(WORK / 'sets' / 'big-one.tar.xz', first, 1000)
    wanted = archive(WORK / 'sets' / 'big-two.tar.xz', second, 2000)
    capped = Release('capped', ['big-one'], 65536, 'big-two')
    check('no patch above the limit', capped.description['with_sources'] == 0)
    limit, tool.MAX_PATCHED = tool.MAX_PATCHED, 128 << 20
    forced = Release('forced', ['big-one'], 65536, 'big-two')
    tool.MAX_PATCHED = limit
    check('the other tool made a patch', forced.description['with_sources'] == 1)
    install(root, first)
    shutil.rmtree(cache, ignore_errors=True)
    large = forced.apply(root, cache)
    check('the device takes the whole file', large['result'] == DONE and
          large['patched'] == 0 and large['whole'] == 1 and large['output'] == wanted,
          str({k: v for k, v in large.items() if k != 'output'}))

    # No room for the cache or for the output.
    install(root, two)
    shutil.rmtree(cache, ignore_errors=True)
    cache.mkdir()
    cache.chmod(0o500)
    if os.geteuid() != 0:
        full = release.apply(root, cache)
        check('an unwritable cache selects the archive', full['result'] == FULL and
              full['output'] is None)
    cache.chmod(0o700)

    # A file in the place of the output must survive.
    output = release.directory / 'out.tar.gz'
    output.write_bytes(b'keep')
    held = subprocess.run([DRIVER, release.directory / 'index', release.directory / 'pack',
                           release.description['set']['sha256'], str(size), 'boot', str(root),
                           str(cache), str(output), 'stand/modules'],
                          check=True, capture_output=True, text=True).stdout
    check('an existing output is kept', 'result=0' in held and output.read_bytes() == b'keep')
    print(f'{checks} checks passed')


main()
