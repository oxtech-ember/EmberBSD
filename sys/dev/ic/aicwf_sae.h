/* SPDX-License-Identifier: BSD-2-Clause */
/* Bounded decoding of the AIC8800D80 external-authentication wire format. */
#ifndef _DEV_IC_AICWF_SAE_H_
#define _DEV_IC_AICWF_SAE_H_

static inline bool
aicwf_sae_peer_valid(const uint8_t *peer, uint32_t generation)
{
	return generation != 0 && (peer[0] & 1) == 0 &&
	    (peer[0] | peer[1] | peer[2] | peer[3] | peer[4] | peer[5]) != 0;
}

/* The external authentication channel is configured for SAE or FT-PSK. */
#define	AICWF_EXT_AUTH(sc)	((sc)->sc_sae_enabled || (sc)->sc_ft_psk)

/* The AKM selector at p + 40, in either byte order (legacy firmware swaps it). */
static inline bool
aicwf_ext_auth_akm(const uint8_t *p, uint8_t akm)
{
	return (p[40] == akm && memcmp(p + 41, "\xac\x0f\x00", 3) == 0) ||
	    (memcmp(p + 40, "\x00\x0f\xac", 3) == 0 && p[43] == akm);
}

/*
 * vif, mac_ssid, mac_addr and the AKM. The DC U02 firmware names SAE for any
 * join with SAE authentication, so the FT-PSK transition request carries it.
 */
static inline bool
aicwf_ext_auth_request_valid(const uint8_t *p, size_t len, uint8_t vif,
    const uint8_t *peer, const uint8_t *ssid, size_t ssid_len, bool ft_psk)
{
	return len >= 44 && ssid_len <= 32 && p[0] == vif &&
	    p[1] == ssid_len && memcmp(p + 2, ssid, ssid_len) == 0 &&
	    memcmp(p + 34, peer, 6) == 0 && (aicwf_ext_auth_akm(p, 8) ||
	    (ft_psk ? aicwf_ext_auth_akm(p, 4) : aicwf_ext_auth_akm(p, 9)));
}

static inline bool
aicwf_sae_request_valid(const uint8_t *p, size_t len, uint8_t vif,
    const uint8_t *peer, const uint8_t *ssid, size_t ssid_len)
{
	return aicwf_ext_auth_request_valid(p, len, vif, peer, ssid, ssid_len,
	    false);
}

#define	AICWF_FT_IES_MAX	256	/* connect request element buffer */
#define	AICWF_EID_RSN		48
#define	AICWF_EID_MDE		54
#define	AICWF_EID_FTE		55
#define	AICWF_EID_RSNX		244

/*
 * FT elements from the supplicant: an exact element chain with one RSN
 * element, one three-octet Mobility Domain element and one Fast BSS
 * Transition element with its MIC control, MIC, ANonce and SNonce fields.
 * Only RSNX may accompany them. The caller checks the RSN contents.
 */
static inline bool
aicwf_ft_ies_parse(const uint8_t *p, size_t len, const uint8_t **rsn,
    size_t *rsn_len)
{
	size_t pos = 0, n;
	unsigned seen = 0;

	if (p == NULL || len == 0 || len > AICWF_FT_IES_MAX)
		return false;
	*rsn = NULL;
	*rsn_len = 0;
	while (pos < len) {
		if (len - pos < 2 || p[pos + 1] > len - pos - 2)
			return false;
		n = p[pos + 1];
		switch (p[pos]) {
		case AICWF_EID_RSN:
			if (seen & 1)
				return false;
			seen |= 1;
			*rsn = p + pos;
			*rsn_len = n + 2;
			break;
		case AICWF_EID_MDE:
			if ((seen & 2) || n != 3)
				return false;
			seen |= 2;
			break;
		case AICWF_EID_FTE:
			if ((seen & 4) || n < 82)
				return false;
			seen |= 4;
			break;
		case AICWF_EID_RSNX:
			if (seen & 8)
				return false;
			seen |= 8;
			break;
		default:
			return false;
		}
		pos += n + 2;
	}
	return (seen & 7) == 7;
}

/*
 * Reassociation elements for the firmware: the supplicant's elements
 * without the MDE, which the firmware adds itself, and the RSNX element of
 * the association elements, which the FTE MIC covers. Returns the length
 * written to out (at most AICWF_FT_IES_MAX), or 0 if it does not fit.
 */
static inline size_t
aicwf_ft_reassoc_ies(uint8_t *out, const uint8_t *ft, size_t ft_len,
    const uint8_t *assoc, size_t assoc_len)
{
	size_t pos = 0, n = 0, e;
	bool rsnx = false;

	while (pos + 2 <= ft_len && ft[pos + 1] <= ft_len - pos - 2) {
		e = (size_t)ft[pos + 1] + 2;
		if (ft[pos] == AICWF_EID_RSNX)
			rsnx = true;
		if (ft[pos] != AICWF_EID_MDE) {
			if (n + e > AICWF_FT_IES_MAX)
				return 0;
			memcpy(out + n, ft + pos, e);
			n += e;
		}
		pos += e;
	}
	for (pos = 0; !rsnx && pos + 2 <= assoc_len &&
	    assoc[pos + 1] <= assoc_len - pos - 2; pos += e) {
		e = (size_t)assoc[pos + 1] + 2;
		if (assoc[pos] == AICWF_EID_RSNX) {
			if (n + e > AICWF_FT_IES_MAX)
				return 0;
			memcpy(out + n, assoc + pos, e);
			n += e;
			rsnx = true;
		}
	}
	return n;
}

