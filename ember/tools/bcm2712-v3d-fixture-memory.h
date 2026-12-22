/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD V3D host fixtures. */

#ifndef BCM2712_V3D_FIXTURE_MEMORY_H
#define BCM2712_V3D_FIXTURE_MEMORY_H

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

/* Publish the two views together. Inject failure after the first allocation. */
static inline bool
v3d_fixture_views(uint8_t **cpu, uint8_t **dev, size_t size, bool fail)
{
	uint8_t *c, *d;

	c = calloc(1, size);
	if (c == NULL)
		return false;
	d = fail ? NULL : calloc(1, size);
	if (d == NULL) {
		free(c);
		return false;
	}
	*cpu = c;
	*dev = d;
	return true;
}

#endif /* BCM2712_V3D_FIXTURE_MEMORY_H */
