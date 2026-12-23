/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD, AI-assisted. */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef void *device_t;
typedef void *cfdata_t;
typedef uint64_t bus_addr_t;
typedef uint64_t bus_size_t;

struct device_compatible_entry { const char *compat; };
#define DEVICE_COMPAT_EOL	{ .compat = NULL }
struct fdt_attach_args { int faa_phandle; };

#define ROOT	1
#define DISPLAY	2

static const char *root_compatible;
static bool has_tcon;

__attribute__((unused)) static int
OF_finddevice(const char *path)
{
	assert(strcmp(path, "/") == 0);
	return ROOT;
}

static int
of_compatible_match(int phandle, const struct device_compatible_entry *e)
{
	const char *compatible = phandle == ROOT ? root_compatible :
	    "allwinner,sunxi-disp";

	for (; e->compat != NULL; e++) {
		if (strcmp(e->compat, compatible) == 0)
			return 1;
	}
	return 0;
}

static int
fdtbus_get_reg(int phandle, unsigned index, bus_addr_t *addr,
    bus_size_t *size)
{
	assert(phandle == DISPLAY);
	(void)index;
	*addr = 0x06511000;
	*size = 0x1000;
	return has_tcon ? 0 : -1;
}

#include "match.c"

int
main(void)
{
	static const struct {
		const char *root;
		bool tcon, attaches;
	} cases[] = {
		{ "allwinner,a133", true, true },
		/* The register-less "disp1" placeholder. */
		{ "allwinner,a133", false, false },
		/* The same node name in a vendor tree of another SoC. */
		{ "allwinner,h616", true, false },
	};
	struct fdt_attach_args faa = { DISPLAY };

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		root_compatible = cases[i].root;
		has_tcon = cases[i].tcon;
		if ((a133_match(NULL, NULL, &faa) != 0) != cases[i].attaches) {
			fprintf(stderr, "FAIL: %s, TCON %d\n", cases[i].root,
			    cases[i].tcon);
			return 1;
		}
	}
	puts("PASS A133 display attaches only on an A133 tree");
	return 0;
}