/* FT authentication frame (algorithm 2) of the given transaction. */
static inline bool
aicwf_ft_auth_frame_valid(const uint8_t *p, size_t len, const uint8_t *dest,
    const uint8_t *source, const uint8_t *peer, unsigned transaction)
{
	return len >= 30 && len <= 1536 && p[0] == 0xb0 &&
	    (p[1] & ~0x08) == 0 && (p[22] & 0x0f) == 0 &&
	    p[24] == 2 && p[25] == 0 && p[26] == transaction && p[27] == 0 &&
	    memcmp(p + 4, dest, 6) == 0 &&
	    memcmp(p + 10, source, 6) == 0 &&
	    memcmp(p + 16, peer, 6) == 0;
}

static inline bool
aicwf_sae_frame_valid(const uint8_t *p, size_t len, const uint8_t *dest,
    const uint8_t *source, const uint8_t *peer)
{
	/* Only unfragmented, unprotected SAE authentication (retry is allowed). */
	return len >= 30 && len <= 1536 && p[0] == 0xb0 &&
	    (p[1] & ~0x08) == 0 && (p[22] & 0x0f) == 0 &&
	    p[24] == 3 && p[25] == 0 &&
	    memcmp(p + 4, dest, 6) == 0 &&
	    memcmp(p + 10, source, 6) == 0 &&
	    memcmp(p + 16, peer, 6) == 0;
}

static inline bool
aicwf_sae_igtk_valid(const uint8_t *p, size_t len)
{
	/* The firmware key command has no initial IPN field. Fail closed. */
	return len == 24 && (p[0] == 4 || p[0] == 5) && p[1] == 0 &&
	    memcmp(p + 2, "\0\0\0\0\0\0", 6) == 0;
}

/* Private v1 tail. The public IGTK request and legacy policy stay unchanged. */
static inline bool
aicwf_sae_igtk_wire(uint8_t wire[44], const uint8_t *p, size_t len,
    uint8_t vif, bool exact_capability)
{
	if (len != 24 || (p[0] != 4 && p[0] != 5) || p[1] != 0 ||
	    (exact_capability && vif > 3) ||
	    (!exact_capability && !aicwf_sae_igtk_valid(p, len)))
		return false;
	memset(wire, 0, 44);
	wire[0] = p[0];
	wire[1] = 255;
	wire[4] = 16;
	memcpy(wire + 8, p + 8, 16);
	if (exact_capability)
		memcpy(wire + 24, p + 2, 6);
	wire[40] = 5;
	wire[41] = vif;
	return true;
}

/* Unfragmented unicast management traffic with the selected peer. */
static inline bool
aicwf_pmf_header_valid(const uint8_t *p, size_t len, const uint8_t *dest,
    const uint8_t *source, const uint8_t *peer, uint8_t protected)
{
	return len >= 24 && len <= 1536 &&
	    (p[1] & ~0x08) == protected && (p[22] & 0x0f) == 0 &&
	    memcmp(p + 4, dest, 6) == 0 &&
	    memcmp(p + 10, source, 6) == 0 &&
	    memcmp(p + 16, peer, 6) == 0;
}

static inline bool
aicwf_pmf_unprot_valid(const uint8_t *p, size_t len, const uint8_t *self,
    const uint8_t *peer)
{
	return len == 26 && (p[0] == 0xc0 || p[0] == 0xa0) &&
	    aicwf_pmf_header_valid(p, len, self, peer, peer, 0) &&
	    (p[24] == 6 || p[24] == 7) && p[25] == 0;
}

static inline bool
aicwf_pmf_query_valid(const uint8_t *p, size_t len, const uint8_t *dest,
    const uint8_t *source, const uint8_t *peer)
{
	return len == 28 && p[0] == 0xd0 &&
	    aicwf_pmf_header_valid(p, len, dest, source, peer, 0) &&
	    p[24] == 8 && p[25] <= 1;
}

/* Firmware retains the CCMP header in protected management uploads. */
static inline bool
aicwf_pmf_query_rx(const uint8_t *p, size_t len, const uint8_t *self,
    const uint8_t *peer, uint32_t status, uint8_t key, uint64_t previous,
    uint8_t *frame, uint64_t *pn)
{
	/* CCMP-128, successful/done, no RX errors, current key SRAM slot. */
	if (len < 36 || p[0] != 0xd0 ||
	    !aicwf_pmf_header_valid(p, len, self, peer, peer, 0x40) ||
	    ((status >> 2) & 7) != 3 || (status & 0x7e0) != 0 ||
	    (status & 0x02006000) != 0x02006000 ||
	    ((status >> 15) & 0x3ff) != key ||
	    p[26] != 0 || p[27] != 0x20 || p[32] != 8 || p[33] > 1)
		return false;
	*pn = (uint64_t)p[24] | (uint64_t)p[25] << 8 |
	    (uint64_t)p[28] << 16 | (uint64_t)p[29] << 24 |
	    (uint64_t)p[30] << 32 | (uint64_t)p[31] << 40;
	if (*pn <= previous)
		return false;
	memcpy(frame, p, 24);
	frame[1] &= ~0x40;
	memcpy(frame + 24, p + 32, 4);
	return true;
}
#endif
