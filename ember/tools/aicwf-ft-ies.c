/* SPDX-License-Identifier: BSD-2-Clause */
/* Host checks for the AIC FT element helpers. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "aicwf_sae.h"

static int failures, checks;
#define CHECK(c) do { checks++; if (!(c)) { failures++; \
	fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* RSN (FT-SAE, PMF required, one PMKID), MDE, FTE, optional RSNXE. */
static size_t
build(uint8_t *p, bool rsnx)
{
	static const uint8_t rsn[] = { 48, 38, 1, 0, 0, 0x0f, 0xac, 4, 1, 0,
	    0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 9, 0xc0, 0, 1, 0,
	    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
	size_t n = 0;

	memcpy(p, rsn, sizeof(rsn));
	n += sizeof(rsn);
	p[n++] = 54; p[n++] = 3; p[n++] = 0x4b; p[n++] = 0x31; p[n++] = 0;
	p[n++] = 55; p[n++] = 82;
	memset(p + n, 0xa5, 82);
	n += 82;
	if (rsnx) {
		p[n++] = 244; p[n++] = 1; p[n++] = 0x20;
	}
	return n;
}

int
main(void)
{
	uint8_t ies[300], out[300], assoc[64];
	const uint8_t *rsn;
	size_t rsn_len, n, m;

	n = build(ies, false);
	CHECK(aicwf_ft_ies_parse(ies, n, &rsn, &rsn_len));
	CHECK(rsn == ies && rsn_len == 40);
	n = build(ies, true);
	CHECK(aicwf_ft_ies_parse(ies, n, &rsn, &rsn_len));
	/* Truncation, missing or duplicated elements fail closed. */
	CHECK(!aicwf_ft_ies_parse(ies, n - 1, &rsn, &rsn_len));
	CHECK(!aicwf_ft_ies_parse(ies, 40, &rsn, &rsn_len));
	CHECK(!aicwf_ft_ies_parse(NULL, n, &rsn, &rsn_len));
	CHECK(!aicwf_ft_ies_parse(ies, 257, &rsn, &rsn_len));
	ies[45] = 55; ies[46] = 81;
	CHECK(!aicwf_ft_ies_parse(ies, n, &rsn, &rsn_len));
	n = build(ies, false);
	ies[n] = 221; ies[n + 1] = 0;
	CHECK(!aicwf_ft_ies_parse(ies, n + 2, &rsn, &rsn_len));
	ies[n] = 54; ies[n + 1] = 3;
	CHECK(!aicwf_ft_ies_parse(ies, n + 5, &rsn, &rsn_len));

	/* Reassociation elements: no MDE, the association RSNXE appended. */
	static const uint8_t a[] = { 48, 2, 1, 0, 54, 3, 0x4b, 0x31, 0,
	    127, 1, 8, 244, 1, 0x20 };
	memcpy(assoc, a, sizeof(a));
	n = build(ies, false);
	m = aicwf_ft_reassoc_ies(out, ies, n, assoc, sizeof(a));
	CHECK(m == n - 5 + 3);
	CHECK(memcmp(out, ies, 40) == 0 && out[40] == 55);
	CHECK(out[m - 3] == 244 && out[m - 1] == 0x20);
	/* An RSNXE from the supplicant is kept once. */
	n = build(ies, true);
	m = aicwf_ft_reassoc_ies(out, ies, n, assoc, sizeof(a));
	CHECK(m == n - 5);
	/* Without an RSNXE anywhere nothing is added. */
	n = build(ies, false);
	CHECK(aicwf_ft_reassoc_ies(out, ies, n, assoc, 12) == n - 5);

	/* FT authentication frames. */
	const uint8_t sta[6] = { 0x54, 1, 0x4a, 0x4b, 0xf7, 0x89 };
	const uint8_t ap[6] = { 0x50, 0xff, 0x20, 0x7a, 0x1f, 0x42 };
	uint8_t f[40] = { 0xb0 };
	memcpy(f + 4, ap, 6); memcpy(f + 10, sta, 6); memcpy(f + 16, ap, 6);
	f[24] = 2; f[26] = 1;
	CHECK(aicwf_ft_auth_frame_valid(f, 30, ap, sta, ap, 1));
	CHECK(!aicwf_ft_auth_frame_valid(f, 30, ap, sta, ap, 2));
	CHECK(!aicwf_ft_auth_frame_valid(f, 29, ap, sta, ap, 1));
	f[24] = 3;
	CHECK(!aicwf_ft_auth_frame_valid(f, 30, ap, sta, ap, 1));
	f[24] = 2; f[22] = 1;
	CHECK(!aicwf_ft_auth_frame_valid(f, 30, ap, sta, ap, 1));
	f[22] = 0; f[11] ^= 1;
	CHECK(!aicwf_ft_auth_frame_valid(f, 30, ap, sta, ap, 1));

	/* External authentication requests may name FT-SAE in either order. */
	uint8_t ext[44] = { 2, 3, 'a', 'b', 'c' };
	memcpy(ext + 34, ap, 6);
	memcpy(ext + 40, "\x00\x0f\xac\x09", 4);
	CHECK(aicwf_sae_request_valid(ext, 44, 2, ap, (const uint8_t *)"abc", 3));
	memcpy(ext + 40, "\x09\xac\x0f\x00", 4);
	CHECK(aicwf_sae_request_valid(ext, 44, 2, ap, (const uint8_t *)"abc", 3));
	memcpy(ext + 40, "\x00\x0f\xac\x02", 4);
	CHECK(!aicwf_sae_request_valid(ext, 44, 2, ap, (const uint8_t *)"abc", 3));
	/* FT-PSK mode accepts FT-PSK or the SAE the firmware names; SAE mode
	 * never accepts FT-PSK. */
	memcpy(ext + 40, "\x00\x0f\xac\x08", 4);
	CHECK(aicwf_ext_auth_request_valid(ext, 44, 2, ap,
	    (const uint8_t *)"abc", 3, true));
	memcpy(ext + 40, "\x00\x0f\xac\x04", 4);
	CHECK(aicwf_ext_auth_request_valid(ext, 44, 2, ap,
	    (const uint8_t *)"abc", 3, true));
	CHECK(!aicwf_sae_request_valid(ext, 44, 2, ap, (const uint8_t *)"abc", 3));
	memcpy(ext + 40, "\x04\xac\x0f\x00", 4);
	CHECK(aicwf_ext_auth_request_valid(ext, 44, 2, ap,
	    (const uint8_t *)"abc", 3, true));
	memcpy(ext + 40, "\x00\x0f\xac\x09", 4);
	CHECK(!aicwf_ext_auth_request_valid(ext, 44, 2, ap,
	    (const uint8_t *)"abc", 3, true));
	memcpy(ext + 40, "\x00\x0f\xac\x02", 4);
	CHECK(!aicwf_ext_auth_request_valid(ext, 44, 2, ap,
	    (const uint8_t *)"abc", 3, true));

	printf("aicwf FT IEs: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
