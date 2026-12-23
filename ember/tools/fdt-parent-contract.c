/* Origin: EmberBSD; OF_parent must not scan the tree on each call. */
/* SPDX-License-Identifier: BSD-2-Clause */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <libfdt.h>

typedef unsigned int u_int;
int cold = 1;
static unsigned scans;
static const void *tree;

static const void *fdtbus_get_data(void) { return tree; }
static int fdtbus_phandle2offset(int phandle) { return phandle - 1; }
static int fdtbus_offset2phandle(int offset) { return offset + 1; }

static int
counted_parent_offset(const void *fdt, int off)
{

	scans++;
	return fdt_parent_offset(fdt, off);
}

#define fdt_parent_offset counted_parent_offset
#include "parent.h"
#undef fdt_parent_offset

#ifndef OF_PARENT_NODES		/* Without the index, the checks must fail. */
#define OF_PARENT_NODES 1024
#endif

/* Every node must get the parent that libfdt finds by scanning. */
static unsigned
check_tree(const void *fdt)
{
	unsigned nodes = 0;

	for (int off = 0, depth = 0; off >= 0 && depth >= 0;
	    off = fdt_next_node(fdt, off, &depth)) {
		const int parent = fdt_parent_offset(fdt, off);

		assert(OF_parent(off + 1) == (parent < 0 ? -1 : parent + 1));
		nodes++;
	}
	return nodes;
}

int
main(void)
{
	static char fdt[1 << 18];
	char name[16];
	unsigned nodes;

	/* Three levels, with more nodes than the index holds. */
	assert(fdt_create_empty_tree(fdt, sizeof(fdt)) == 0);
	for (int i = 0; i < 8; i++) {
		snprintf(name, sizeof(name), "bus%d", i);
		const int bus = fdt_add_subnode(fdt, 0, name);
		assert(bus >= 0);
		for (int j = 0; j < 40; j++) {
			snprintf(name, sizeof(name), "dev%d", j);
			const int dev = fdt_add_subnode(fdt, bus, name);
			assert(dev >= 0);
			assert(fdt_add_subnode(fdt, dev, "port") >= 0);
			assert(fdt_add_subnode(fdt, dev, "leds") >= 0);
			if (i == 0 && j < 2)
				assert(fdt_add_subnode(fdt, dev, "phy") >= 0);
		}
	}
	tree = fdt;
	nodes = check_tree(fdt);
	assert(nodes > 900);
	/* The nodes in the index need no scan at all. */
	assert(nodes <= OF_PARENT_NODES && scans == 0);

	/* A changed tree is indexed again while the kernel is cold. */
	for (int i = 8; i < 12; i++) {
		snprintf(name, sizeof(name), "late%d", i);
		const int bus = fdt_add_subnode(fdt, 0, name);
		assert(bus >= 0);
		for (int j = 0; j < 60; j++) {
			snprintf(name, sizeof(name), "dev%d", j);
			assert(fdt_add_subnode(fdt, bus, name) >= 0);
		}
	}
	scans = 0;
	nodes = check_tree(fdt);
	/* Nodes beyond the index are still right, by scanning. */
	assert(nodes > OF_PARENT_NODES && scans == nodes - OF_PARENT_NODES);

	/* Later the index is not rebuilt; a changed tree is scanned. */
	cold = 0;
	assert(fdt_add_subnode(fdt, 0, "warm") >= 0);
	scans = 0;
	nodes = check_tree(fdt);
	assert(scans == nodes);

	puts("OF_parent index production contract: PASS");
	return 0;
}
