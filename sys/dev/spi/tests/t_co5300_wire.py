#!/usr/bin/env python3
"""Check where the CO5300 driver puts its wire buffers."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument('--cc', required=True)
a = p.parse_args()
source = (Path(__file__).resolve().parents[1] / 'co5300.c').read_text()


def function(name):
    match = re.search(r'\nstatic void\n' + name + r'\(.*?\n\}\n', source, re.S)
    assert match, name
    return match.group()


code = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#define CO5300_RUN_ROWS 32
#define KM_SLEEP 0
#define BUS_SPACE_MAP_LINEAR 2
#define __arraycount(x) (sizeof(x) / sizeof((x)[0]))
typedef uintptr_t bus_space_handle_t, bus_addr_t;
typedef size_t bus_size_t;
typedef int bus_space_tag_t;
struct co5300_softc {
	bus_space_tag_t sc_bst;
	int sc_phandle;
	size_t sc_rowbytes;
	uint8_t *sc_wire[2];
	bus_space_handle_t sc_wire_bsh;
	bus_size_t sc_wire_sram;
};
static _Alignas(64) uint8_t sram[0xf000];
static int node, map_error, maps, allocs;
static bus_size_t sram_size;
static int fdtbus_get_phandle(int h, const char *name)
{ (void)h; (void)name; return node; }
static int fdtbus_get_reg(int h, int i, bus_addr_t *addr, bus_size_t *size)
{ assert(h == node && i == 0); *addr = (uintptr_t)sram; *size = sram_size; return 0; }
static int bus_space_map(int t, bus_addr_t addr, bus_size_t n, int flags,
    bus_space_handle_t *h)
{
	(void)t; (void)n;
	assert(flags == BUS_SPACE_MAP_LINEAR);
	if (map_error == 0) { maps++; *h = addr; }
	return map_error;
}
static void *bus_space_vaddr(int t, bus_space_handle_t h) { (void)t; return (void *)h; }
static void bus_space_unmap(int t, bus_space_handle_t h, bus_size_t n)
{ (void)t; assert(h == (uintptr_t)sram && n == sram_size); maps--; }
static void *kmem_alloc(size_t n, int f) { (void)f; allocs++; return malloc(n); }
static void kmem_free(void *v, size_t n)
{ assert(n == CO5300_RUN_ROWS * 960); allocs--; free(v); }
''' + function('co5300_alloc_wire') + function('co5300_free_wire') + r'''
static void check(int n, bus_size_t size, int error, int in_sram)
{
	struct co5300_softc sc = { .sc_rowbytes = 960 };

	node = n; sram_size = size; map_error = error;
	co5300_alloc_wire(&sc);
	assert(maps == in_sram && allocs == (in_sram ? 0 : 2));
	if (in_sram)
		assert(sc.sc_wire[0] == sram && sc.sc_wire[1] == sram + 30720);
	co5300_free_wire(&sc);
	assert(maps == 0 && allocs == 0);
}
int main(void)
{
	check(5, sizeof(sram), 0, 1);
	check(5, sizeof(sram) - 1, 0, 0);	/* too small */
	check(5, sizeof(sram), 12, 0);		/* no mapping */
	check(-1, sizeof(sram), 0, 0);		/* no property */
	return 0;
}
'''
with tempfile.TemporaryDirectory() as td:
    c = Path(td) / 'wire.c'
    out = Path(td) / 'wire'
    c.write_text(code)
    subprocess.run([a.cc, '-Wall', '-Werror', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', str(c), '-o', str(out)], check=True)
    subprocess.run([str(out)], check=True)
print('CO5300 wire buffers passed')
