#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Run the real ESP32-S31 NOR read and window functions with a modeled NOR."""
import argparse
import os
from pathlib import Path
import subprocess
import sys

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--source', required=True, type=Path, help='OS source tree')
p.add_argument('--host-prefix', required=True, type=Path)
p.add_argument('--work', required=True, type=Path)
a = p.parse_args()
host = a.host_prefix.resolve(strict=True)
cc = (host / 'bin/clang').resolve(strict=True)
ld = (host / 'bin' / ('ld64.lld' if sys.platform == 'darwin' else 'ld.lld')).resolve(strict=True)
if not cc.is_relative_to(host) or not ld.is_relative_to(host):
    p.error('compiler and linker must be in the host prefix')
env = dict(os.environ, PATH=os.pathsep.join((str(host / 'bin'), str(host / 'gnu/bin'))))
src = (a.source / 'sys/arch/riscv/espressif/esp32s31_flash.c').read_text()


def extract(name):
    pos = src.index('\n' + name + '(')
    start = src.rfind('\nstatic ', 0, pos)
    return src[start + 1:src.index('\n}', pos) + 2] + '\n'


prefix = r'''
#include <assert.h>
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define S31_FLASH_MAX_TRANSFER 4096
#define S31_FLASH_WRITE_ALIGN 4
#define S31_SBI_FLASH_READ 1
#define BUS_DMASYNC_PREREAD 1
#define BUS_DMASYNC_POSTREAD 2
#define BUS_SPACE_MAP_LINEAR 1
#define BUS_SPACE_MAP_CACHEABLE 2
#define S31_FLASH_INFO_WINDOW 4
#define NOR_SIZE 0x10000
typedef int64_t flash_off_t;
typedef unsigned long bus_addr_t, bus_size_t;
typedef int bus_space_tag_t, kmutex_t;
typedef const uint8_t *bus_space_handle_t;
typedef struct esp32s31_flash_softc *device_t;
struct fdt_attach_args { int faa_phandle; bus_space_tag_t faa_bst; };
struct esp32s31_flash_softc {
    device_t sc_dev; kmutex_t sc_lock; void *sc_buf; uint32_t sc_size;
    const uint8_t *sc_window; bus_space_tag_t sc_bst;
    bus_space_handle_t sc_bsh; bus_size_t sc_window_size;
};
static uint8_t nor[NOR_SIZE], window[NOR_SIZE], bounce[4096];
static bool reported;
static int calls, maps, locked;
static bool ever_mapped;
static device_t device_private(device_t d) { return d; }
static void mutex_enter(kmutex_t *m) { (void)m; assert(!locked); locked = 1; }
static void mutex_exit(kmutex_t *m) { (void)m; assert(locked); locked = 0; }
static void esp32s31_flash_dma_sync(device_t sc, size_t n, int op) { (void)sc; (void)n; (void)op; }
static int esp32s31_flash_call(device_t sc, long func, uint32_t off, uint32_t len) {
    assert(func == S31_SBI_FLASH_READ && locked && off % 4 == 0 && len % 4 == 0);
    calls++; memcpy(sc->sc_buf, nor + off, len); return 0;
}
static int esp32s31_flash_info(device_t sc, uint32_t selector, uint32_t *value) {
    (void)sc; assert(selector == S31_FLASH_INFO_WINDOW);
    if (!reported) return EOPNOTSUPP;
    *value = 0x40000000; return 0;
}
static int bus_space_map(bus_space_tag_t t, bus_addr_t a, bus_size_t s, int f, bus_space_handle_t *h) {
    (void)t; assert(a == 0x40000000 && s == NOR_SIZE && f == 3); maps++; ever_mapped = true; *h = window; return 0;
}
static void bus_space_unmap(bus_space_tag_t t, bus_space_handle_t h, bus_size_t s) {
    (void)t; assert(h == window && s == NOR_SIZE); maps--;
}
static const void *bus_space_vaddr(bus_space_tag_t t, bus_space_handle_t h) { (void)t; return h; }
#define aprint_error_dev(d, ...) ((void)(d))
#define aprint_normal_dev(d, ...) ((void)(d))
#define aprint_debug_dev(d, ...) ((void)(d))
'''
suffix = r'''
static void check(device_t sc, flash_off_t off, size_t len) {
    static uint8_t out[NOR_SIZE + 1];
    size_t done = 99;
    memset(out, 0xee, sizeof(out));
    assert(esp32s31_flash_read(sc, off, len, &done, out) == 0 && done == len && !locked);
    assert(memcmp(out, nor + off, len) == 0 && out[len] == 0xee);
}
static void check_all(device_t sc) {
    for (flash_off_t off = 0x1ffd; off < 0x2004; off++)
        for (size_t len = 0; len < 12; len++)
            check(sc, off, len);
    check(sc, 0, NOR_SIZE); check(sc, NOR_SIZE - 1, 1); check(sc, NOR_SIZE, 0);
    uint8_t byte; size_t done = 1;
    assert(esp32s31_flash_read(sc, NOR_SIZE, 1, &done, &byte) == EINVAL && done == 0);
    assert(esp32s31_flash_read(sc, -1, 1, &done, &byte) == EINVAL);
    assert(esp32s31_flash_read(sc, 1, NOR_SIZE, &done, &byte) == EINVAL);
}
int main(void) {
    struct esp32s31_flash_softc sc = { .sc_buf = bounce, .sc_size = NOR_SIZE };
    struct fdt_attach_args faa = { 0, 0 };
    sc.sc_dev = &sc;
    for (size_t i = 0; i < NOR_SIZE; i++) nor[i] = (uint8_t)(i * 31 + (i >> 8));

    /* Do not touch the window, also not to map it, when it is not reported. */
    reported = false; calls = 0; ever_mapped = false;
    esp32s31_flash_map_window(&sc, &faa);
    assert(sc.sc_window == NULL && !ever_mapped && calls == 0);
    /* A window with other contents is not used. */
    reported = true; memset(window, 0xff, sizeof(window));
    esp32s31_flash_map_window(&sc, &faa);
    assert(sc.sc_window == NULL && maps == 0 && ever_mapped);
    calls = 0; check_all(&sc); assert(calls > 0);

    /* The mapped window serves all reads. */
    memcpy(window, nor, sizeof(window));
    esp32s31_flash_map_window(&sc, &faa);
    assert(sc.sc_window == window && maps == 1);
    calls = 0; check_all(&sc); assert(calls == 0);
    esp32s31_flash_unmap_window(&sc); esp32s31_flash_unmap_window(&sc);
    assert(sc.sc_window == NULL && maps == 0);
    puts("PASS ESP32-S31 NOR window selection, reads and fallback");
    return 0;
}
'''
defines = ''.join(line + '\n' for line in src.splitlines() if line.startswith('#define S31_FLASH_PROBE_'))
code = prefix + defines + ''.join(extract('esp32s31_flash_' + n) for n in ('read', 'map_window', 'unmap_window')) + suffix
a.work.mkdir(parents=True, exist_ok=True)
cfile, exe = a.work / 'flash-window.c', a.work / 'flash-window'
cfile.write_text(code)
subprocess.run([str(cc), '-fuse-ld=lld', '-std=c11', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                str(cfile), '-o', str(exe)], env=env, check=True)
subprocess.run([str(exe)], env=env, check=True)
