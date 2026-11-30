#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Check the D80 SDIO multi-frame write: frame walk, per-frame CRC, padding.
set -eu
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/aicwf-tx-aggr.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM

awk '/^#define[[:space:]]+AICWF_(BLOCK_SIZE|TX_BUFFER_SIZE|TX_AGGR_MAX)[[:space:]]/ {print}
/^aicwf_crc8\(/ {copy=1; print "static uint8_t"}
/^aicwf_tx_pad\(/ {copy=1; print "static size_t"}
/^aicwf_sdio_write_aggr\(/ {copy=1; print "static int"}
copy {print} copy && /^}/ {copy=0; if (++done == 3) exit}' \
    "$src/sys/dev/sdmmc/if_aicwf.c" > "$work/aggr.h"

cat > "$work/check.c" <<'C'
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef unsigned int u_int;
#define KASSERT(x) assert(x)
#define roundup(x, y) ((((x) + ((y) - 1)) / (y)) * (y))
#define AICWF_HDR_LEN 4
static uint16_t le16dec(const void *p)
{ const uint8_t *b = p; return (uint16_t)(b[0] | b[1] << 8); }
static void le16enc(void *p, uint16_t v)
{ uint8_t *b = p; b[0] = v & 0xff; b[1] = v >> 8; }
struct aicwf_softc { uint8_t *sc_txbuf; void *sc_bus; int sc_lock; };
struct aicwf_sdio_softc { int unused; };
static int mutex_owned(int *p) { return *p; }
static size_t sent_total; static u_int sent_need, sent_reserve, calls;
static int aicwf_tx_fifo(struct aicwf_sdio_softc *sc, uint8_t *buf,
    size_t total, u_int need, u_int reserve, bool *attempted)
{
	(void)sc; (void)buf; assert(attempted == NULL);
	sent_total = total; sent_need = need; sent_reserve = reserve; calls++;
	return 0;
}
#include "aggr.h"

static uint8_t buf[16384];

/* Lay out n frames of the given body lengths, each on a word boundary. */
static size_t
layout(const size_t *body, u_int n)
{
	size_t off = 0;
	u_int i;

	memset(buf, 0xee, sizeof(buf));
	for (i = 0; i < n; i++) {
		le16enc(buf + off, (uint16_t)body[i]);
		buf[off + 2] = 1;
		buf[off + 3] = 0;
		memset(buf + off + AICWF_HDR_LEN, (int)i, body[i]);
		off = roundup(off + AICWF_HDR_LEN + body[i], 4);
	}
	return off;
}

int
main(void)
{
	struct aicwf_sdio_softc bus = { 0 };
	struct aicwf_softc sc = { buf, &bus, 1 };
	const size_t three[] = { 1530, 101, 1530 };
	const size_t five[] = { 1532, 1532, 1532, 1532, 1532 };
	const size_t big[] = { 1533 };
	size_t len, pos;
	u_int i;

	/* Three frames: one CRC per header, a zero word, then a full block. */
	len = layout(three, 3);
	calls = 0;
	assert(aicwf_sdio_write_aggr(&sc, len, 3, 2) == 0 && calls == 1);
	assert(sent_need == 3 && sent_reserve == 2);
	assert(sent_total == roundup(len + 4, 512) && sent_total % 512 == 0);
	for (i = 0, pos = 0; i < 3; i++) {
		assert(buf[pos + 3] == aicwf_crc8(buf + pos, 3));
		pos = roundup(pos + 4 + three[i], 4);
	}
	for (pos = len; pos < sent_total; pos++)
		assert(buf[pos] == 0);

	/* Five full frames end on a block boundary: no tail word. */
	len = layout(five, 5);
	assert(len == AICWF_TX_AGGR_MAX);
	assert(aicwf_sdio_write_aggr(&sc, len, 5, 2) == 0);
	assert(sent_total == AICWF_TX_AGGR_MAX && sent_need == 5);

	/* The frame count, trailing bytes and frame size are checked. */
	calls = 0;
	len = layout(three, 3);
	assert(aicwf_sdio_write_aggr(&sc, len, 2, 2) == EINVAL);
	assert(aicwf_sdio_write_aggr(&sc, len + 4, 3, 2) == EINVAL);
	assert(aicwf_sdio_write_aggr(&sc, len - 4, 3, 2) == EINVAL);
	assert(aicwf_sdio_write_aggr(&sc, 0, 0, 2) == EINVAL);
	len = layout(big, 1);
	assert(aicwf_sdio_write_aggr(&sc, len, 1, 2) == EINVAL);
	assert(aicwf_sdio_write_aggr(&sc, AICWF_TX_AGGR_MAX + 4, 6, 2) ==
	    EMSGSIZE);
	assert(calls == 0);

	puts("PASS: D80 SDIO multi-frame write layout, CRC and padding");
	return 0;
}
C
${CC:-cc} -std=c99 -Wall -Wextra -Werror "$work/check.c" -o "$work/check"
"$work/check"
