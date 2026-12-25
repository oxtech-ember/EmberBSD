#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Ask a local SNTP server with rdate -n: good, wrong and missing answers."""
import argparse
from pathlib import Path
import socket
import subprocess
import tempfile
import threading
import time

SHIM = '''
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/types.h>
#define logwtmp(a, b, c) ((void)0)
#define getprogname() "rdate"
#define settimeofday(tv, tz) (printf("set %lld.%06ld\\n", (long long)(tv)->tv_sec, (long)(tv)->tv_usec), 0)
#define adjtime(tv, old) (printf("adjust %lld.%06ld\\n", (long long)(tv)->tv_sec, (long)(tv)->tv_usec), 0)
#ifdef __linux__
#include <sys/random.h>
#define arc4random_buf(p, n) ((void)!getrandom((p), (n), 0))
#endif
'''


def stamp(seconds):
    whole = int(seconds)
    return ((whole + 2208988800) % 2**32).to_bytes(4, 'big') + int((seconds - whole) * 2**32).to_bytes(4, 'big')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--clang', type=Path, required=True)
    args = parser.parse_args()
    server = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    server.bind(('127.0.0.1', 0))
    reply = [None]

    def serve():
        while True:
            message, peer = server.recvfrom(100)
            assert len(message) == 48 and message[0] == 0x23
            answer = reply[0](message)
            if answer is not None:
                server.sendto(answer, peer)

    threading.Thread(target=serve, daemon=True).start()
    with tempfile.TemporaryDirectory() as directory:
        code, program = Path(directory, 'rdate.c'), Path(directory, 'rdate')
        text = (args.source / 'usr.sbin/rdate/rdate.c').read_text()
        assert text.count('#define NTP_PORT\t"123"') == 1 and text.count('#include <util.h>') == 1
        text = text.replace('#define NTP_PORT\t"123"', f'#define NTP_PORT "{server.getsockname()[1]}"')
        text = text.replace('#include <util.h>', '#include "shim.h"')
        code.write_text(text)
        Path(directory, 'shim.h').write_text(SHIM)
        subprocess.run([args.clang, '-Wall', '-Wextra', '-Werror', '-D_GNU_SOURCE', '-Dlint', code, '-o', program], check=True)

        def rdate(answer, *flags):
            reply[0] = answer
            return subprocess.run([program, '-4n', *flags, '127.0.0.1'], capture_output=True, text=True)

        def good(message, shift=0.0, first=0x24, stratum=2, origin=None):
            now = stamp(time.time() + shift)
            return bytes([first, stratum]) + bytes(22) + (origin or message[40:48]) + now + now

        for shift in (0, 1000.25, -500000000.75, 2.5e9 - time.time()):
            result = rdate(lambda m: good(m, shift), '-s')
            word, value = result.stdout.split()
            assert result.returncode == 0 and word == 'set', result
            assert abs(float(value) - time.time() - shift) < 0.5, (shift, value)
        for shift in (3.5, -3.5):
            word, value = rdate(lambda m: good(m, shift), '-as').stdout.split()
            seconds, fraction = value.split('.')
            assert word == 'adjust' and abs(int(seconds) + int(fraction) / 1e6 - shift) < 0.1, value
        assert 'set' not in rdate(good, '-p').stdout
        for bad in (lambda m: good(m, first=0xe4), lambda m: good(m, first=0x23), lambda m: good(m, stratum=0),
                    lambda m: good(m, stratum=16), lambda m: good(m, origin=bytes(8)), lambda m: good(m)[:40],
                    lambda m: good(m)[:40] + bytes(8),
                    lambda m: None):
            result = rdate(bad, '-s')
            assert result.returncode == 1 and result.stdout == '', result
    print('PASS rdate SNTP')


if __name__ == '__main__':
    main()
