/* SPDX-License-Identifier: BSD-2-Clause */
/* Bounded RSN validation for selected station security modes. */
#ifndef _NET80211_IEEE80211_RSN_H_
#define _NET80211_IEEE80211_RSN_H_


/* Parse a standalone RSNXE and return its first capability octet. */
static inline bool
ieee80211_rsnxe_parse(const uint8_t *ie, size_t len, uint8_t *capab)
{
	if (capab != NULL)
		*capab = 0;
	if (ie == NULL || len < 3 || ie[0] != 244 ||
	    (size_t)ie[1] + 2 != len || ie[1] == 0 || ie[1] > 16 ||
	    (size_t)(ie[2] & 0x0f) + 1 != ie[1])
		return false;
	if (capab != NULL)
		*capab = ie[2];
	return true;
}


/* Parse a complete association IE stream and return its unique RSN element.
 * The returned view borrows from p. All element framing must be complete;
 * duplicate RSN/RSNXE elements and malformed RSNXE lengths are rejected.
 * The caller validates RSN security policy and preserves the other elements.
 */
static inline bool
ieee80211_assoc_rsn_parse(const uint8_t *p, size_t len,
    const uint8_t **rsn, size_t *rsn_len, size_t *rsn_offset)
{
	const uint8_t *cursor = p;
	size_t remaining = len, pos = 0;
	const uint8_t *found_rsn = NULL;
	size_t found_rsn_len = 0, found_rsn_offset = 0;
	bool seen_rsn = false, seen_rsnx = false;

	if (rsn != NULL)
		*rsn = NULL;
	if (rsn_len != NULL)
		*rsn_len = 0;
	if (rsn_offset != NULL)
		*rsn_offset = 0;
	if (cursor == NULL || remaining == 0 || rsn == NULL || rsn_len == NULL ||
	    rsn_offset == NULL)
		return false;

	while (remaining != 0) {
		size_t element_len, payload_len;

		if (remaining < 2)
			return false;
		payload_len = cursor[1];
		if (payload_len > remaining - 2)
			return false;
		element_len = payload_len + 2;

		switch (cursor[0]) {
		case 48: /* IEEE80211_ELEMID_RSN */
			if (seen_rsn)
				return false;
			seen_rsn = true;
			found_rsn = cursor;
			found_rsn_len = element_len;
			found_rsn_offset = pos;
			break;
		case 244: /* IEEE80211_ELEMID_RSNX */
			if (seen_rsnx || !ieee80211_rsnxe_parse(cursor,
			    element_len, NULL))
				return false;
			seen_rsnx = true;
			break;
		default:
			break;
		}
		cursor += element_len;
		remaining -= element_len;
		pos += element_len;
	}

	if (!seen_rsn)
		return false;
	*rsn = found_rsn;
	*rsn_len = found_rsn_len;
	*rsn_offset = found_rsn_offset;
	return true;
}

/* Validate one selected CCMP suite and AKM, including every optional field.
 * The caller supplies the selected AKM and required PMF bits, not a peer mask.
 * Bytes after the RSN element belong to the caller's association IE stream.
 */
static inline bool
ieee80211_rsn_ccmp_valid(const uint8_t *p, size_t len, uint8_t akm,
    uint8_t pmf)
{
	size_t end, pos, count;

	if (p == NULL || len < 20 || p[0] != 48 || p[1] < 18)
		return false;
	end = (size_t)p[1] + 2;
	if (end > len || p[2] != 1 || p[3] != 0 ||
	    memcmp(p + 4, "\x00\x0f\xac\x04", 4) != 0 ||
	    p[8] != 1 || p[9] != 0 ||
	    memcmp(p + 10, "\x00\x0f\xac\x04", 4) != 0 ||
	    p[14] != 1 || p[15] != 0 ||
	    memcmp(p + 16, "\x00\x0f\xac", 3) != 0 || p[19] != akm)
		return false;
	/* Absent capabilities mean zero; a partial field is never valid. */
	if (end == 20)
		return pmf == 0;
	if (end < 22 || (p[20] & 0xc0) != pmf)
		return false;
	/* Missing group management suite means the BIP-CMAC-128 default. */
	pos = 22;
	if (end == pos)
		return true;
	if (end - pos < 2)
		return false;
	count = p[pos] | (size_t)p[pos + 1] << 8;
	pos += 2;
	if (count > (end - pos) / 16)
		return false;
	pos += count * 16;
	return end == pos || (end - pos == 4 &&
	    memcmp(p + pos, "\x00\x0f\xac\x06", 4) == 0);
}

/* An SAE association uses one CCMP pairwise cipher and requires PMF. */
static inline bool
ieee80211_sae_rsn_valid(const uint8_t *p, size_t len)
{
	return ieee80211_rsn_ccmp_valid(p, len, 8, 0xc0);
}

/* FT-SAE (AKM 00-0F-AC:9) has the SAE cipher and PMF requirements. */
static inline bool
ieee80211_ft_sae_rsn_valid(const uint8_t *p, size_t len)
{
	return ieee80211_rsn_ccmp_valid(p, len, 9, 0xc0);
}

/* FT-PSK (AKM 00-0F-AC:4) has the WPA2 profile: CCMP, no PMF. */
static inline bool
ieee80211_ft_psk_rsn_valid(const uint8_t *p, size_t len)
{
	return ieee80211_rsn_ccmp_valid(p, len, 4, 0);
}

/* Validate the complete selected stream before station management admission.
 * rsn_first restricts streams for firmware consumers that require RSN first.
 * Firmware PMF capability and peer authorization remain caller requirements.
 */
static inline bool
ieee80211_sta_rsn_valid(const uint8_t *ies, size_t len, bool sae,
    bool rsn_first)
{
	const uint8_t *rsn;
	size_t rsn_len, offset;

	return ieee80211_assoc_rsn_parse(ies, len, &rsn, &rsn_len, &offset) &&
	    (!rsn_first || offset == 0) &&
	    ieee80211_rsn_ccmp_valid(rsn, rsn_len, sae ? 8 : 2,
	    sae ? 0xc0 : 0);
}

/* The same stream check for a provider that admits FT-SAE besides SAE. */
static inline bool
ieee80211_sta_rsn_ft_valid(const uint8_t *ies, size_t len, bool rsn_first)
{
	const uint8_t *rsn;
	size_t rsn_len, offset;

	return ieee80211_assoc_rsn_parse(ies, len, &rsn, &rsn_len, &offset) &&
	    (!rsn_first || offset == 0) &&
	    ieee80211_ft_sae_rsn_valid(rsn, rsn_len);
}

/* The same stream check for a provider that admits FT-PSK besides PSK. */
static inline bool
ieee80211_sta_rsn_ft_psk_valid(const uint8_t *ies, size_t len, bool rsn_first)
{
	const uint8_t *rsn;
	size_t rsn_len, offset;

	return ieee80211_assoc_rsn_parse(ies, len, &rsn, &rsn_len, &offset) &&
	    (!rsn_first || offset == 0) &&
	    ieee80211_ft_psk_rsn_valid(rsn, rsn_len);
}

#endif
