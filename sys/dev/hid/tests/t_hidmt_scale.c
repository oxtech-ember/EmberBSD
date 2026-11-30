/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD (AI-assisted). Contact units of a low-resolution pad. */
#include <sys/types.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <dev/hid/hidmtvar.h>
#include "elan_descriptor.h"
#include "ptp_descriptor.h"
#include "syna_descriptor.h"

size_t hidmt_test_allocations;

static void
put(uint8_t *b, const struct hid_location *l, unsigned v)
{
	unsigned i;

	for (i = 0; i < l->size; i++)
		if (v >> i & 1)
			b[(l->pos + i) / 8] |= 1u << ((l->pos + i) % 8);
		else
			b[(l->pos + i) / 8] &= ~(1u << ((l->pos + i) % 8));
}

static void
report(const struct hidmt_config *cfg, uint8_t *b, int x, int y)
{
	memset(b, 0, 64);
	put(b, &cfg->slots[0].tip, 1);
	put(b, &cfg->slots[0].confidence, 1);
	put(b, &cfg->slots[0].x, (unsigned)x);
	put(b, &cfg->slots[0].y, (unsigned)y);
	put(b, &cfg->count, 1);
}

/* Replace every occurrence of old (n bytes) with new. */
static void
patch(unsigned char *d, const char *old, const char *new, size_t n)
{
	size_t i;
	unsigned found = 0;

	for (i = 0; i + n <= sizeof(syna_descriptor); i++)
		if (memcmp(d + i, old, n) == 0) {
			memcpy(d + i, new, n);
			found++;
		}
	assert(found > 0);
}

int
main(void)
{
	struct hidmt_config cfg, other;
	unsigned char d[sizeof(syna_descriptor)];
	struct hidmt_pointer ptr;
	struct hidmt_motion m;
	struct hidmt_frame f;
	uint8_t b[64];
	uint64_t now = 1000;
	int x, sum = 0;

	/* A pad above the limit keeps its coordinates. */
	assert(hidmt_parse(ptp_descriptor, sizeof(ptp_descriptor), &other) == 0);
	assert(other.xden == 0 && other.yden == 0);
	assert(hidmt_height(&other) == 2176);
	assert(hidmt_parse(elan_descriptor, sizeof(elan_descriptor), &other) == 0);
	assert(other.xden == 0 && other.yden == 0);
	assert(hidmt_height(&other) == other.maxy - other.miny);

	/* SYNA32E2: 1452 by 912 over 120.9 by 75.9 mm, 12 units/mm. */
	assert(hidmt_parse(syna_descriptor, sizeof(syna_descriptor), &cfg) == 0);
	assert(cfg.maxx == 1452 && cfg.maxy == 912);
	assert(cfg.xnum == 1209 * 31 && cfg.xden == 14520);
	assert(cfg.ynum == 759 * 31 && cfg.yden == 9120);
	assert(hidmt_height(&cfg) == 2352);	/* 75.9 mm * 31 */

	/* The extents map to 120.9 and 75.9 mm, out-of-range is refused. */
	report(&cfg, b, 1452, 912);
	assert(hidmt_decode(&cfg, b, cfg.input_size, &f) == 0);
	assert(f.contacts[0].x == 3747 && f.contacts[0].y == 2352);
	report(&cfg, b, 1453, 0);
	assert(hidmt_decode(&cfg, b, cfg.input_size, &f) != 0);

	/* A whole-pad swipe: 3747 contact units, 468 pointer units. */
	memset(&ptr, 0, sizeof(ptr));
	for (x = 0; x <= 1452; x += 4, now += 8000) {
		report(&cfg, b, x, 400);
		assert(hidmt_decode(&cfg, b, cfg.input_size, &f) == 0);
		memset(&m, 0, sizeof(m));
		hidmt_pointer_update(&ptr, &f, now, 0, &m);
		sum += m.dx;
	}
	assert(sum >= 467 && sum <= 468);
	/* Inches: 1209 and 759 in 0.01 inch are 307.0 and 192.7 mm. */
	memcpy(d, syna_descriptor, sizeof(d));
	patch(d, "\x65\x11", "\x65\x13", 2);
	assert(hidmt_parse(d, sizeof(d), &other) == 0);
	assert(other.xnum == 3070 * 31 && other.ynum == 1927 * 31);

	/* Both axes or neither: X at 24 units/mm, Y at 12. */
	memcpy(d, syna_descriptor, sizeof(d));
	patch(d, "\x46\xb9\x04", "\x46\x5d\x02", 3);
	assert(hidmt_parse(d, sizeof(d), &other) == 0);
	assert(other.xnum == 605 * 31 && other.xden == 14520);
	assert(other.ynum == 759 * 31 && other.yden == 9120);
	/* An axis without a physical extent keeps both coordinates. */
	memcpy(d, syna_descriptor, sizeof(d));
	patch(d, "\x46\xf7\x02", "\x46\x00\x00", 3);
	assert(hidmt_parse(d, sizeof(d), &other) == 0);
	assert(other.xden == 0 && other.yden == 0 && other.xnum == 0);
	assert(hidmt_height(&other) == 912);
	puts("hidmt scale: ok");
	return 0;
}
